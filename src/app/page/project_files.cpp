#include "app/page/project_files.h"

#include "core/log.h"
#include "fs/open_below.h"
#include "fs/posix_fd.h"
#include "git/git_program.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <expected>
#include <fcntl.h>
#include <format>
#include <glib.h>
#include <sys/stat.h>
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
      std::vector<std::string> folders{""}; // still to be read, each with a / behind it
      const fs::directory_iterator end;
      // Folders count as well, so that the walk ends in a tree of folders alone.
      for (std::size_t seen = 0; !folders.empty() && !out.cut && !token.cancelled();) {
        const auto folder = std::move(folders.back());
        folders.pop_back();
        std::error_code error;
        for (fs::directory_iterator at(root / folder, error); !error && at != end && !token.cancelled();
             at.increment(error)) {
          if (seen++ == kMostProjectFiles) {
            out.cut = true;
            break;
          }
          const auto name = at->path().filename().native();
          if (name.starts_with('.')) {
            continue;
          }
          std::error_code unknown;
          const auto status = at->symlink_status(unknown);
          if (fs::is_directory(status)) {
            if (!isRepository(at->path())) {
              folders.push_back(std::format("{}{}/", folder, name));
            }
          } else if (fs::is_regular_file(status) || status.type() == fs::file_type::none) {
            // Of one that cannot be looked at, reading it tells so.
            out.names.push_back(folder + name);
          }
        }
        if (error && !saysNotThere(error.value())) {
          out.unread.push_back(folder.empty() ? "./" : folder);
        }
      }
      return out;
    }

    // A pipe does not make this wait.
    std::expected<Fd, int> openToRead(int folder, const std::string& name) {
      return openBelow(folder, name, O_RDONLY | O_NONBLOCK | O_NOCTTY);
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
      const auto file = openToRead(root, name);
      if (!file) {
        out.leftOut = saysNotThere(file.error()) ? std::nullopt : std::optional(LeftOutFor::Reading);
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
    const auto file = openToRead(folder.get(), name);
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
