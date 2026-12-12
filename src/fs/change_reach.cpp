#include "fs/change_reach.h"

#include "fs/transfer_types.h"

#include <algorithm>
#include <optional>
#include <string>

namespace {
  using luciole::Location;

  constexpr std::size_t kMaxDepth = 256; // parents followed from a location to the folder

  // The direct child of `folder` that is `location` or holds it, with `direct` saying whether a location that is the
  // child itself counts; none for the folder itself and for what lies outside it.
  std::optional<std::string> childHolding(const Location& folder, const Location& location, bool direct) {
    if (luciole::transferLocationsEqual(location, folder) || !luciole::transferLocationInside(location, folder)) {
      return std::nullopt;
    }
    auto current = location;
    for (std::size_t depth = 0; depth < kMaxDepth; ++depth) {
      const auto parent = current.parent();
      if (!parent) {
        return std::nullopt;
      }
      if (luciole::transferLocationsEqual(*parent, folder)) {
        return depth > 0 || direct ? current.basename() : std::nullopt;
      }
      current = *parent;
    }
    return std::nullopt;
  }

  void add(luciole::Reach& reach, const std::optional<std::string>& child) {
    if (!child || reach.whole || std::ranges::contains(reach.children, *child)) {
      return;
    }
    if (reach.children.size() >= luciole::Reach::kMaxChildren) {
      reach.whole = true;
      reach.children.clear();
      return;
    }
    reach.children.push_back(*child);
  }
} // namespace

luciole::Reach luciole::reachBelow(const Location& folder, std::span<const Location> changed) {
  Reach reach;
  if (changed.size() > Reach::kMaxLocations) {
    reach.whole = true;
    return reach;
  }
  for (const auto& location : changed) {
    add(reach, childHolding(folder, location, false));
  }
  return reach;
}

luciole::Reach luciole::reachBelowFolder(const Location& folder, const Location& changedFolder) {
  Reach reach;
  add(reach, childHolding(folder, changedFolder, true));
  return reach;
}
