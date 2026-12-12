#include "browser/live_reach.h"

#include "browser/lookahead_columns.h"
#include "browser/workbench_model.h"
#include "fs/location_within.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {
  constexpr std::size_t kMostInside = 8; // columns ahead shown at once are three; more is a bug, held as a whole
}

luciole::LiveReach::LiveReach(BrowserController& list, LiveReachOptions options) : m_list(list), m_options(options) {}

luciole::LiveReach::~LiveReach() {
  stopTimer();
  attach({});
}

void luciole::LiveReach::attach(LiveParts parts) {
  if (m_parts.cache != nullptr) {
    m_parts.cache->removeListener(m_listener);
  }
  if (m_parts.columns != nullptr) {
    m_parts.columns->setEntriesChangedCallback({});
  }
  m_parts = parts;
  m_awaited.clear();
  if (m_parts.cache != nullptr && m_parts.model != nullptr) {
    m_listener = m_parts.cache->addListener([this] { walked(); });
  }
  if (m_parts.columns != nullptr) {
    m_parts.columns->setLive(m_active, m_deferred);
    m_parts.columns->setEntriesChangedCallback([this](const Location& folder) { columnChanged(folder); });
  }
}

void luciole::LiveReach::setLive(bool active, bool deferred) {
  if (active == m_active && deferred == m_deferred) {
    return;
  }
  m_active = active;
  m_deferred = deferred;
  if (m_parts.columns != nullptr) {
    m_parts.columns->setLive(active, deferred);
  }
  if (live() && hasWork()) {
    schedule(Clock::now());
  }
}

void luciole::LiveReach::mutated(std::span<const Location> changed) {
  for (const auto& location : changed) {
    add(location);
  }
  scheduleHeld(m_options.delay);
}

void luciole::LiveReach::mutated(const std::vector<TransferResult>& results) {
  // The roots of a transfer cover what was merged into them.
  for (const auto& result : results) {
    add(result.source);
    if (result.destination) {
      add(*result.destination);
    }
  }
  scheduleHeld(m_options.delay);
}

void luciole::LiveReach::notifyLocationsChanged(
    const std::function<LocationImpact(const Location&, const DirectorySession&, bool recursive)>& impact, bool visible,
    bool metadataOnly, bool includeMonitored
) {
  if (m_parts.columns != nullptr) {
    m_parts.columns->notifyLocationsChanged(impact, visible, metadataOnly, includeMonitored);
  }
}

void luciole::LiveReach::refreshIfStale() {
  if (m_parts.columns != nullptr) {
    m_parts.columns->refreshIfStale();
  }
  scheduleHeld(std::chrono::milliseconds::zero());
}

void luciole::LiveReach::focusReturned() {
  const auto now = Clock::now();
  if (!live() || (m_sweptAt && now - *m_sweptAt < m_options.sweepEvery)) {
    return;
  }
  m_sweptAt = now;
  const auto names = sweptNames();
  const auto& folder = m_list.model().snapshot().location;
  const auto impact = [&](const Location& location, const DirectorySession&, bool) {
    const bool listed = location == folder && !names.empty();
    return LocationImpact{
        .affected = listed, .fullRefresh = false, .directChildren = listed ? names : std::vector<std::string>{}
    };
  };
  m_list.notifyLocationsChanged(impact, true, false, true);
}

// The folders among the first Reach::kMaxScanned rows of the list, in its order, at most Reach::kMaxSwept of them. Names
// and kinds come from the listing itself: reading a row's facts would ask for them.
std::vector<std::string> luciole::LiveReach::sweptNames() const {
  const auto& model = m_list.model();
  const auto& rows = model.rows();
  const auto scanned = std::min(rows.size(), Reach::kMaxScanned);
  const std::unordered_set<EntryId> wanted(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(scanned));
  std::unordered_map<EntryId, std::string> folders;
  const auto& entries = model.snapshot().entries;
  const auto count = entries.size();
  for (std::size_t i = 0; i < count; ++i) {
    const auto brief = entries.brief(i);
    if (brief.type == FileType::Directory && wanted.contains(brief.id)) {
      folders.emplace(brief.id, std::string(brief.name));
    }
  }
  std::vector<std::string> names;
  names.reserve(std::min(folders.size(), Reach::kMaxSwept));
  for (std::size_t i = 0; i < scanned && names.size() < Reach::kMaxSwept; ++i) {
    if (const auto found = folders.find(rows[i]); found != folders.end()) {
      names.push_back(found->second);
    }
  }
  return names;
}

// Holds the location when it can change a row below the page's folder, or a level above it; more than the bound is
// kept as one mark each.
void luciole::LiveReach::add(const Location& location) {
  const auto& folder = m_list.model().snapshot().location;
  if (!folder) {
    return;
  }
  if (!m_overflow && location.isInside(*folder) && location.parent() != folder) {
    if (m_changed.size() >= Reach::kMaxLocations) {
      m_overflow = true;
      m_changed.clear();
    } else {
      m_changed.push_back(location);
    }
  }
  const auto top = m_parts.model != nullptr ? m_parts.model->top() : std::nullopt;
  if (!m_farOverflow && top && locationWithin(location, *top)) {
    if (m_far.size() >= Reach::kMaxLocations) {
      m_farOverflow = true;
      m_far.clear();
    } else {
      m_far.push_back(location);
    }
  }
}

void luciole::LiveReach::columnChanged(const Location& folder) {
  if (m_inside.size() >= kMostInside) {
    m_overflow = true;
  } else if (!std::ranges::contains(m_inside, folder)) {
    m_inside.push_back(folder);
  }
  scheduleHeld(m_options.columnDelay);
}

// Holds the change for `delay`, but never longer than mostWait since the first one that is held.
void luciole::LiveReach::scheduleHeld(std::chrono::milliseconds delay) {
  if (!live() || !hasWork()) {
    return;
  }
  const auto now = Clock::now();
  m_heldSince = m_heldSince.value_or(now);
  schedule(std::min(now + delay, *m_heldSince + m_options.mostWait));
}

// Starts the one timer; a timer that fires sooner is kept.
void luciole::LiveReach::schedule(Clock::time_point at) {
  if (m_timer != nullptr && m_timerAt <= at) {
    return;
  }
  stopTimer();
  m_timerAt = at;
  const auto wait = std::max(Clock::duration::zero(), at - Clock::now());
  m_timer = g_timeout_source_new(static_cast<guint>(std::chrono::ceil<std::chrono::milliseconds>(wait).count()));
  g_source_set_callback(
      m_timer,
      [](gpointer data) -> gboolean {
        auto* self = static_cast<LiveReach*>(data);
        g_source_unref(std::exchange(self->m_timer, nullptr));
        self->apply();
        return G_SOURCE_REMOVE;
      },
      this, nullptr
  );
  g_source_attach(m_timer, g_main_context_default());
}

// What the held changes mean for `folder`: the direct children that hold a change below them, or the folder as a
// whole.
luciole::Reach luciole::LiveReach::reachOn(
    const Location& folder, std::span<const Location> changed, std::span<const Location> inside
) const {
  if (m_overflow) {
    return {.children = {}, .whole = true};
  }
  auto reach = reachBelow(folder, changed);
  for (const auto& column : inside) {
    const auto found = reachBelowFolder(folder, column);
    for (const auto& child : found.children) {
      if (!reach.whole && !std::ranges::contains(reach.children, child)) {
        reach.children.push_back(child);
        reach.whole = reach.children.size() > Reach::kMaxChildren;
      }
    }
  }
  if (reach.whole) {
    reach.children.clear();
  }
  return reach;
}

void luciole::LiveReach::apply() {
  if (!live()) {
    return;
  }
  m_heldSince.reset();
  const auto changed = std::exchange(m_changed, {});
  const auto inside = std::exchange(m_inside, {});
  const auto far = std::exchange(m_far, {});
  const bool farAll = std::exchange(m_farOverflow, false);
  if (m_parts.model != nullptr && (farAll || !far.empty())) {
    m_parts.model->reachElsewhere(far, farAll);
  }
  const bool named = m_overflow || !changed.empty() || !inside.empty();
  if (named) {
    const auto impact = [&](const Location& folder, const DirectorySession&, bool) {
      auto reach = reachOn(folder, changed, inside);
      return LocationImpact{
          .affected = reach.whole || !reach.children.empty(),
          .fullRefresh = reach.whole,
          .directChildren = std::move(reach.children)
      };
    };
    m_list.notifyLocationsChanged(impact, true, false, true);
    if (m_parts.columns != nullptr) {
      m_parts.columns->notifyLocationsChanged(impact, true, false, true);
    }
    if (const auto& folder = m_list.model().snapshot().location) {
      measureAgain(reachOn(*folder, changed, inside));
    }
    m_overflow = false;
  }
  if (m_listWaiting) {
    requestListMeasure();
  }
}

void luciole::LiveReach::stopTimer() {
  if (auto* source = std::exchange(m_timer, nullptr)) {
    g_source_destroy(source);
    g_source_unref(source);
  }
}
