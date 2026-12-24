#include "app/page/project_files.h"

#include "core/log.h"
#include "fs/posix_fd.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <glib.h>
#include <memory>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace luciole {
  namespace {
    namespace fs = std::filesystem;
    constexpr Logger kLog("text-engine");
    constexpr std::size_t kMostListBytes = std::size_t{64} * 1024 * 1024;
    constexpr auto kGitPatience = std::chrono::seconds(30);
    // One call of readCandidates() ends once it has any of these.
    constexpr std::size_t kFilesAtOnce = 4;
    constexpr std::size_t kFoundBytesAtOnce = kProjectFileLimit;
    constexpr std::size_t kReadBytesAtOnce = std::size_t{32} * 1024 * 1024;
    constexpr std::size_t kFilesReadAtOnce = 2000;

    using Strings = std::unique_ptr<char*, decltype(&g_strfreev)>;

    // The environment of this process without what steers git, and with what keeps it from asking, locking, fetching
    // and looking above the root.
    Strings gitEnvironment(const fs::path& root) {
      Strings from(g_get_environ(), &g_strfreev);
      const Strings names(g_listenv(), &g_strfreev);
      auto* out = from.release();
      for (auto* const* name = names.get(); *name != nullptr; ++name) {
        if (std::string_view(*name).starts_with("GIT_")) {
          out = g_environ_unsetenv(out, *name);
        }
      }
      out = g_environ_setenv(out, "GIT_NO_LAZY_FETCH", "1", TRUE);
      out = g_environ_setenv(out, "GIT_OPTIONAL_LOCKS", "0", TRUE);
      out = g_environ_setenv(out, "GIT_TERMINAL_PROMPT", "0", TRUE);
      out = g_environ_setenv(out, "GIT_CEILING_DIRECTORIES", root.parent_path().c_str(), TRUE);
      return {out, &g_strfreev};
    }

    // Everything the program writes, or nothing when it fails, writes too much, takes too long or is cancelled.
    std::optional<std::string>
    outputOf(std::vector<const char*> arguments, const Strings& environment, const CancelToken& token) {
      arguments.push_back(nullptr);
      GPid pid = 0;
      int output = -1;
      GError* error = nullptr;
      const auto flags = static_cast<GSpawnFlags>(
          G_SPAWN_SEARCH_PATH_FROM_ENVP | G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDERR_TO_DEV_NULL
      );
      if (g_spawn_async_with_pipes(
              nullptr, const_cast<char**>(arguments.data()), environment.get(), flags, nullptr, nullptr, &pid, nullptr,
              &output, nullptr, &error
          )
          == FALSE) {
        kLog.warn("{} does not start: {}", arguments.front(), error->message);
        g_error_free(error);
        return std::nullopt;
      }
      const Fd from(output);
      const auto until = std::chrono::steady_clock::now() + kGitPatience;
      std::string out;
      bool whole = false;
      std::array<char, 65536> part{};
      while (!token.cancelled() && std::chrono::steady_clock::now() < until && out.size() <= kMostListBytes) {
        pollfd wait{.fd = from.get(), .events = POLLIN, .revents = 0};
        if (::poll(&wait, 1, 100) <= 0) {
          continue; // looks at the token again
        }
        const auto count = ::read(from.get(), part.data(), part.size());
        if (count < 0 && errno == EINTR) {
          continue;
        }
        if (count <= 0) {
          whole = count == 0;
          break;
        }
        out.append(part.data(), static_cast<std::size_t>(count));
      }
      if (!whole) {
        (void)::kill(pid, SIGKILL);
      }
      int status = 0;
      while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
      }
      g_spawn_close_pid(pid);
      return whole && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? std::optional(std::move(out)) : std::nullopt;
    }

    std::optional<ProjectFiles> listRepository(const fs::path& root, const CancelToken& token) {
      const auto listed = outputOf(
          {"git", "--no-optional-locks", "-c", "core.fsmonitor=false", "-c", "core.hooksPath=/dev/null", "-C",
           root.c_str(), "ls-files", "-z", "--cached", "--others", "--exclude-standard", "--deduplicate"},
          gitEnvironment(root), token
      );
      if (!listed) {
        return std::nullopt;
      }
      ProjectFiles out;
      for (std::size_t at = 0; at < listed->size();) {
        const auto end = std::min(listed->find('\0', at), listed->size());
        if (out.names.size() == kMostProjectFiles) {
          out.cut = true;
          break;
        }
        if (end > at && (*listed)[end - 1] != '/') { // a repository inside this one is listed as a folder
          out.names.push_back(listed->substr(at, end - at));
        }
        at = end + 1;
      }
      return out;
    }

    ProjectFiles walkFolder(const fs::path& root, const CancelToken& token) {
      ProjectFiles out;
      std::error_code error;
      fs::recursive_directory_iterator at(root, fs::directory_options::skip_permission_denied, error);
      const fs::recursive_directory_iterator end;
      // Folders count as well, so that the walk ends in a tree of folders alone.
      for (std::size_t seen = 0; !error && at != end && !token.cancelled(); at.increment(error), ++seen) {
        if (seen == kMostProjectFiles) {
          out.cut = true;
          break;
        }
        std::error_code ignored;
        const auto status = at->symlink_status(ignored);
        if (at->path().filename().native().starts_with('.')) {
          at.disable_recursion_pending();
        } else if (fs::is_regular_file(status)) {
          out.names.push_back(at->path().lexically_relative(root).native());
        }
      }
      return out;
    }

    struct Text {
      std::string bytes;
      std::size_t read = 0;
      bool tooLarge = false;
    };

    // The file's bytes when it is text; no bytes otherwise.
    Text readText(int root, const std::string& name) {
      Text out;
      // A pipe must not make this wait, and a link may lead out of the project.
      const Fd file(::openat(root, name.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY));
      struct stat facts{};
      if (!file.valid() || ::fstat(file.get(), &facts) != 0 || !S_ISREG(facts.st_mode)) {
        return out;
      }
      if (static_cast<std::uint64_t>(facts.st_size) > kProjectFileLimit) {
        out.tooLarge = true;
        return out;
      }
      out.bytes.resize(static_cast<std::size_t>(facts.st_size));
      while (out.read < out.bytes.size()) {
        const auto count = ::read(file.get(), out.bytes.data() + out.read, out.bytes.size() - out.read);
        if (count < 0 && errno == EINTR) {
          continue;
        }
        if (count <= 0) {
          break; // it became shorter, or cannot be read
        }
        out.read += static_cast<std::size_t>(count);
      }
      out.bytes.resize(out.read);
      return out;
    }
  } // namespace

  Project projectOf(const fs::path& file) {
    const auto own = file.parent_path();
    for (auto folder = own;; folder = folder.parent_path()) {
      std::error_code error;
      if (fs::exists(fs::symlink_status(folder / ".git", error))) {
        return {.root = folder, .repository = true};
      }
      if (folder == folder.parent_path()) {
        return {.root = own, .repository = false};
      }
    }
  }

  ProjectFiles listProject(const Project& project, const CancelToken& token) {
    if (project.repository) {
      if (auto listed = listRepository(project.root, token)) {
        return std::move(*listed);
      }
      if (!token.cancelled()) {
        kLog.warn("git does not list {}: its folders are searched", project.root.native());
      }
    }
    return walkFolder(project.root, token);
  }

  Candidates readCandidates(
      const fs::path& root, const std::vector<std::string>& names, std::size_t next, std::string_view name,
      const fs::path& except, const CancelToken& token
  ) {
    Candidates out{.files = {}, .next = names.size(), .tooLarge = 0};
    const Fd folder(::open(root.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC));
    if (!folder.valid() || name.empty()) {
      return out;
    }
    const auto skipped = except.lexically_relative(root).native();
    std::size_t read = 0;
    std::size_t found = 0;
    std::size_t at = next;
    for (; at < names.size() && !token.cancelled(); ++at) {
      const bool enough = out.files.size() == kFilesAtOnce
          || found >= kFoundBytesAtOnce
          || read >= kReadBytesAtOnce
          || at - next == kFilesReadAtOnce;
      if (enough) {
        break;
      }
      if (names[at] == skipped) {
        continue;
      }
      auto text = readText(folder.get(), names[at]);
      read += text.read;
      out.tooLarge += text.tooLarge ? 1 : 0;
      if (!text.bytes.contains(name)
          || g_utf8_validate_len(text.bytes.data(), text.bytes.size(), nullptr) == FALSE) { // a NUL byte is not valid
        continue;
      }
      found += text.bytes.size();
      out.files.push_back({.name = names[at], .bytes = std::move(text.bytes)});
    }
    out.next = at;
    return out;
  }
} // namespace luciole
