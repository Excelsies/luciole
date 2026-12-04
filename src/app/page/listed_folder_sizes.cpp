#include "app/page/listed_folder_sizes.h"

#include <utility>

luciole::ListedFolderSizes::ListedFolderSizes(MeasureCache& cache, std::function<void()> changed)
    : m_cache(cache), m_changed(std::move(changed)), m_listener(cache.addListener([this] { check(); })) {}

luciole::ListedFolderSizes::~ListedFolderSizes() { m_cache.removeListener(m_listener); }

void luciole::ListedFolderSizes::sync(const std::optional<Location>& folder) {
  if (folder == m_folder) {
    return;
  }
  auto lease = folder ? m_cache.lease(*folder) : MeasureCache::Lease{};
  if (folder) {
    m_measured = m_cache.measure(*folder, MeasurePriority::Current).measured;
  } else {
    m_measured = {};
  }
  m_folder = folder;
  m_lease = std::move(lease); // the old folder is let go once the new one is held
}

void luciole::ListedFolderSizes::remeasure() {
  if (!m_folder) {
    return;
  }
  m_cache.refresh(*m_folder);
  (void)m_cache.measure(*m_folder, MeasurePriority::Current);
}

// A notification of the cache: the table the rows were answered from may have been replaced or forgotten.
void luciole::ListedFolderSizes::check() {
  if (!m_folder) {
    return;
  }
  auto found = m_cache.own(*m_folder);
  if (found.table == nullptr) {
    // Dropped with the cache or evicted: wanted again before the rows ask, so they wait for it.
    found = m_cache.measure(*m_folder, MeasurePriority::Current);
  }
  if (found.measured == m_measured) {
    return;
  }
  const bool replaced = m_measured != std::chrono::steady_clock::time_point{};
  m_measured = found.measured;
  if (replaced) {
    m_changed();
  }
}
