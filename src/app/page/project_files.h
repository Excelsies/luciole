#pragma once

#include "fs/cancel_token.h"
#include "fs/user_file_save.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The files of the project a file belongs to, and those among them whose bytes hold a name. Everything here blocks and
// runs on a worker.
namespace luciole {
  inline constexpr std::size_t kMostProjectFiles = 200'000;
  inline constexpr std::size_t kProjectFileLimit = std::size_t{4} * 1024 * 1024; // a larger file is not searched

  struct Project {
    std::filesystem::path root;
    bool repository = false;
  };
  // The nearest folder above `file` that holds .git, else the file's own folder.
  Project projectOf(const std::filesystem::path& file);

  // Who says which files are the project's.
  enum class ListedBy : std::uint8_t {
    Git,
    FailedGit,    // it is a repository, but git did not list it: files it ignores may be among them
    NoRepository, // nobody but the folders
  };
  struct ProjectFiles {
    std::vector<std::string> names;  // below the root
    bool cut = false;                // there are more than kMostProjectFiles
    std::vector<std::string> unread; // folders below the root that could not be read to their end, with a / behind each
    ListedBy by = ListedBy::Git;
  };
  // In a repository, what git tracks and what it does not ignore; no setting of the repository can make git run a
  // program or fetch anything for it. Elsewhere, and when git cannot be asked, the files of the root and of its
  // folders, without the hidden ones and without following links; a folder that cannot be read does not end that. The
  // files of a repository inside this one are never among them.
  ProjectFiles listProject(const Project& project, const CancelToken& token);

  // The regular file with this name below `root` now, reached through no link; none when there is no such file.
  std::optional<UserFileIdentity> projectFileIdentity(const std::filesystem::path& root, const std::string& name);

  struct Candidate {
    std::string name;
    std::string bytes; // UTF-8 without a NUL byte
    UserFileIdentity identity;
  };
  // Why a file, or what is in a folder, is not searched although it has the name, or may have it.
  enum class LeftOutFor : std::uint8_t {
    Size,    // it may have it
    Reading, // it cannot be read, so it may have it
    Text,    // its bytes hold the name, as UTF-8 or UTF-16, but it is not UTF-8 or has a NUL byte
    Engine,  // which refused it
    Folder,  // it is one that could not be read
  };
  struct LeftOutFile {
    std::string name;
    LeftOutFor why = LeftOutFor::Size;
    std::string reason = {}; // NOLINT(readability-redundant-member-init) the engine's
  };
  struct Candidates {
    std::vector<Candidate> files;
    std::size_t next = 0; // where to go on in the list
    std::vector<LeftOutFile> leftOut;
  };
  // Reads on from `next` and gives the regular text files that hold `name`: a few at once, and none when it has read
  // for a while without finding one. What is no file any more or is behind a link is passed over, and so is `except`,
  // also under another name.
  Candidates readCandidates(
      const std::filesystem::path& root, const std::vector<std::string>& names, std::size_t next, std::string_view name,
      const std::filesystem::path& except, const CancelToken& token
  );
} // namespace luciole
