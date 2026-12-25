#include "app/page/editor_config.h"

#include "app/page/project_files.h"
#include "core/log.h"
#include "fs/background_job.h"
#include "fs/posix_fd.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <optional>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <variant>

namespace luciole {
  namespace {
    namespace fs = std::filesystem;
    constexpr Logger kLog("text-engine");
    constexpr const char* kName = ".editorconfig";

    // Its content; none when there is no such file.
    std::expected<std::optional<std::string>, std::string> readConfig(const fs::path& path, std::size_t limit) {
      // A pipe must not make this wait.
      const Fd file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY));
      if (!file.valid()) {
        if (errno == ENOENT) {
          return std::nullopt;
        }
        return std::unexpected(std::format("{}: {}", path.native(), std::strerror(errno)));
      }
      struct stat facts{};
      if (::fstat(file.get(), &facts) != 0 || !S_ISREG(facts.st_mode)) {
        return std::unexpected(std::format("{} is not a file", path.native()));
      }
      std::string bytes(limit + 1, '\0'); // one more than may be there, whatever size it claims
      std::size_t size = 0;
      while (size < bytes.size()) {
        const auto count = ::read(file.get(), bytes.data() + size, bytes.size() - size);
        if (count < 0 && errno == EINTR) {
          continue;
        }
        if (count < 0) {
          return std::unexpected(std::format("{}: {}", path.native(), std::strerror(errno)));
        }
        if (count == 0) {
          bytes.resize(size);
          if (bytes.contains('\0')) {
            return std::unexpected(std::format("{} is not text", path.native()));
          }
          return bytes;
        }
        size += static_cast<std::size_t>(count);
      }
      return std::unexpected(std::format("{} is too large", path.native()));
    }
  } // namespace

  std::expected<std::vector<incant::ConfigFile>, std::string>
  readEditorConfigs(const fs::path& file, const CancelToken& token) {
    std::vector<incant::ConfigFile> out;
    const auto root = projectOf(file).root;
    std::size_t left = kEditorConfigBytes;
    for (auto folder = file.parent_path(); !token.cancelled(); folder = folder.parent_path()) {
      auto read = readConfig(folder / kName, left);
      if (!read) {
        return std::unexpected(std::move(read.error()));
      }
      if (*read) {
        if (out.size() == kMostEditorConfigs) {
          return std::unexpected("there are too many of them");
        }
        left -= (*read)->size();
        out.push_back({.path = file.lexically_relative(folder).native(), .content = std::move(**read)});
      }
      if (folder == root || folder == folder.parent_path()) {
        break;
      }
    }
    return out;
  }

  EditorStyle::EditorStyle(incant::EditedText& text, fs::path file) : m_text(text), m_file(std::move(file)) { read(); }

  EditorStyle::~EditorStyle() { m_token.cancel(); }

  void EditorStyle::read() {
    m_token.cancel();
    m_token = CancelToken{};
    m_reading = true;
    using Reply = std::expected<std::vector<incant::ConfigFile>, std::string>;
    runJob<Reply>(
        m_token, [file = m_file, token = m_token] { return readEditorConfigs(file, token); },
        [this, alive = std::weak_ptr<int>(m_alive), token = m_token](JobResult<Reply> reply) {
          if (alive.expired() || token.cancelled()) {
            return;
          }
          if (reply && *reply) {
            take(**reply);
          } else {
            kLog.warn(
                "no .editorconfig counts for {}: {}", m_file.native(), reply ? reply->error() : reply.error().message
            );
            take({});
          }
        }
    );
  }

  void EditorStyle::take(const std::vector<incant::ConfigFile>& files) {
    m_text.ask(
        incant::request::configure(files),
        [this, alive = std::weak_ptr<int>(m_alive), token = m_token, none = files.empty()](const incant::Reply& reply) {
          if (alive.expired() || token.cancelled()) {
            return;
          }
          if (const auto* style = std::get_if<incant::Style>(&reply)) {
            m_reading = false;
            follow(*style);
            known();
            return;
          }
          const auto* const failure = std::get_if<incant::Failure>(&reply);
          kLog.warn(
              "no .editorconfig counts for {}: {}", m_file.native(), failure != nullptr ? failure->message : "no answer"
          );
          if (!none) {
            take({}); // until that is answered the engine, and so this, goes by the ones before
          } else {
            m_reading = false;
            known();
          }
        }
    );
  }

  void EditorStyle::whenKnown(std::move_only_function<void()> then) {
    if (m_known) {
      then();
      return;
    }
    m_waiting.push_back(std::move(then));
    if (!m_patience.active()) {
      m_patience.start(kPatience, [this] {
        kLog.warn("{} is saved before its .editorconfig files are read", m_file.native());
        known();
      });
    }
  }

  void EditorStyle::known() {
    m_known = true;
    m_patience.stop();
    const std::weak_ptr<int> alive = m_alive;
    for (auto& then : std::exchange(m_waiting, {})) {
      if (!alive.expired()) {
        then();
      }
    }
  }

  void EditorStyle::follow(const incant::Style& style) {
    m_tidies = style.tidies;
    if (std::exchange(m_tabWidth, style.tabWidth) != style.tabWidth && onTabWidth) {
      onTabWidth();
    }
  }

  void EditorStyle::tidy() {
    if ((m_tidies.lineEnds || m_tidies.textEnd)
        && m_text.modified()
        && !m_text.closed()
        && m_text.offers(incant::request::kTidy)) {
      m_text.edit(incant::request::tidy(m_tidies));
    }
  }
} // namespace luciole
