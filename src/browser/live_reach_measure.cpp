#include "browser/live_reach.h"
#include "browser/workbench_model.h"

#include <algorithm>
#include <utility>

// The measuring side of a reach: the model walks the children that hold a change, and without a model the page's
// own walk of its folder is asked for.

// The model measures the folder the page lists; a child that holds a change is walked again on its own.
void luciole::LiveReach::measureAgain(const Reach& reach) {
  if (!reach.whole && reach.children.empty()) {
    return;
  }
  const auto& folder = m_list.model().snapshot().location;
  if (m_parts.model == nullptr) {
    requestListMeasure();
    return;
  }
  const auto picture = m_parts.model->snapshot();
  if (!folder || !picture || picture->location != *folder) {
    return;
  }
  if (reach.whole) {
    m_parts.model->reachFolder();
  }
  for (const auto& name : reach.children) {
    const auto child = folder->child(name);
    if (m_parts.cache != nullptr
        && m_awaited.size() < Reach::kMaxChildren
        && !std::ranges::contains(m_awaited, child, &Awaited::folder)) {
      m_awaited.push_back({.folder = child, .measured = m_parts.cache->own(child).measured});
    }
    m_parts.model->reachChild(name);
  }
}

// The cache changed: the list's sizes are asked again once a child that was walked again has its new table. Whatever
// the model no longer waits for is not awaited any more.
void luciole::LiveReach::walked() {
  if (m_awaited.empty()) {
    return;
  }
  const bool measuring = m_parts.model != nullptr && m_parts.model->measuring();
  bool again = false;
  std::erase_if(m_awaited, [&](const Awaited& awaited) {
    const auto own = m_parts.cache->own(awaited.folder);
    const bool done = !own.measuring && own.measured > awaited.measured;
    again = again || done;
    return done || !measuring;
  });
  if (again) {
    m_list.forgetFolderSizes();
  }
}

// Without a model: the page's walk of its folder, no sooner than its gap after the last, and not at all after one
// that took too long.
void luciole::LiveReach::requestListMeasure() {
  const auto earliest = m_listGap.earliest(m_options.listGap);
  if (!m_listMeasure || !earliest) {
    m_listWaiting = false;
    return;
  }
  const auto now = Clock::now();
  if (now < *earliest) {
    m_listWaiting = true;
    schedule(*earliest);
    return;
  }
  m_listWaiting = false;
  m_listStarted = now;
  m_listMeasure();
}

void luciole::LiveReach::listWalkEnded() {
  if (const auto started = std::exchange(m_listStarted, std::nullopt)) {
    const auto now = Clock::now();
    m_listGap.ended(now, now - *started, false, m_options.listGap);
  }
}
