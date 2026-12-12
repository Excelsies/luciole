#include "browser/unreached_pass.h"

#include <algorithm>
#include <utility>

luciole::UnreachedPass::UnreachedPass(MeasureCache& cache, UnreachedLimits limits) : m_cache(cache), m_limits(limits) {}

luciole::UnreachedPass::~UnreachedPass() { reset(); }

void luciole::UnreachedPass::reset() {
  m_table.reset();
  m_queue.clear();
  m_running.clear(); // the leases go: a walk nobody else holds is cancelled
  m_batch.clear();
}

// One round: the first `children` by name of the never-entered folders of the root, kept and folded alike. The names
// come from the table's records and its folded list, which the walk caps; bounded by that cap.
void luciole::UnreachedPass::plan(std::shared_ptr<const MeasureTable> table) {
  reset();
  m_table = std::move(table);
  m_next = std::chrono::steady_clock::now() + m_limits.applyEvery;
  if (m_table->records.empty()) {
    return;
  }
  const auto& root = m_table->records[0];
  std::vector<std::string> names;
  for (auto c = root.firstChild; c < root.firstChild + root.childCount && c < m_table->records.size(); ++c) {
    if (m_table->records[c].flags.notEntered) {
      names.push_back(m_table->records[c].name);
    }
  }
  if (root.folded) {
    for (std::size_t i = 0; i < root.folded->entries.size(); ++i) {
      if ((root.folded->entries[i].flags & FoldedChildren::kNotEntered) != 0) {
        names.emplace_back(root.folded->nameOf(i));
      }
    }
  }
  const auto round = std::min(names.size(), m_limits.children);
  std::partial_sort(names.begin(), names.begin() + static_cast<std::ptrdiff_t>(round), names.end());
  names.resize(round);
  m_queue.assign(names.begin(), names.end());
}

// A walk ends when its folder is no longer measuring; the table it made, or its error, gives the size. Bounded by the
// walks running.
void luciole::UnreachedPass::harvest() {
  for (auto child = m_running.begin(); child != m_running.end();) {
    auto found = m_cache.find(child->location);
    if (found.record != 0) {
      found = m_cache.measure(child->location, MeasurePriority::Held);
    }
    child->found = std::move(found);
    if (child->found.measuring) {
      ++child;
      continue;
    }
    const auto& table = child->found.table; // null when the folder could not be measured
    m_batch.push_back({.name = child->name, .table = table});
    child = m_running.erase(child);
  }
}

bool luciole::UnreachedPass::apply(const Location& folder, bool last) {
  const auto now = std::chrono::steady_clock::now();
  if (m_batch.empty() || (!last && now < m_next)) {
    return false;
  }
  const auto amended = m_cache.amend(folder, m_table, m_batch);
  m_batch.clear();
  const auto ended = std::chrono::steady_clock::now();
  m_next = std::max(now + m_limits.applyEvery, ended + ((ended - now) * m_limits.pace));
  if (amended) {
    m_table = amended;
  } else {
    m_old = m_table;
    reset(); // the cache serves another table: the plan is over, and so is any plan for this one
  }
  return amended != nullptr;
}

void luciole::UnreachedPass::start(const Location& folder, std::size_t slots) {
  const auto room = slots == 0 ? 0 : slots + m_limits.ahead;
  while (m_running.size() < room && !m_queue.empty()) {
    auto name = std::move(m_queue.front());
    m_queue.pop_front();
    auto location = folder.child(name);
    m_cache.discardBefore(location, folder); // a table older than the folder's own may be old
    auto lease = m_cache.lease(location);
    auto found = m_cache.measure(location, MeasurePriority::Held);
    m_running.push_back(
        {.name = std::move(name), .location = std::move(location), .found = std::move(found), .lease = std::move(lease)}
    );
  }
}

void luciole::UnreachedPass::update(
    const Location& folder, const std::shared_ptr<const MeasureTable>& table, std::size_t slots
) {
  if (!table) {
    reset();
    return;
  }
  if (!m_old.owner_before(table) && !table.owner_before(m_old)) { // a table the cache gave up serving
    reset();
    return;
  }
  if (table != m_table) {
    plan(table);
  }
  harvest();
  const bool applied = apply(folder, m_queue.empty() && m_running.empty());
  if (!m_table) { // applying found the table replaced
    return;
  }
  // The round is done: the next one takes the folders the amended table still holds never entered. Every round plans
  // folders that are never entered and each amendment applied makes its folder entered, whether it ended exact or a
  // lower bound, so the never-entered folders shrink by at least one a round; a round that plans none ends the pass.
  // Amendments that do not apply mean the cache serves another table: the plan is dropped (in apply), the table is
  // remembered as given up, and the next update plans from the table the cache serves.
  if (applied && m_queue.empty() && m_running.empty()) {
    plan(m_table);
  }
  start(folder, slots);
}
