#include "browser/live_reach.h"
#include "browser/lookahead_columns.h"

#include <algorithm>
#include <cstddef>
#include <unordered_map>
#include <unordered_set>
#include <utility>

// What the window getting its focus back reads again: the first folder rows of the list, and then the rows the listing
// published as changed, which are measured again. And what a column that was listed for the first time tells.

namespace {
  // What the listing knows of a row's modification: its entity tag and time. None while the row's facts are not loaded.
  std::optional<std::string> stampOf(const luciole::DirectoryEntry* known) {
    if (known == nullptr) {
      return std::nullopt;
    }
    return known->etag().value_or("") + "/" + std::to_string(known->modifiedSeconds.value_or(0));
  }
} // namespace

void luciole::LiveReach::focusChanged(bool entered) {
  if (!entered) {
    m_returnPending = false;
    return;
  }
  if (m_suspended) {
    return;
  }
  if (!live()) {
    m_returnPending = true;
    return;
  }
  sweep(false);
}

void luciole::LiveReach::sweep(bool force) {
  const auto at = now();
  if (m_sweptAt && at - *m_sweptAt < (force ? m_options.viewEvery : m_options.sweepEvery)) {
    return;
  }
  const auto& listed = folder();
  auto rows = sweptRows();
  if (rows.empty()) {
    return; // nothing was read: the gap is not used
  }
  m_sweptAt = at;
  std::vector<std::string> names;
  names.reserve(rows.size());
  for (const auto& row : rows) {
    names.push_back(row.name);
  }
  const auto impact = [&](const Location& location, const DirectorySession&, bool) {
    const bool affected = location == listed;
    return LocationImpact{
        .affected = affected, .fullRefresh = false, .directChildren = affected ? names : std::vector<std::string>{}
    };
  };
  m_swept = std::move(rows);
  m_sweptGeneration = m_list.model().snapshot().generation;
  m_list.notifyLocationsChanged(impact, true, false, true);
}

// A view that shows the rows of the folder is entered: the check of a window that got its focus back, now.
void luciole::LiveReach::viewShown() {
  if (m_suspended) {
    return;
  }
  if (!live()) {
    m_shownPending = true;
    return;
  }
  sweep(true);
}

// The folders among the first Reach::kMaxScanned rows of the list, in its order, at most Reach::kMaxSwept of them.
// Names and kinds come from the listing itself: reading a row's facts would ask for them.
std::vector<luciole::LiveReach::Swept> luciole::LiveReach::sweptRows() const {
  const auto& model = m_list.model();
  const auto& rows = model.rows();
  const auto scanned = std::min(rows.size(), Reach::kMaxScanned);
  const std::unordered_set<EntryId> wanted(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(scanned));
  std::unordered_map<EntryId, Swept> folders;
  const auto& entries = model.snapshot().entries;
  const auto count = entries.size();
  for (std::size_t i = 0; i < count; ++i) {
    const auto brief = entries.brief(i);
    if (brief.type == FileType::Directory && wanted.contains(brief.id)) {
      folders.emplace(
          brief.id, Swept{.id = brief.id, .name = std::string(brief.name), .stamp = stampOf(entries.known(i))}
      );
    }
  }
  std::vector<Swept> swept;
  swept.reserve(std::min(folders.size(), Reach::kMaxSwept));
  for (std::size_t i = 0; i < scanned && swept.size() < Reach::kMaxSwept; ++i) {
    if (const auto found = folders.find(rows[i]); found != folders.end()) {
      swept.push_back(found->second);
    }
  }
  return swept;
}

// The listing published after a sweep: a row whose facts differ from what they were is a changed child, like one a
// notice named. A row whose facts are the same stays followed until its stamp differs, the row is gone or the window
// of the check ends; a row with no facts before cannot be told.
void luciole::LiveReach::frame() {
  retryUnhanded();
  if (m_swept.empty()) {
    return;
  }
  folder(); // what a sweep read in another folder is dropped before anything is compared
  if (m_swept.empty()) {
    return;
  }
  if (!m_sweptAt || now() - *m_sweptAt > m_options.settleFor) {
    m_swept.clear();
    return;
  }
  const auto& model = m_list.model();
  const auto generation = model.snapshot().generation;
  if (generation == m_sweptGeneration || !live()) {
    return;
  }
  m_sweptGeneration = generation;
  Reach changed;
  changed.children.reserve(m_swept.size());
  std::erase_if(m_swept, [&](const Swept& row) {
    if (!model.rowOf(row.id)) {
      return true; // gone
    }
    const auto stamp = stampOf(model.knownEntry(row.id));
    if (!stamp) {
      return false; // its facts are not here yet
    }
    if (!row.stamp) {
      return true;
    }
    if (*row.stamp == *stamp) {
      return false;
    }
    changed.children.push_back(row.name);
    return true;
  });
  changed.whole = changed.children.size() > Reach::kMaxChildren;
  if (changed.whole) {
    changed.children.clear();
  }
  measureAgain(changed);
}

void luciole::LiveReach::columnListed(const Location& column, std::size_t rows) {
  const auto& listed = folder();
  const auto parent = column.parent();
  const auto name = column.basename();
  if (!listed || !parent || !name || m_suspended) {
    return;
  }
  const BrowserController* above =
      *parent == *listed ? &m_list : (m_parts.columns != nullptr ? m_parts.columns->listing(*parent) : nullptr);
  if (above == nullptr) {
    return;
  }
  const auto& entries = above->model().snapshot().entries;
  const auto count = entries.size();
  for (std::size_t i = 0; i < count; ++i) {
    const auto brief = entries.brief(i);
    if (brief.name != *name) {
      continue;
    }
    if (const auto* known = above->folderItems(brief.id); known != nullptr && known->items != rows) {
      columnChanged(column);
    }
    return;
  }
}
