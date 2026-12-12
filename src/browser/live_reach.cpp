#include "browser/live_reach.h"

#include "browser/workbench_model.h"
#include "fs/change_reach.h"

#include <algorithm>
#include <utility>

namespace {
  // What a notice means for `folder`: its direct children that hold a change below them, or the folder as a whole.
  luciole::LocationImpact impactOn(const luciole::Location& folder, std::span<const luciole::Location> changed) {
    auto reach = luciole::reachBelow(folder, changed);
    return {
        .affected = reach.whole || !reach.children.empty(),
        .fullRefresh = reach.whole,
        .directChildren = std::move(reach.children)
    };
  }
} // namespace

luciole::LiveReach::LiveReach(BrowserController& list, LiveReachOptions options) : m_list(list), m_options(options) {}

luciole::LiveReach::~LiveReach() {
  stopTimer();
  attach(nullptr, nullptr);
}

void luciole::LiveReach::attach(WorkbenchModel* model, MeasureCache* cache) {
  if (m_cache != nullptr) {
    m_cache->removeListener(m_listener);
  }
  m_model = model;
  m_cache = model != nullptr ? cache : nullptr;
  m_awaited.clear();
  if (m_cache != nullptr) {
    m_listener = m_cache->addListener([this] { walked(); });
  }
}

void luciole::LiveReach::setLive(bool active, bool deferred) {
  if (active == m_active && deferred == m_deferred) {
    return;
  }
  m_active = active;
  m_deferred = deferred;
  arm();
}

void luciole::LiveReach::mutated(std::span<const Location> changed) {
  for (const auto& location : changed) {
    add(location);
  }
  arm();
}

void luciole::LiveReach::mutated(const std::vector<TransferResult>& results) {
  // The roots of a transfer cover what was merged into them.
  for (const auto& result : results) {
    add(result.source);
    if (result.destination) {
      add(*result.destination);
    }
  }
  arm();
}

void luciole::LiveReach::refreshIfStale() { arm(); }

// Holds the location when it can change a row below the page's folder; more than the bound is kept as one mark.
void luciole::LiveReach::add(const Location& location) {
  if (m_overflow) {
    return;
  }
  const auto& folder = m_list.model().snapshot().location;
  if (!folder || !location.isInside(*folder) || location.parent() == folder) {
    return;
  }
  if (m_changed.size() >= Reach::kMaxLocations) {
    m_overflow = true;
    m_changed.clear();
    return;
  }
  m_changed.push_back(location);
}

// Starts the one timer when something is held and the page is live; nothing else keeps a timer.
void luciole::LiveReach::arm() {
  if (m_timer != nullptr || !m_active || m_deferred || (!m_overflow && m_changed.empty())) {
    return;
  }
  m_timer = g_timeout_source_new(static_cast<guint>(m_options.delay.count()));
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

void luciole::LiveReach::apply() {
  const auto changed = std::exchange(m_changed, {});
  const bool overflow = std::exchange(m_overflow, false);
  const auto impact = [&](const Location& folder, const DirectorySession&, bool) {
    return overflow ? LocationImpact{.affected = true, .fullRefresh = true, .directChildren = {}}
                    : impactOn(folder, changed);
  };
  m_list.notifyLocationsChanged(impact, true, true, true);
  measureAgain(changed);
}

// The model measures the folder the page lists; a child that holds a change is walked again on its own.
void luciole::LiveReach::measureAgain(std::span<const Location> changed) {
  const auto& folder = m_list.model().snapshot().location;
  const auto picture = m_model != nullptr ? m_model->snapshot() : nullptr;
  if (!folder || !picture || picture->location != *folder) {
    return;
  }
  const auto reach = reachBelow(*folder, changed);
  if (reach.whole) {
    m_model->reachFolder();
  }
  for (const auto& name : reach.children) {
    const auto child = folder->child(name);
    if (m_cache != nullptr
        && m_awaited.size() < Reach::kMaxChildren
        && !std::ranges::contains(m_awaited, child, &Awaited::folder)) {
      m_awaited.push_back({.folder = child, .measured = m_cache->own(child).measured});
    }
    m_model->reachChild(name);
  }
}

// The cache changed: the list's sizes are asked again once a child that was walked again has its new table. Whatever
// the model no longer waits for is not awaited any more.
void luciole::LiveReach::walked() {
  if (m_awaited.empty()) {
    return;
  }
  const bool measuring = m_model != nullptr && m_model->measuring();
  bool again = false;
  std::erase_if(m_awaited, [&](const Awaited& awaited) {
    const auto own = m_cache->own(awaited.folder);
    const bool done = !own.measuring && own.measured > awaited.measured;
    again = again || done;
    return done || !measuring;
  });
  if (again) {
    m_list.forgetFolderSizes();
  }
}

void luciole::LiveReach::stopTimer() {
  if (auto* source = std::exchange(m_timer, nullptr)) {
    g_source_destroy(source);
    g_source_unref(source);
  }
}
