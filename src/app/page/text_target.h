#pragma once

#include "fs/location.h"
#include "fs/user_file_save.h"

#include <cstdint>
#include <optional>
#include <string>

namespace luciole {
  // A place to go to in a file, and what tells whether the file still is the one the place was found in. If not, the
  // name leads there, at the line nearest to the one it was in.
  struct TextTarget {
    Location file;
    std::uint32_t position = 0;
    std::uint32_t line = 0;
    std::string name;                                           // empty when only the position is known
    std::optional<UserFileIdentity> identity = std::nullopt;    // of the file as it was searched
    std::optional<std::uint64_t> editedRevision = std::nullopt; // of the text being edited, when found in that
    std::optional<std::uint64_t> spot = std::nullopt;           // in the editor that was left, which keeps it
  };
} // namespace luciole
