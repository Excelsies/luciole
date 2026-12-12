#pragma once

#include "fs/location.h"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace luciole {
  // The direct children of a folder that hold a change two or more levels down, which neither the folder's monitor nor
  // the application's own change notice names.
  struct Reach {
    static constexpr std::size_t kMaxLocations = 256; // locations read from one notice; more is `whole`
    static constexpr std::size_t kMaxChildren = 16;   // children named; more is `whole`
    static constexpr std::size_t kMaxSwept = 32;      // folder rows read when the window gets focus back
    static constexpr std::size_t kMaxScanned = 256;   // rows looked at for them

    std::vector<std::string> children;
    bool whole = false; // too much changed to name: the folder is read again as a whole
  };

  // For the locations an operation changed. A location that is a direct child of `folder`, or the folder itself, or
  // outside it, adds nothing: the folder's monitor and the notice of the application cover those. Lexical, like the
  // notice.
  Reach reachBelow(const Location& folder, std::span<const Location> changed);

  // For a change inside `changedFolder`: the child of `folder` that is `changedFolder` or holds it; none when
  // `changedFolder` is `folder` or lies outside it.
  Reach reachBelowFolder(const Location& folder, const Location& changedFolder);
} // namespace luciole
