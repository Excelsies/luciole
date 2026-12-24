#pragma once

#include "fs/cancel_token.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>

// A file beside the version of it in the last commit of its repository. Blocks, so it is for worker threads.
namespace luciole::git {
  enum class FileState : std::uint8_t {
    Outside,   // in no repository, or in the part of one that git keeps for itself
    New,       // the last commit does not have it, or there is no commit
    Unchanged, // the same bytes
    Changed,   // other bytes, or too many to tell for nothing
    Unknown,   // git could not say
  };

  struct FileStatus {
    FileState state = FileState::Outside;
    std::filesystem::path root; // the folder of the repository's files
    std::filesystem::path path; // below it, with no link on the way
    std::string object;         // the name of the committed bytes; empty when there are none
    std::uint64_t size = 0;     // of them
    std::string detail;         // for the log, why git could not say
    bool operator==(const FileStatus&) const = default;
  };

  // Whether the last commit has other bytes for this file. Outside a repository, which looking at the folders above
  // the file tells, no program is run; inside one, git is asked once for the entry, and a second time when it finds
  // none for want of a commit.
  FileStatus examine(const std::filesystem::path& file, const CancelToken& token);

  enum class ReadProblem : std::uint8_t { TooLarge, TooLong, Missing, Cancelled, Failed };
  struct ReadFailure {
    ReadProblem problem = ReadProblem::Failed;
    std::string detail; // for the log
  };
  struct Committed {
    std::optional<std::string> bytes;  // none for a file the last commit does not have
    std::filesystem::path renamedFrom; // where the last commit has it, below the root; empty for the same place
  };

  // The committed bytes as the repository keeps them, up to `limit`. One that is new and whose rename is staged has
  // those of the file it was renamed from.
  std::expected<Committed, ReadFailure>
  readCommitted(const FileStatus& status, std::size_t limit, const CancelToken& token);
} // namespace luciole::git
