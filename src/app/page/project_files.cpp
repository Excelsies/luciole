#include "app/page/project_files.h"

#include "core/log.h"
#include "fs/posix_fd.h"
#include "git/git_program.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <expected>
#include <fcntl.h>
#include <glib.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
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

    bool isRepository(const fs::path& folder) {
      std::error_code error;
      return fs::exists(fs::symlink_status(folder / ".git", error));
    }

    std::optional<ProjectFiles> listRepository(const fs::path& root, const CancelToken& token) {
      const auto listed = git::run(
          root, {"ls-files", "-z", "--cached", "--others", "--exclude-standard", "--deduplicate"},
          {.output = kMostListBytes, .time = kGitPatience}, token
      );
      if (!listed || listed->status != 0) {
        return std::nullopt;
      }
      const std::string_view names = listed->bytes;
      ProjectFiles out;
      for (std::size_t at = 0; at < names.size();) {
        const auto end = std::min(names.find('\0', at), names.size());
        if (out.names.size() == kMostProjectFiles) {
          out.cut = true;
          break;
        }
        if (end > at && names[end - 1] != '/') { // a repository inside this one is listed as a folder
          out.names.emplace_back(names.substr(at, end - at));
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
        const bool repository = fs::is_directory(status) && isRepository(at->path());
        if (repository || at->path().filename().native().starts_with('.')) {
          at.disable_recursion_pending();
        } else if (fs::is_regular_file(status)) {
          out.names.push_back(at->path().lexically_relative(root).native());
        }
      }
      return out;
    }

    // Opens a file below a folder for reading, unless a part of its name is a link, which may lead out of there. A pipe
    // does not make this wait. The error is the system's number.
    std::expected<Fd, int> openBelow(int folder, const std::string& name) {
      constexpr int kFlags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY;
      struct open_how how{};
      how.flags = kFlags;
      how.resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS;
      if (Fd file(static_cast<int>(::syscall(SYS_openat2, folder, name.c_str(), &how, sizeof(how)))); file.valid()) {
        return file;
      }
      if (errno != ENOSYS && errno != EPERM) {
        return std::unexpected(errno);
      }
      // Where that call is not there or not allowed, step by step.
      Fd at;
      std::size_t start = 0;
      for (auto end = name.find('/'); end != std::string::npos; start = end + 1, end = name.find('/', start)) {
        const auto part = name.substr(start, end - start);
        if (part.empty() || part == "..") {
          return std::unexpected(ENOENT);
        }
        Fd next(::openat(at.valid() ? at.get() : folder, part.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (!next.valid()) {
          return std::unexpected(errno);
        }
        at = std::move(next);
      }
      Fd file(::openat(at.valid() ? at.get() : folder, name.c_str() + start, kFlags));
      if (!file.valid()) {
        return std::unexpected(errno);
      }
      return file;
    }

    // Whether that says that there is no such file, or that a link or a folder is in its place.
    bool saysNoFile(int error) {
      return error == ENOENT || error == ENOTDIR || error == ELOOP || error == EXDEV || error == ENXIO;
    }

    struct Text {
      std::string bytes;
      UserFileIdentity identity;
      std::size_t read = 0;
      std::optional<LeftOutFor> leftOut = std::nullopt;
    };

    // The file's bytes when it is text; no bytes otherwise.
    Text readText(int root, const std::string& name) {
      Text out;
      const auto file = openBelow(root, name);
      if (!file) {
        out.leftOut = saysNoFile(file.error()) ? std::nullopt : std::optional(LeftOutFor::Reading);
        return out;
      }
      struct stat facts{};
      if (::fstat(file->get(), &facts) != 0 || !S_ISREG(facts.st_mode)) {
        return out;
      }
      out.identity = identityOf(facts);
      if (static_cast<std::uint64_t>(facts.st_size) > kProjectFileLimit) {
        out.leftOut = LeftOutFor::Size;
        return out;
      }
      out.bytes.resize(static_cast<std::size_t>(facts.st_size));
      while (out.read < out.bytes.size()) {
        const auto count = ::read(file->get(), out.bytes.data() + out.read, out.bytes.size() - out.read);
        if (count < 0 && errno == EINTR) {
          continue;
        }
        if (count < 0) {
          out.leftOut = LeftOutFor::Reading;
          break;
        }
        if (count == 0) {
          break; // it became shorter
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
      if (isRepository(folder)) {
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
    auto walked = walkFolder(project.root, token);
    walked.by = project.repository ? ListedBy::FailedGit : ListedBy::NoRepository;
    return walked;
  }

  std::optional<UserFileIdentity> projectFileIdentity(const fs::path& root, const std::string& name) {
    const Fd folder(::open(root.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC));
    if (!folder.valid()) {
      return std::nullopt;
    }
    const auto file = openBelow(folder.get(), name);
    struct stat facts{};
    if (!file || ::fstat(file->get(), &facts) != 0 || !S_ISREG(facts.st_mode)) {
      return std::nullopt;
    }
    return identityOf(facts);
  }

  Candidates readCandidates(
      const fs::path& root, const std::vector<std::string>& names, std::size_t next, std::string_view name,
      const fs::path& except, const CancelToken& token
  ) {
    Candidates out{.files = {}, .next = names.size(), .leftOut = {}};
    const Fd folder(::open(root.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC));
    if (!folder.valid() || name.empty()) {
      return out;
    }
    const auto skipped = except.lexically_relative(root).native();
    struct stat excepted{};
    const bool exists = ::stat(except.c_str(), &excepted) == 0;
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
      if (exists && text.identity.device == excepted.st_dev && text.identity.inode == excepted.st_ino) {
        continue;
      }
      read += text.read;
      const bool holds = !text.leftOut && text.bytes.contains(name);
      if (holds && g_utf8_validate_len(text.bytes.data(), text.bytes.size(), nullptr) == FALSE) {
        text.leftOut = LeftOutFor::Text; // a NUL byte is not valid either
      }
      if (text.leftOut) {
        out.leftOut.push_back({.name = names[at], .why = *text.leftOut});
      }
      if (!holds || text.leftOut) {
        continue;
      }
      found += text.bytes.size();
      out.files.push_back({.name = names[at], .bytes = std::move(text.bytes), .identity = text.identity});
    }
    out.next = at;
    return out;
  }
} // namespace luciole
