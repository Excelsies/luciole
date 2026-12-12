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

// A changed count stays, with its old etag, until its recount lands: on-screen rows first, up to kKeptRecounts.
// The queue runs newest first, so the on-screen rows go in last.
std::vector<luciole::EntryId> luciole::BrowserController::keepChangedFolderItems() {
  const std::unordered_set<EntryId> shown(m_visibleEntries.begin(), m_visibleEntries.end());
  std::vector<EntryId> kept;
  std::vector<EntryId> onScreen;
  for (const auto& [id, cached] : m_folderItemsCache) {
    const auto* entry = m_model.entry(id);
    if (entry
        && cached.count
        && cached.etag
        && entry->etag()
        && *entry->etag() != *cached.etag
        && m_model.visible(id)) {
      (shown.contains(id) ? onScreen : kept).push_back(id);
    }
  }
  onScreen.resize(std::min(onScreen.size(), kKeptRecounts));
  kept.resize(std::min(kept.size(), kKeptRecounts - onScreen.size()));
  kept.insert(kept.end(), onScreen.begin(), onScreen.end());
  for (const auto id : kept) {
    std::erase(m_folderItemsQueue, id);
    m_folderItemsQueue.push_back(id);
  }
  return kept;
}
