#pragma once

#include "browser/measured_tree.h"
#include "fs/cancel_token.h"
#include "fs/location.h"

#include <vector>

namespace luciole {
  using AncestorListings = std::vector<std::vector<ListedEntry>>;

  // Names and kinds of each folder's direct entries, in the order of `folders`, at most 4,096 each; a folder that
  // cannot be listed gives none. Blocking, for a worker.
  AncestorListings listAncestorLevels(const std::vector<Location>& folders, const CancelToken& token);
} // namespace luciole
