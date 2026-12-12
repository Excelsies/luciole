#include "app/page/listed_folder_sizes.h"

#include "browser/workbench_model.h"

#include <utility>

luciole::ListedFolderSizes::ListedFolderSizes(
    MeasureCache& cache, std::function<void()> changed,
    std::function<void(const Location&, std::chrono::steady_clock::duration, bool)> walked
)
    : m_cache(cache), m_changed(std::move(changed)), m_walked(std::move(walked)),
      m_listener(cache.addListener([this] { check(); })) {}

luciole::ListedFolderSizes::~ListedFolderSizes() { m_cache.removeListener(m_listener); }

void luciole::ListedFolderSizes::sync(const Location* folder, bool wanted) {
  if (wanted == m_wanted && (folder != nullptr ? m_shown == *folder : !m_shown)) {
    return;
  }
  m_wanted = wanted;
  m_shown = folder != nullptr ? std::optional(*folder) : std::nullopt;
  const bool measurable = folder != nullptr && folder->isNative() && !folder->isTrash();
  hold(wanted && measurable ? m_shown : std::nullopt);
}

void luciole::ListedFolderSizes::hold(const std::optional<Location>& folder) {
  if (folder == m_folder) {
    return;
  }
  auto lease = folder ? m_cache.lease(*folder) : MeasureCache::Lease{};
  if (folder) {
    const auto found = m_cache.measure(*folder, MeasurePriority::Current);
    m_measured = found.measured;
    if (m_walked && found.table != nullptr && !found.measuring) {
      m_walked(*folder, found.table->took, false); // a table cached already tells how long its walk took
    }
  } else {
    m_measured = {};
  }
  m_folder = folder;
  m_drops = m_cache.drops();
  m_again = false;
  m_lease = std::move(lease); // the old folder is let go once the new one is held
}

void luciole::ListedFolderSizes::remeasure(WorkbenchModel* model) {
  if (!m_folder || (model != nullptr && model->remeasure())) {
    return;
  }
  if (m_cache.own(*m_folder).measuring) {
    m_again = true;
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
    // Dropped with the cache: wanted again before the rows ask, so they wait for it. A table that is missing for any
    // other reason (evicted for room, or none because the walker refuses the folder) is left alone: measuring it
    // again would only evict another page's table or ask the same refusal, and the rows take walks of their own.
    if (m_drops == m_cache.drops()) {
      if (!found.measuring) {
        m_again = false; // the walk the request waited for is gone: a walk that has published no table is still it
      }
      return;
    }
    m_drops = m_cache.drops();
    m_again = false;
    found = m_cache.measure(*m_folder, MeasurePriority::Current);
  }
  if (found.ancestorBudget && found.table->truncated && !found.measuring) {
    // Another page's walk under the ancestor budget replaced the table: the rows need the one without that budget.
    found = m_cache.measure(*m_folder, MeasurePriority::Current);
  }
  if (m_again && !found.measuring) {
    m_again = false;
    m_cache.refresh(*m_folder);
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
  if (m_walked && found.table != nullptr) {
    m_walked(*m_folder, found.table->took, found.stale); // the first walk too: the gap of a reach counts it
  }
}
