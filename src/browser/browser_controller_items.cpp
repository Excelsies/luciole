#include "browser/browser_controller.h"

#include <algorithm>
#include <unordered_set>

namespace {
  constexpr std::size_t kKeptRecounts = 32; // changed Items counts a publish keeps on screen while they recount
} // namespace

// A count kept for a folder that changed since is not current: the row asks for the recount again.
bool luciole::BrowserController::folderItemsCurrent(EntryId id) const {
  const auto counted = m_folderItemsCache.find(id);
  const auto* entry = m_model.entry(id);
  return counted != m_folderItemsCache.end()
      && (!counted->second.etag || (entry != nullptr && entry->etag() == counted->second.etag));
}

// A changed count stays, with its old etag, until its recount lands: on-screen rows first, up to kKeptRecounts. The
// queue runs newest first, so the kept rows off screen go in first, then the rows on screen that were queued earlier,
// then the kept rows on screen.
std::unordered_set<luciole::EntryId> luciole::BrowserController::keepChangedFolderItems() {
  const std::unordered_set<EntryId> shown(m_visibleEntries.begin(), m_visibleEntries.end());
  std::vector<EntryId> offScreen;
  std::vector<EntryId> onScreen;
  for (const auto& [id, cached] : m_folderItemsCache) {
    const auto* entry = m_model.entry(id);
    if (entry
        && cached.count
        && cached.etag
        && entry->etag()
        && *entry->etag() != *cached.etag
        && m_model.visible(id)) {
      (shown.contains(id) ? onScreen : offScreen).push_back(id);
    }
  }
  onScreen.resize(std::min(onScreen.size(), kKeptRecounts));
  offScreen.resize(std::min(offScreen.size(), kKeptRecounts - onScreen.size()));
  std::unordered_set<EntryId> kept(offScreen.begin(), offScreen.end());
  kept.insert(onScreen.begin(), onScreen.end());
  if (kept.empty()) {
    return kept;
  }
  std::erase_if(m_folderItemsQueue, [&](EntryId id) { return kept.contains(id); });
  m_folderItemsQueue.reserve(m_folderItemsQueue.size() + kept.size());
  m_folderItemsQueue.insert(m_folderItemsQueue.end(), offScreen.begin(), offScreen.end());
  (void)std::ranges::stable_partition(m_folderItemsQueue, [&](EntryId id) {
    return !shown.contains(id) || kept.contains(id);
  });
  m_folderItemsQueue.insert(m_folderItemsQueue.end(), onScreen.begin(), onScreen.end());
  return kept;
}
