#pragma once

#include "fs/cancel_token.h"
#include "fs/location.h"
#include "git/committed_file.h"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace luciole {
  // The largest text on either side of a comparison.
  inline constexpr std::size_t kDiffByteLimit = std::size_t{32} * 1024 * 1024;

  // A file's text beside the one the last commit has for it.
  struct ComparedFile {
    git::FileStatus status;
    std::string newer;
    // The committed one, empty for a new file; none when it is the one the reader was told of.
    std::optional<std::string> older;
    std::filesystem::path renamedFrom; // where the last commit has it; empty for the same place
  };

  // Why there is nothing to compare, as one plain sentence.
  struct ComparisonRefusal {
    std::string sentence;
    bool passing = false; // the file was being written: its next change is worth another try
  };

  // The committed version an open comparison has: git's name of its bytes, empty for a new file.
  using KnownVersion = std::optional<std::string>;

  // Blocking; run on a worker. Both texts must be UTF-8 without a NUL byte, at most kDiffByteLimit bytes long and hold
  // no private key material. With no known version a file without changes is refused, as there is nothing to open; with
  // one it is read as well, so that the open comparison can say so.
  std::expected<ComparedFile, ComparisonRefusal>
  readComparedFile(const Location& location, const KnownVersion& known, const CancelToken& token);

  // The same on a worker; done runs on the calling thread's main context, also after cancellation.
  void startComparedFileRead(
      Location location, KnownVersion known, const CancelToken& token,
      std::move_only_function<void(std::expected<ComparedFile, ComparisonRefusal>)> done
  );

  // Whether a file's changes can be shown, for the button that opens them.
  struct ComparisonOffer {
    std::filesystem::path program; // of the text engine; empty when it was not found
    git::FileState state = git::FileState::Outside;
    std::string reason; // why there is nothing to open; empty when there is
  };

  // On a worker: looks for the engine's program and, when it is there, asks git about the file.
  void startComparisonOffer(
      Location location, const CancelToken& token, std::move_only_function<void(ComparisonOffer)> done
  );
} // namespace luciole
