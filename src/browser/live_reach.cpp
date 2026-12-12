#include "browser/live_reach.h"

#include "browser/lookahead_columns.h"
#include "browser/workbench_model.h"
#include "fs/location_within.h"

#include <algorithm>
#include <utility>

namespace {
  constexpr std::size_t kMostInside = 8;  // columns ahead shown at once are three; more is a bug, held as a whole
  constexpr std::size_t kMostDepth = 256; // parents followed from a location to a common folder

  // The deepest folder that holds both locations, or none when they share no folder.
  std::optional<luciole::Location> commonFolder(const luciole::Location& first, const luciole::Location& second) {
    auto candidate = second;
    for (std::size_t depth = 0; depth < kMostDepth; ++depth) {
      if (luciole::locationWithin(first, candidate)) {
        return candidate;
      }
      const auto parent = candidate.parent();
      if (!parent) {
        return std::nullopt;
      }
      candidate = *parent;
    }
    return std::nullopt;
  }

  void addChildren(luciole::Reach& reach, const luciole::Reach& found) {
    reach.children.reserve(reach.children.size() + found.children.size());
    for (const auto& child : found.children) {
      if (!reach.whole && !std::ranges::contains(reach.children, child)) {
        reach.children.push_back(child);
        reach.whole = reach.children.size() > luciole::Reach::kMaxChildren;
      }
    }
    if (reach.whole) {
      reach.children.clear();
    }
  }
} // namespace

luciole::LiveReach::LiveReach(BrowserController& list, LiveReachOptions options)
    : m_list(list), m_options(std::move(options)) {}

luciole::LiveReach::~LiveReach() {
  stopTimer();
  attach({});
}

luciole::LiveReach::Clock::time_point luciole::LiveReach::now() const {
  return m_options.now ? m_options.now() : Clock::now();
}

void luciole::LiveReach::attach(LiveParts parts) {
  if (m_parts.cache != nullptr && m_listener != 0) {
    m_parts.cache->removeListener(m_listener);
  }
  m_listener = 0;
  if (m_parts.columns != nullptr) {
    m_parts.columns->setEntriesChangedCallback({});
    m_parts.columns->setListedCallback({});
  }
  m_parts = parts;
  m_awaited.clear();
  m_unhanded = {};
  if (m_parts.cache != nullptr && m_parts.model != nullptr) {
    m_listener = m_parts.cache->addListener([this] { walked(); });
  }
  if (m_parts.columns != nullptr) {
    m_parts.columns->setLive(m_active, m_deferred);
    m_parts.columns->setEntriesChangedCallback([this](const Location& column) { columnChanged(column); });
    m_parts.columns->setListedCallback([this](const Location& column, std::size_t rows) {
      columnListed(column, rows);
    });
  }
}

const std::optional<luciole::Location>& luciole::LiveReach::folder() {
  const auto& listed = m_list.model().snapshot().location;
  if (listed && listed != m_folder) {
    m_folder = listed;
    forgetHeld();
    m_listGap = {};
  }
  return listed;
}

// The model has no picture of the folder yet: what a reach found waits for it, at most Reach::kMaxChildren names.
void luciole::LiveReach::keepForModel(const Reach& reach) {
  addChildren(m_unhanded, reach);
  m_unhanded.whole = m_unhanded.whole || reach.whole;
  if (m_unhanded.whole) {
    m_unhanded.children.clear();
  }
}

// Everything held was for another folder.
void luciole::LiveReach::forgetHeld() {
  m_changed.clear();
  m_overflow = {};
  m_far.clear();
  m_farOverflow = false;
  m_inside.clear();
  m_heldSince.reset();
  m_holdDue.reset();
  m_listDue.reset();
  m_awaited.clear();
  m_unhanded = {};
  m_swept.clear();
  arm();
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
  if (!live()) {
    arm();
    return;
  }
  const bool shown = std::exchange(m_shownPending, false);
  if (std::exchange(m_returnPending, false) || shown) {
    sweep(shown);
  }
  if (heldWork()) {
    m_holdDue = now();
  }
  arm();
}

void luciole::LiveReach::setSuspended(bool suspended) {
  if (suspended == m_suspended) {
    return;
  }
  m_suspended = suspended;
  if (suspended) {
    m_returnPending = false;
    m_shownPending = false;
    forgetHeld();
  } else if (live() && heldWork()) {
    m_holdDue = now();
    arm();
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

// Holds the location when it can change a row below the page's folder, or a level above it; more than the bound is
// kept as the folder that holds all of the rest.
void luciole::LiveReach::add(const Location& location) {
  const auto& listed = folder();
  if (!listed || m_suspended) {
    return;
  }
  if (location.isInside(*listed) && location.parent() != listed) {
    if (m_changed.size() < Reach::kMaxLocations) {
      m_changed.push_back(location);
    } else if (!m_overflow.all) {
      const auto root = m_overflow.root ? commonFolder(location, *m_overflow.root) : std::optional(location);
      m_overflow.all = !root;
      m_overflow.root = root;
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

void luciole::LiveReach::columnChanged(const Location& column) {
  if (!folder() || m_suspended) {
    return;
  }
  if (m_inside.size() >= kMostInside) {
    m_overflow.all = true;
  } else if (!std::ranges::contains(m_inside, column)) {
    m_inside.push_back(column);
  }
  scheduleHeld(m_options.columnDelay);
}

// Holds the change until `delay` has passed with no other change after it, but never longer than mostWait since the
// first one that is held.
void luciole::LiveReach::scheduleHeld(std::chrono::milliseconds delay) {
  if (!live() || !heldWork()) {
    return;
  }
  const auto at = now();
  m_heldSince = m_heldSince.value_or(at);
  m_holdDue = std::min(at + delay, *m_heldSince + m_options.mostWait);
  arm();
}

// Runs the one timer at the earliest time something is due; none when nothing is, or the page is not live.
void luciole::LiveReach::arm() {
  std::optional<Clock::time_point> at;
  if (live()) {
    if (heldWork() && m_holdDue) {
      at = *m_holdDue;
    }
    if (m_listDue && (!at || *m_listDue < *at)) {
      at = *m_listDue;
    }
  }
  if (!at) {
    stopTimer();
    return;
  }
  if (m_timer != nullptr && m_timerAt == *at) {
    return;
  }
  stopTimer();
  m_timerAt = *at;
  const auto wait = std::max(Clock::duration::zero(), *at - now());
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
    const Location& folder, const Overflow& overflow, std::span<const Location> changed,
    std::span<const Location> inside
) const {
  if (overflow.all) {
    return {.children = {}, .whole = true};
  }
  auto reach = reachBelow(folder, changed);
  if (overflow.root) {
    // What was not kept lies below `root`: a folder inside it may hold any of it, a folder above it holds it below one
    // child, and any other folder none.
    if (locationWithin(folder, *overflow.root)) {
      return {.children = {}, .whole = true};
    }
    addChildren(reach, reachBelowFolder(folder, *overflow.root));
  }
  for (const auto& column : inside) {
    addChildren(reach, reachBelowFolder(folder, column));
  }
  return reach;
}

void luciole::LiveReach::apply() {
  if (!live()) {
    return;
  }
  folder();
  const auto at = now();
  if (m_holdDue && *m_holdDue <= at) {
    m_holdDue.reset();
    applyHeld();
  }
  if (m_listDue && *m_listDue <= at) {
    requestListMeasure();
  }
  arm();
}

void luciole::LiveReach::applyHeld() {
  m_heldSince.reset();
  const auto changed = std::exchange(m_changed, {});
  const auto inside = std::exchange(m_inside, {});
  const auto far = std::exchange(m_far, {});
  const bool farAll = std::exchange(m_farOverflow, false);
  const auto overflow = std::exchange(m_overflow, {});
  if (m_parts.model != nullptr && (farAll || !far.empty())) {
    m_parts.model->reachElsewhere(far, farAll);
  }
  if (!overflow.all && !overflow.root && changed.empty() && inside.empty()) {
    return;
  }
  const auto impact = [&](const Location& listed, const DirectorySession&, bool) {
    auto reach = reachOn(listed, overflow, changed, inside);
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
  if (const auto& listed = folder()) {
    measureAgain(reachOn(*listed, overflow, changed, inside));
  }
}

void luciole::LiveReach::stopTimer() {
  if (auto* source = std::exchange(m_timer, nullptr)) {
    g_source_destroy(source);
    g_source_unref(source);
  }
}
