#pragma once

#include <cstdint>

namespace luciole {
  // The kinds of entry below a folder, counted per record like `totals`: a file with several names once in each folder
  // that has a name of it below. `files` of the totals less `links` and `special` is the regular files.
  struct MeasureKinds {
    std::uint64_t folders = 0;    // below, folders on other filesystems and unreadable ones included; not the folder
    std::uint64_t links = 0;      // symlinks among `files`
    std::uint64_t special = 0;    // fifos, sockets and devices among `files`
    std::uint64_t unreadable = 0; // folders, the record's own included, that could not be opened or read
    bool operator==(const MeasureKinds&) const = default;
  };
} // namespace luciole
