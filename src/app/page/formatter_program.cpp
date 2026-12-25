#include "app/page/formatter_program.h"

#include "core/log.h"
#include "fs/posix_fd.h"
#include "i18n/i18n.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <glib.h>
#include <memory>
#include <optional>
#include <poll.h>
#include <ranges>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

namespace luciole {
  namespace {
    namespace fs = std::filesystem;
    using Clock = std::chrono::steady_clock;
    constexpr Logger kLog("text-engine");
    constexpr std::chrono::milliseconds kCheck{50}; // of the token and of a program that closed nothing
    constexpr std::chrono::milliseconds kExitCheck{1};
    constexpr std::chrono::milliseconds kAfterEnd{200}; // for those it started to end their output as well
    constexpr std::size_t kStep = std::size_t{64} * 1024;
    constexpr std::size_t kComplaintBytes = 2000;
    constexpr std::size_t kShownComplaint = 200;

    // The program's path. A folder of PATH that is not absolute would be one of the project's.
    std::optional<std::string> findProgram(const std::string& program) {
      if (program.starts_with('/')) {
        return program;
      }
      const char* const path = std::getenv("PATH");
      std::string_view folders = path != nullptr ? path : "/usr/local/bin:/usr/bin:/bin";
      while (!folders.empty()) {
        const auto folder = folders.substr(0, folders.find(':'));
        folders.remove_prefix(std::min(folders.size(), folder.size() + 1));
        if (folder.starts_with('/')) {
          auto found = (fs::path(folder) / program).native();
          struct stat facts{};
          if (::stat(found.c_str(), &facts) == 0 && S_ISREG(facts.st_mode) && ::access(found.c_str(), X_OK) == 0) {
            return found;
          }
        }
      }
      return std::nullopt;
    }

    std::string withFile(std::string word, const std::string& file) {
      constexpr std::string_view kFile = "{file}";
      for (auto at = word.find(kFile); at != std::string::npos; at = word.find(kFile, at + file.size())) {
        word.replace(at, kFile.size(), file);
      }
      return word;
    }

    // In the new process, before the program is there: only what is safe after a fork.
    void setUpChild(gpointer /*data*/) {
      (void)::setpgid(0, 0);
      (void)::prctl(PR_SET_PDEATHSIG, SIGKILL); // the thread that waits for it lives until it has ended
    }

    // The process and its group, killed and collected in the end.
    struct Child {
      GPid pid = 0;
      Child() = default;
      ~Child() {
        if (pid != 0) {
          // Its number, and so the group's, is not given to another one before it is collected.
          (void)::kill(-pid, SIGKILL);
          (void)::kill(pid, SIGKILL);
          int status = 0;
          while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
          }
        }
      }
      Child(const Child&) = delete;
      Child& operator=(const Child&) = delete;
      Child(Child&&) = delete;
      Child& operator=(Child&&) = delete;
      // How it ended, once it did. It is not collected yet.
      std::optional<siginfo_t> ended() const {
        siginfo_t info{};
        const bool known = ::waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT) == 0;
        return known && info.si_pid == pid ? std::optional(info) : std::nullopt;
      }
    };

    // While it lives, a write to a pipe nobody reads is an error and not the end of this process.
    class NoPipeSignal {
    public:
      NoPipeSignal() {
        sigemptyset(&m_pipe);
        sigaddset(&m_pipe, SIGPIPE);
        sigset_t pending{};
        sigpending(&pending);
        m_wasPending = sigismember(&pending, SIGPIPE) == 1;
        pthread_sigmask(SIG_BLOCK, &m_pipe, &m_before);
      }
      ~NoPipeSignal() {
        const timespec now{};
        while (!m_wasPending && sigtimedwait(&m_pipe, nullptr, &now) < 0 && errno == EINTR) {
        }
        pthread_sigmask(SIG_SETMASK, &m_before, nullptr);
      }
      NoPipeSignal(const NoPipeSignal&) = delete;
      NoPipeSignal& operator=(const NoPipeSignal&) = delete;
      NoPipeSignal(NoPipeSignal&&) = delete;
      NoPipeSignal& operator=(NoPipeSignal&&) = delete;

    private:
      sigset_t m_pipe{};
      sigset_t m_before{};
      bool m_wasPending = false;
    };

    // Reads what is there; false at the end of the stream or when it cannot be read.
    bool take(int fd, std::string& into) {
      std::array<char, kStep> buffer{};
      const auto got = ::read(fd, buffer.data(), buffer.size());
      if (got > 0) {
        into.append(buffer.data(), static_cast<std::size_t>(got));
        return true;
      }
      return got < 0 && (errno == EINTR || errno == EAGAIN);
    }

    // Writes what fits; false once all is written or nobody reads it.
    bool give(int fd, std::string_view& text) {
      const auto written = ::write(fd, text.data(), std::min(text.size(), kStep));
      if (written < 0) {
        return errno == EINTR || errno == EAGAIN;
      }
      text.remove_prefix(static_cast<std::size_t>(written));
      return !text.empty();
    }

    // The first line that says something, as a sentence can hold it.
    std::string shownComplaint(std::string_view text) {
      std::string out;
      const std::unique_ptr<gchar, decltype(&g_free)> valid(
          g_utf8_make_valid(text.data(), static_cast<gssize>(text.size())), &g_free
      );
      for (const char* at = valid.get(); *at != '\0' && out.size() < kShownComplaint; at = g_utf8_next_char(at)) {
        if (*at == '\n' && !out.empty()) {
          break;
        }
        if (g_unichar_isprint(g_utf8_get_char(at)) != FALSE) {
          out.append(at, g_utf8_next_char(at));
        }
      }
      return out;
    }

    struct Pipes {
      Fd input;
      Fd output;
      Fd complaints;
    };

    std::expected<Pipes, std::string>
    start(const std::string& program, const std::vector<std::string>& command, const fs::path& file, Child& child) {
      std::vector<std::string> words{program};
      for (const auto& word : command | std::views::drop(1)) {
        words.push_back(withFile(word, file.native()));
      }
      std::vector<gchar*> argv;
      argv.reserve(words.size() + 1);
      for (auto& word : words) {
        argv.push_back(word.data());
      }
      argv.push_back(nullptr);
      auto* environment = g_get_environ();
      // They name the click that started Luciole or its window, which is not the formatter's.
      environment = g_environ_unsetenv(environment, "XDG_ACTIVATION_TOKEN");
      environment = g_environ_unsetenv(environment, "DESKTOP_STARTUP_ID");
      const std::unique_ptr<gchar*, decltype(&g_strfreev)> owned(environment, &g_strfreev);
      int input = -1;
      int output = -1;
      int complaints = -1;
      GError* error = nullptr;
      if (g_spawn_async_with_pipes(
              file.parent_path().c_str(), argv.data(), environment,
              static_cast<GSpawnFlags>(G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_CLOEXEC_PIPES), &setUpChild, nullptr,
              &child.pid, &input, &output, &complaints, &error
          )
          == FALSE) {
        const std::unique_ptr<GError, decltype(&g_error_free)> reason(error, &g_error_free);
        child.pid = 0;
        return std::unexpected(
            i18n::tr("editing.format.not-started", "program", command.front(), "reason", reason->message)
        );
      }
      (void)::fcntl(input, F_SETFL, ::fcntl(input, F_GETFL) | O_NONBLOCK);
      return Pipes{.input = Fd(input), .output = Fd(output), .complaints = Fd(complaints)};
    }

    std::expected<std::string, std::string> judged(
        const std::string& program, const siginfo_t& end, std::string output, const std::string& complaint, bool hadText
    ) {
      if (end.si_code != CLD_EXITED) {
        return std::unexpected(i18n::tr("editing.format.killed", "program", program));
      }
      if (end.si_status != 0) {
        const auto said = shownComplaint(complaint);
        return std::unexpected(
            said.empty() ? i18n::tr("editing.format.failed", "program", program, "status", end.si_status)
                         : i18n::tr("editing.format.complained", "program", program, "complaint", said)
        );
      }
      if (output.empty() && hadText) {
        return std::unexpected(i18n::tr("editing.format.empty", "program", program));
      }
      if (g_utf8_validate_len(output.data(), output.size(), nullptr) == FALSE) { // a NUL byte is not valid
        return std::unexpected(i18n::tr("editing.format.not-text", "program", program));
      }
      return output;
    }
  } // namespace

  std::expected<std::string, std::string> runFormatter(
      const std::vector<std::string>& command, const fs::path& file, std::string_view text,
      const FormatterLimits& limits, const CancelToken& token
  ) {
    const auto& name = command.front();
    const auto program = findProgram(name);
    if (!program) {
      return std::unexpected(i18n::tr("editing.format.not-found", "program", name));
    }
    const auto deadline = Clock::now() + limits.time;
    Child child;
    auto pipes = start(*program, command, file, child);
    if (!pipes) {
      return std::unexpected(std::move(pipes.error()));
    }
    const NoPipeSignal quiet;
    const bool hadText = !text.empty();
    if (!hadText) {
      pipes->input = Fd();
    }
    std::string output;
    std::string complaint;
    std::optional<siginfo_t> end;
    Clock::time_point enough = deadline; // once it has ended
    while (!end || pipes->output.valid() || pipes->complaints.valid()) {
      if (token.cancelled()) {
        return std::unexpected(i18n::tr("common.cancelled-message"));
      }
      const auto now = Clock::now();
      if (now >= deadline && !end) {
        const auto seconds = std::chrono::ceil<std::chrono::seconds>(limits.time).count();
        return std::unexpected(i18n::tr("editing.format.too-long", "program", name, "seconds", seconds));
      }
      if (!end) {
        end = child.ended();
        if (end) {
          (void)::kill(-child.pid, SIGKILL); // what it left behind may hold its output open
          pipes->input = Fd();
          enough = now + kAfterEnd;
        }
      }
      std::array<pollfd, 3> ends{
          pollfd{.fd = pipes->input.get(), .events = POLLOUT, .revents = 0},
          pollfd{.fd = pipes->output.get(), .events = POLLIN, .revents = 0},
          pollfd{.fd = pipes->complaints.get(), .events = POLLIN, .revents = 0},
      };
      const bool open = pipes->output.valid() || pipes->complaints.valid();
      const auto left = std::max(
          std::chrono::milliseconds(0), std::chrono::ceil<std::chrono::milliseconds>((end ? enough : deadline) - now)
      );
      const auto wait = std::min(left, open ? kCheck : kExitCheck);
      if (::poll(ends.data(), ends.size(), static_cast<int>(wait.count())) < 0) {
        continue; // interrupted
      }
      // All it wrote was in the pipe when it ended. Whoever still holds that is a process that left the group.
      if (end && now >= enough && ends[1].revents == 0) {
        break;
      }
      if (ends[0].revents != 0 && !give(pipes->input.get(), text)) {
        pipes->input = Fd();
      }
      if (ends[1].revents != 0 && !take(pipes->output.get(), output)) {
        pipes->output = Fd();
      }
      if (output.size() > limits.output) {
        return std::unexpected(i18n::tr("editing.format.too-much", "program", name));
      }
      if (ends[2].revents != 0 && !take(pipes->complaints.get(), complaint)) {
        pipes->complaints = Fd();
      }
      complaint.resize(std::min(complaint.size(), kComplaintBytes));
    }
    auto out = judged(name, *end, std::move(output), complaint, hadText);
    if (!out) {
      kLog.warn("{} was not formatted: {}", file.native(), out.error());
    }
    return out;
  }
} // namespace luciole
