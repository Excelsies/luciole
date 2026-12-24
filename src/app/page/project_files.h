#pragma once

#include "fs/cancel_token.h"

#include <cstddef>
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

  struct ProjectFiles {
    std::vector<std::string> names; // below the root
    bool cut = false;               // there are more than kMostProjectFiles
  };
  // In a repository, what git tracks and what it does not ignore; no setting of the repository can make git run a
  // program or fetch anything for it. Elsewhere, and when git cannot be asked, the files of the root and of its
  // folders, without the hidden ones and without following links.
  ProjectFiles listProject(const Project& project, const CancelToken& token);

  struct Candidate {
    std::string name;
    std::string bytes; // UTF-8 without a NUL byte
  };
  struct Candidates {
    std::vector<Candidate> files;
    std::size_t next = 0;     // where to go on in the list
    std::size_t tooLarge = 0; // files passed over for their size
  };
  // Reads on from `next` and gives the regular text files that hold `name`: a few at once, and none when it has read
  // for a while without finding one. Links and what is not a file are passed over, and `except` is too.
  Candidates readCandidates(
      const std::filesystem::path& root, const std::vector<std::string>& names, std::size_t next, std::string_view name,
      const std::filesystem::path& except, const CancelToken& token
  );
} // namespace luciole
