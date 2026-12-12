#include "browser/workbench_model_state.h"
#include "fs/location_within.h"

#include <algorithm>
#include <numeric>
#include <utility>

namespace {
  using Want = luciole::WorkbenchWalks::Want;
}

void luciole::WorkbenchModel::State::readVisits() {
  visitRecords.reset();
  if (visits && location) {
    const auto& top = levels->empty() ? *location : levels->back().location;
    visitRecords = std::make_shared<const std::vector<VisitRecord>>(visits(top));
  }
}

// Lists the levels at `which` on a worker, so levels the cache does not know yet show their entries.
void luciole::WorkbenchModel::State::listAncestors(std::vector<std::size_t> which) {
  listingPending = !which.empty();
  listingWhich = which;
  if (!listingPending) {
    return;
  }
  std::vector<Location> folders;
  folders.reserve(which.size());
  for (const auto index : which) {
    folders.push_back((*levels)[index].location);
  }
  runJob<Listings>(
      listing, [folders = std::move(folders), token = listing] { return luciole::listAncestorLevels(folders, token); },
      [weak = weak_from_this(), serial = generation, which = std::move(which)](JobResult<Listings> reply) {
        const auto state = weak.lock();
        if (state && !state->detached && serial == state->generation) {
          state->listed(which, std::move(reply));
        }
      }
  );
}

// A listing that failed leaves the levels as they were.
void luciole::WorkbenchModel::State::listed(const std::vector<std::size_t>& which, JobResult<Listings> reply) {
  listingPending = false;
  auto next = *levels;
  for (std::size_t i = 0; reply && i < which.size() && i < reply->size(); ++i) {
    if (which[i] < next.size()) {
      next[which[i]].entries = std::move((*reply)[i]);
    }
  }
  levels = std::make_shared<const std::vector<MeasuredLevel>>(std::move(next));
  rebuild = true;
  pump();
}

void luciole::WorkbenchModel::State::relist(std::vector<std::size_t> which) {
  if (listingPending) {
    for (const auto index : listingWhich) {
      if (!std::ranges::contains(which, index)) {
        which.push_back(index);
      }
    }
    listing.cancel();
    listing = CancelToken();
  }
  listAncestors(std::move(which));
}

void luciole::WorkbenchModel::State::reachFar(std::span<const Location> changed, bool everywhere) {
  const auto holds = [&](const Location& folder) {
    return everywhere || std::ranges::any_of(changed, [&](const Location& c) { return locationWithin(c, folder); });
  };
  std::vector<std::size_t> direct;
  direct.reserve(levels->size());
  for (std::size_t i = 0; i < levels->size(); ++i) {
    const auto& folder = (*levels)[i].location;
    if (everywhere || std::ranges::any_of(changed, [&](const Location& c) { return c.parent() == folder; })) {
      direct.push_back(i);
    }
  }
  // Copied: a walk asked for again changes the walks, not their count.
  std::vector<Location> asked;
  asked.reserve(walks.walks().size());
  for (const auto& walk : walks.walks()) {
    if ((walk.want == Want::Ancestor || walk.want == Want::Jump) && holds(walk.location)) {
      asked.push_back(walk.location);
    }
  }
  for (const auto& folder : asked) {
    walks.reachWalk(folder);
  }
  if (!direct.empty()) {
    relist(std::move(direct));
  }
}

void luciole::WorkbenchModel::State::enter(const Location& folder) {
  listing.cancel();
  listing = CancelToken();
  listingWhich.clear();
  work.cancel();
  work = CancelToken();
  draft.reset();
  builtFrom.clear();
  ++generation;
  drops = cache.drops();
  location = folder;
  unmeasured = !measurable(folder);
  if (unmeasured) {
    levels = std::make_shared<const std::vector<MeasuredLevel>>();
    walks.clear();
    changes.watch(folder); // a location that is not local reports nothing and ends the watch of the one before
    rebuild = false;
    refinish = false;
    publishUnmeasured();
    return;
  }
  std::vector<Location> ancestors;
  std::vector<MeasuredLevel> chain;
  auto parent = folder.parent();
  for (std::size_t up = 0; parent && up < std::min(options.ancestorLevels, kMaxAncestors); ++up) {
    chain.push_back({.location = *parent, .entries = {}});
    ancestors.push_back(*parent);
    parent = parent->parent();
  }
  levels = std::make_shared<const std::vector<MeasuredLevel>>(std::move(chain));
  walks.enter(folder, ancestors);
  changes.watch(folder);
  readVisits();
  std::vector<std::size_t> every(levels->size());
  std::iota(every.begin(), every.end(), std::size_t{0});
  listAncestors(std::move(every));
  rebuild = true;
}

// The location is not measured: its snapshot says so at once, and nothing else is asked of it.
void luciole::WorkbenchModel::State::publishUnmeasured() {
  published = unmeasuredSnapshot(*location, settings, published ? published->serial + 1 : 1);
  notify();
}

// The folder itself changed on disk, or too many of its entries to walk each alone.
void luciole::WorkbenchModel::State::folderChanged() {
  if (detached || unmeasured || !location) {
    return;
  }
  walks.walkFolderAgain();
  pump();
}
