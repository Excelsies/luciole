// Fork: the folder item counts and folder totals a row keeps on screen while they are measured again.
#include "browser/browser_controller.h"

#include <algorithm>
#include <chrono>
#include <unordered_set>

namespace {
  constexpr std::size_t kKeptRecounts = 32; // changed Items counts a publish keeps on screen while they recount
  constexpr auto kMinCutWait = std::chrono::seconds(2);
  constexpr auto kMaxCutWait = std::chrono::seconds(60);
} // namespace

// A total kept for a folder that changed, or was forgotten, is shown but not current: the row asks again. A total
// cut short by a change is current only for a wait that grows with every cut in a row; the check is the next ask.
bool luciole::BrowserController::folderSizeCurrent(EntryId id) const {
  const auto found = m_folderSizeCache.find(id);
  if (found == m_folderSizeCache.end() || found->second.stale) {
    return false;
  }
  const auto& cached = found->second;
  if (cached.cuts > 0 && std::chrono::steady_clock::now() >= cached.until) {
    return false;
  }
  const auto* entry = m_model.entry(id);
  return !cached.etag || (entry != nullptr && entry->etag() == cached.etag);
}

// A walk that found the folder changing under it counted part of it. Where a total is kept, that total stays on the
// cell and the row asks again once. When the walk under the same listing is cut again (a change deep below, which
// never moves the listing), the folder counts as measured for a wait that doubles with every cut, so a folder that
// keeps changing is never walked back to back. The wait starts at 8 times the walk, kept within 2 s to 60 s. A first
// cut with no total stores the snapshot, which the cell and the sort read as no number yet.
void luciole::BrowserController::storeFolderSize(
    EntryId id, const FolderTotalsSnapshot& totals, const std::optional<std::string>& etag,
    std::chrono::steady_clock::duration walk
) {
  const auto kept = m_folderSizeCache.find(id);
  if (totals.phase != FolderTotalsPhase::Complete || totals.changed == 0) {
    m_folderSizeCache.insert_or_assign(id, FolderSizeCache{totals, etag});
    return;
  }
  const bool number = kept != m_folderSizeCache.end()
      && kept->second.totals.changed == 0
      && kept->second.totals.phase == FolderTotalsPhase::Complete;
  FolderSizeCache next = number ? kept->second : FolderSizeCache{totals, etag};
  const bool sameListing = kept != m_folderSizeCache.end() && kept->second.etag == etag;
  next.cuts = static_cast<std::uint8_t>(std::min(sameListing ? kept->second.cuts + 1 : 1, 7));
  next.etag = etag;
  next.stale = number && next.cuts == 1;
  const auto gap = std::clamp<std::chrono::steady_clock::duration>(8 * walk, kMinCutWait, kMaxCutWait);
  const auto steps = std::max(next.cuts, std::uint8_t{2}) - 2;
  next.until =
      std::chrono::steady_clock::now() + std::min<std::chrono::steady_clock::duration>(gap * (1 << steps), kMaxCutWait);
  m_folderSizeCache.insert_or_assign(id, next);
}

// A count that failed leaves the old number on the cell, under the old listing so the row asks again, but not before
// a wait that doubles with every failure in a row, from 2 s to 60 s, so a count that keeps failing is not repeated
// back to back.
void luciole::BrowserController::storeFolderItems(
    EntryId id, std::optional<FolderItemCount> count, const std::optional<std::string>& etag
) {
  const auto kept = m_folderItemsCache.find(id);
  if (!count && kept != m_folderItemsCache.end() && kept->second.count) {
    auto next = kept->second;
    next.failures = static_cast<std::uint8_t>(std::min(next.failures + 1, 6));
    next.until = std::chrono::steady_clock::now()
        + std::min<std::chrono::steady_clock::duration>(kMinCutWait * (1 << (next.failures - 1)), kMaxCutWait);
    m_folderItemsCache.insert_or_assign(id, next);
    return;
  }
  m_folderItemsCache.insert_or_assign(id, FolderItemsCache{count, etag});
}

// Every kept total stays on the cell, stale, until its new total lands.
void luciole::BrowserController::markFolderSizesStale() {
  for (auto& [id, cached] : m_folderSizeCache) {
    cached.stale = true;
    cached.cuts = 0;
  }
}

// A kept count whose recount failed is not asked again until its wait is over.
bool luciole::BrowserController::folderItemsWaiting(EntryId id) const {
  const auto counted = m_folderItemsCache.find(id);
  return counted != m_folderItemsCache.end()
      && counted->second.failures > 0
      && std::chrono::steady_clock::now() < counted->second.until;
}

// A count kept for a folder that changed since is not current: the row asks for the recount again.
bool luciole::BrowserController::folderItemsCurrent(EntryId id) const {
  const auto counted = m_folderItemsCache.find(id);
  const auto* entry = m_model.entry(id);
  if (folderItemsWaiting(id)) {
    return true;
  }
  return counted != m_folderItemsCache.end()
      && (!counted->second.etag || (entry != nullptr && entry->etag() == counted->second.etag));
}

// A changed count stays, with its old etag, until its recount lands: on-screen rows first, up to kKeptRecounts. The
// queue runs newest first, so the kept rows off screen go in first, then the rows on screen that were queued earlier,
// then the kept rows on screen. A count whose recount failed stays but is queued only after its wait.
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
  std::erase_if(offScreen, [&](EntryId id) { return folderItemsWaiting(id); });
  std::erase_if(onScreen, [&](EntryId id) { return folderItemsWaiting(id); });
  m_folderItemsQueue.reserve(m_folderItemsQueue.size() + kept.size());
  m_folderItemsQueue.insert(m_folderItemsQueue.end(), offScreen.begin(), offScreen.end());
  (void)std::ranges::stable_partition(m_folderItemsQueue, [&](EntryId id) {
    return !shown.contains(id) || kept.contains(id);
  });
  m_folderItemsQueue.insert(m_folderItemsQueue.end(), onScreen.begin(), onScreen.end());
  return kept;
}
