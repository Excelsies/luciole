#pragma once

#include <cstdint>
#include <vector>

namespace luciole {
  // A hard-linked file a walk counted, at its owning name.
  struct HardLinkEntry {
    std::uint64_t inode = 0;
    std::uint64_t apparentBytes = 0;
    std::uint64_t allocatedBytes = 0;
    bool direct = false; // in the walk's root folder itself
  };

  // The counted hard-linked files of a finished walk, sorted by inode.
  struct HardLinks {
    std::vector<HardLinkEntry> entries;
  };
} // namespace luciole
