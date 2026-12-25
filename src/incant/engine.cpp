#include "incant/engine.h"

#include "core/log.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <glib-unix.h>
#include <glib.h>
#include <optional>
#include <ranges>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace luciole::incant {
  namespace {
    constexpr Logger kLog("incant");
    // With these the engine gives memory back to the system as soon as a request is done with it.
    constexpr const char* kMallocSettings =
        "glibc.malloc.mmap_threshold=131072:glibc.malloc.trim_threshold=131072:glibc.malloc.arena_max=1";
    constexpr std::size_t kReadStep = std::size_t{64} * 1024;
    constexpr guint kEndGraceMs = 2000;

    struct Fd {
      int value = -1;
      Fd() = default;
      explicit Fd(int fd) : value(fd) {}
      ~Fd() { reset(); }
      Fd(const Fd&) = delete;
      Fd& operator=(const Fd&) = delete;
      void reset() {
        if (value >= 0) {
          ::close(std::exchange(value, -1));
        }
      }
      int release() { return std::exchange(value, -1); }
    };

    // Collects the exit of a process that was asked to end, and kills it when it does not. It frees itself.
    struct Ending {
      GPid pid = 0;
      bool killed = false; // on purpose, which is nothing to log
      guint killer = 0;
    };

    void collect(GPid pid, bool killed) {
      auto* ending = new Ending{.pid = pid, .killed = killed};
      ending->killer = g_timeout_add(
          kEndGraceMs,
          [](gpointer data) -> gboolean {
            auto& self = *static_cast<Ending*>(data);
            self.killer = 0;
            (void)::kill(self.pid, SIGKILL);
            return G_SOURCE_REMOVE;
          },
          ending
      );
      g_child_watch_add(
          pid,
          [](GPid ended, gint status, gpointer data) {
            auto* self = static_cast<Ending*>(data);
            if (self->killer != 0) {
              g_source_remove(self->killer);
            }
            if (self->killed) {
              kLog.debug("engine process {} was ended", ended);
            } else if (WIFSIGNALED(status)) {
              kLog.warn("engine process {} was ended by signal {}", ended, WTERMSIG(status));
            } else if (WEXITSTATUS(status) != 0) {
              kLog.warn("engine process {} ended with status {}", ended, WEXITSTATUS(status));
            }
            g_spawn_close_pid(ended);
            delete self;
          },
          ending
      );
    }

    bool unblock(int fd) {
      const int flags = ::fcntl(fd, F_GETFL);
      return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
    }

    std::uint32_t lengthAt(const std::string& bytes, std::size_t at) {
      std::array<unsigned char, 4> field{};
      std::memcpy(field.data(), bytes.data() + at, field.size());
      return field[0]
          | (std::uint32_t{field[1]} << 8U)
          | (std::uint32_t{field[2]} << 16U)
          | (std::uint32_t{field[3]} << 24U);
    }
  } // namespace

  std::expected<std::shared_ptr<Engine>, std::string>
  Engine::start(const std::filesystem::path& program, std::chrono::seconds patience, std::size_t turnLimit) {
    // A socket pair rather than a pipe: writing to an engine that ended is then an error instead of a signal that
    // would end this process.
    std::array<int, 2> input{-1, -1};
    std::array<int, 2> output{-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, input.data()) != 0) {
      return std::unexpected(std::format("no channel to the engine: {}", std::strerror(errno)));
    }
    Fd ourInput(input[0]);
    const Fd theirInput(input[1]);
    if (::pipe2(output.data(), O_CLOEXEC) != 0) {
      return std::unexpected(std::format("no channel from the engine: {}", std::strerror(errno)));
    }
    Fd ourOutput(output[0]);
    const Fd theirOutput(output[1]);
    if (!unblock(ourInput.value) || !unblock(ourOutput.value)) {
      return std::unexpected(std::format("the channels to the engine block: {}", std::strerror(errno)));
    }

    std::string path = program.native();
    std::array<char*, 2> arguments{path.data(), nullptr};
    GPid pid = 0;
    GError* error = nullptr;
    const std::unique_ptr<char*, decltype(&g_strfreev)> environment(
        g_environ_setenv(g_get_environ(), "GLIBC_TUNABLES", kMallocSettings, TRUE), &g_strfreev
    );
    // It ends with this process, also when that is killed while the engine is busy and does not see its input close.
    // The signal comes when the thread that starts the engine ends, which is the main one.
    const auto endWithUs = [](gpointer) { (void)::prctl(PR_SET_PDEATHSIG, SIGKILL); };
    if (g_spawn_async_with_fds(
            nullptr, arguments.data(), environment.get(), G_SPAWN_DO_NOT_REAP_CHILD, endWithUs, nullptr, &pid,
            theirInput.value, theirOutput.value, -1, &error
        )
        == FALSE) {
      std::string reason = error != nullptr ? error->message : "unknown error";
      g_clear_error(&error);
      return std::unexpected(std::move(reason));
    }
    std::shared_ptr<Engine> engine(new Engine);
    engine->m_program = program;
    engine->m_patience = patience;
    engine->m_turnLimit = turnLimit;
    engine->m_pid = pid;
    engine->m_input = ourInput.release();
    engine->m_output = ourOutput.release();
    engine->m_reader = g_unix_fd_add(
        engine->m_output, static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR),
        [](gint, GIOCondition, gpointer data) -> gboolean {
          // An answer may drop the last holder; the engine stays until its answers are out.
          const auto self = static_cast<Engine*>(data)->shared_from_this();
          return self->read() ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
        },
        engine.get()
    );
    kLog.debug("started {} as process {}", program.native(), pid);
    return engine;
  }

  std::expected<std::shared_ptr<Engine>, std::string> Engine::shared(const std::filesystem::path& program) {
    static std::weak_ptr<Engine> current;
    if (auto engine = current.lock(); engine && !engine->stopped() && engine->m_program == program) {
      return engine;
    }
    auto engine = start(program);
    if (engine) {
      current = *engine;
    }
    return engine;
  }

  Engine::~Engine() { release(); }

  std::uint32_t Engine::enroll(Document& document) {
    m_documents.emplace(++m_lastDocument, &document);
    return m_lastDocument;
  }

  void Engine::dismiss(std::uint32_t document) {
    m_documents.erase(document);
    if (m_stopped) {
      return;
    }
    // The answers are still counted, so that an engine which owes them is not taken for an idle one.
    for (auto& waiting : m_waiting | std::views::values) {
      if (waiting.document == document) {
        waiting.handler = nullptr;
      }
    }
    send(document, request::close(), nullptr);
  }

  void Engine::greet() {
    if (!std::exchange(m_greeted, true)) {
      send(0, request::hello(), [this](const Reply& reply) {
        if (const auto* hello = std::get_if<Hello>(&reply)) {
          m_operations.assign(hello->operations.begin(), hello->operations.end());
          for (const auto& language : hello->languages) {
            if (language.formats) {
              m_formatted.push_back(language.name);
            }
          }
        }
      });
    }
  }

  void Engine::send(std::uint32_t document, Request request, Handler handler) {
    if (++m_lastRequest == 0) {
      ++m_lastRequest; // 0 names an answer nobody asked for
    }
    const auto number = m_lastRequest;
    m_waiting.insert_or_assign(number, Waiting{.document = document, .handler = std::move(handler)});
    if (m_stopped) {
      // Answered from the loop like any other request.
      g_idle_add(
          [](gpointer data) -> gboolean {
            const std::unique_ptr<std::shared_ptr<Engine>> self(static_cast<std::shared_ptr<Engine>*>(data));
            auto waiting = std::exchange((*self)->m_waiting, {});
            for (auto& entry : waiting | std::views::values) {
              if (entry.handler && (*self)->m_documents.contains(entry.document)) {
                entry.handler(Failure{.message = (*self)->m_reason, .reason = FailureReason::Stopped});
              }
            }
            return G_SOURCE_REMOVE;
          },
          new std::shared_ptr<Engine>(shared_from_this())
      );
      return;
    }
    if (9 + request.fields.size() + request.content.size() > kRequestLimit) {
      request = {}; // an operation that does not exist: the engine refuses it and nothing changes
    }
    auto head = frameHead(request, number, document);
    m_queued += head.size() + request.content.size();
    m_outgoing.push_back(std::move(head));
    if (!request.content.empty()) {
      m_outgoing.push_back(std::move(request.content));
    }
    watchSilence();
    if (m_writer == 0) {
      write();
    }
  }

  void Engine::watchSilence() {
    if (m_waiting.empty() == (m_clock == 0)) {
      return;
    }
    if (m_waiting.empty()) {
      g_source_remove(std::exchange(m_clock, 0));
      return;
    }
    m_silence = 0;
    m_clock = g_timeout_add_seconds(
        1,
        [](gpointer data) -> gboolean {
          const auto self = static_cast<Engine*>(data)->shared_from_this();
          self->beat();
          return self->m_stopped ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
        },
        this
    );
  }

  void Engine::write() {
    std::size_t moved = 0;
    while (!m_outgoing.empty() && moved < m_turnLimit) {
      const auto& first = m_outgoing.front();
      const auto step = std::min(first.size() - m_sent, m_turnLimit - moved);
      const auto count = ::send(m_input, first.data() + m_sent, step, MSG_NOSIGNAL);
      if (count < 0 && errno == EINTR) {
        continue;
      }
      if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        break;
      }
      if (count < 0) {
        // The process has closed its input. Its output ends as well, and that is where it is noticed.
        kLog.debug("the engine takes no more input: {}", std::strerror(errno));
        m_outgoing.clear();
        m_sent = 0;
        m_queued = 0;
        break;
      }
      m_silence = 0;
      moved += static_cast<std::size_t>(count);
      m_sent += static_cast<std::size_t>(count);
      m_queued -= static_cast<std::size_t>(count);
      if (m_sent == first.size()) {
        m_outgoing.pop_front();
        m_sent = 0;
      }
    }
    watchWriting(!m_outgoing.empty());
  }

  void Engine::watchWriting(bool wanted) {
    if (wanted == (m_writer != 0)) {
      return;
    }
    if (!wanted) {
      g_source_remove(std::exchange(m_writer, 0));
      return;
    }
    m_writer = g_unix_fd_add(
        m_input, static_cast<GIOCondition>(G_IO_OUT | G_IO_HUP | G_IO_ERR),
        [](gint, GIOCondition, gpointer data) -> gboolean {
          static_cast<Engine*>(data)->write(); // removes this source itself once nothing is left
          return G_SOURCE_CONTINUE;
        },
        this
    );
  }

  bool Engine::read() {
    std::size_t moved = 0;
    while (moved < m_turnLimit) {
      const auto old = m_incoming.size();
      const auto step = std::min(kReadStep, m_turnLimit - moved);
      ssize_t count = 0;
      m_incoming.resize_and_overwrite(old + step, [&](char* bytes, std::size_t) {
        do {
          count = ::read(m_output, bytes + old, step);
        } while (count < 0 && errno == EINTR);
        return old + static_cast<std::size_t>(std::max<ssize_t>(count, 0));
      });
      if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        break;
      }
      if (count <= 0) {
        stop(count == 0 ? "the process ended" : std::format("its output cannot be read: {}", std::strerror(errno)));
        return false;
      }
      m_silence = 0;
      moved += static_cast<std::size_t>(count);
      if (!takeFrames()) {
        return false;
      }
    }
    return true;
  }

  bool Engine::takeFrames() {
    std::size_t at = 0;
    std::optional<std::string> wrong;
    // Each pass takes one frame of at least the four bytes of its length.
    while (!m_stopped && m_incoming.size() - at >= 4) {
      const std::size_t length = lengthAt(m_incoming, at);
      if (length > kReplyLimit) {
        wrong = std::format("a frame of {} bytes", length);
        break;
      }
      if (m_incoming.size() - at - 4 < length) {
        break;
      }
      std::expected<NumberedReply, std::string> reply;
      if (at == 0 && m_incoming.size() == length + 4) {
        // The buffer is this one frame, perhaps a whole file: it is handed on instead of copied.
        auto frame = std::exchange(m_incoming, {});
        frame.erase(0, 4);
        reply = readReply(std::move(frame));
      } else {
        reply = readReply(m_incoming.substr(at + 4, length));
        at += length + 4;
      }
      if (!reply) {
        wrong = std::move(reply.error());
        break;
      }
      deliver(std::move(*reply));
    }
    if (m_stopped) {
      return false;
    }
    if (wrong) {
      stop(std::format("a malformed frame: {}", *wrong));
      return false;
    }
    m_incoming.erase(0, at);
    if (m_incoming.empty() && m_incoming.capacity() > 4 * kReadStep) {
      m_incoming = {}; // the memory of a large answer goes with it
    }
    return true;
  }

  void Engine::deliver(NumberedReply reply) {
    if (reply.request == 0) {
      auto* rows = std::get_if<Rows>(&reply.reply);
      const auto found = rows != nullptr ? m_documents.find(rows->document) : m_documents.end();
      if (found != m_documents.end() && found->second->onRows) {
        found->second->onRows(std::move(*rows));
      }
      return;
    }
    auto waiting = m_waiting.extract(reply.request);
    if (waiting.empty()) {
      stop(std::format("an answer to request {}, which was not asked", reply.request));
      return;
    }
    m_answered = true;
    if (auto& handler = waiting.mapped().handler) {
      handler(std::move(reply.reply));
    }
    if (!m_stopped) {
      watchSilence();
    }
  }

  void Engine::beat() {
    if (++m_silence <= m_patience.count()) {
      return;
    }
    if (m_pid != 0) {
      (void)::kill(m_pid, SIGKILL); // it does not see that its input ends either
    }
    stop(std::format("no answer for {} seconds", m_patience.count()));
  }

  void Engine::kill() {
    if (m_pid != 0) {
      m_killed = true;
      (void)::kill(m_pid, SIGKILL);
    }
  }

  void Engine::stop(std::string reason) {
    if (m_stopped) {
      return;
    }
    const auto self = shared_from_this();
    m_stopped = true;
    m_reason = std::move(reason);
    kLog.warn("the text engine stopped: {}", m_reason);
    release();
    auto waiting = std::exchange(m_waiting, {});
    // In the order they were asked. A handler may close its document, or send again.
    std::vector<std::uint32_t> order;
    for (const auto number : waiting | std::views::keys) {
      order.push_back(number);
    }
    std::ranges::sort(order);
    for (const auto number : order) {
      auto& entry = waiting.at(number);
      if (entry.handler && m_documents.contains(entry.document)) {
        entry.handler(Failure{.message = m_reason, .reason = FailureReason::Stopped});
      }
    }
    std::vector<std::uint32_t> documents;
    for (const auto number : m_documents | std::views::keys) {
      documents.push_back(number);
    }
    for (const auto number : documents) {
      const auto found = m_documents.find(number);
      if (found != m_documents.end() && found->second->onStopped) {
        found->second->onStopped();
      }
    }
  }

  void Engine::release() {
    for (auto* source : {&m_reader, &m_writer, &m_clock}) {
      if (*source != 0) {
        g_source_remove(std::exchange(*source, 0));
      }
    }
    for (auto* fd : {&m_input, &m_output}) {
      if (*fd >= 0) {
        ::close(std::exchange(*fd, -1));
      }
    }
    m_outgoing.clear();
    m_incoming.clear();
    m_sent = 0;
    m_queued = 0;
    if (m_pid != 0) {
      collect(std::exchange(m_pid, 0), m_killed);
    }
  }

  Document::Document(std::shared_ptr<Engine> engine) : m_engine(std::move(engine)), m_number(m_engine->enroll(*this)) {}

  Document::~Document() { m_engine->dismiss(m_number); }

  void Document::send(Request request, Engine::Handler handler) {
    m_engine->send(m_number, std::move(request), std::move(handler));
  }
} // namespace luciole::incant
