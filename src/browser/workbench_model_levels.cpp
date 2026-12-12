#include "browser/workbench_model_state.h"

#include <utility>

void luciole::WorkbenchModel::State::readVisits() {
  visitRecords.reset();
  if (visits && location) {
    const auto& top = levels->empty() ? *location : levels->back().location;
    visitRecords = std::make_shared<const std::vector<VisitRecord>>(visits(top));
  }
}

// Lists the ancestors on a worker, so levels the cache does not know yet show their entries.
void luciole::WorkbenchModel::State::listAncestors(std::vector<Location> folders) {
  listingPending = !folders.empty();
  if (!listingPending) {
    return;
  }
  runJob<Listings>(
      listing, [folders = std::move(folders), token = listing] { return luciole::listAncestorLevels(folders, token); },
      [weak = weak_from_this(), serial = generation](JobResult<Listings> reply) {
        const auto state = weak.lock();
        if (state && !state->detached && serial == state->generation) {
          state->listed(std::move(reply));
        }
      }
  );
}

// A listing that failed leaves the levels without entries.
void luciole::WorkbenchModel::State::listed(JobResult<Listings> reply) {
  listingPending = false;
  auto next = *levels;
  for (std::size_t i = 0; reply && i < next.size() && i < reply->size(); ++i) {
    next[i].entries = std::move((*reply)[i]);
  }
  levels = std::make_shared<const std::vector<MeasuredLevel>>(std::move(next));
  rebuild = true;
  pump();
}

void luciole::WorkbenchModel::State::enter(const Location& folder) {
  listing.cancel();
  listing = CancelToken();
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
  listAncestors(std::move(ancestors));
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
