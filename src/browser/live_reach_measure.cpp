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
  const auto& listed = folder();
  if (m_parts.model == nullptr) {
    requestListMeasure();
    return;
  }
  if (!listed) {
    return;
  }
  const auto picture = m_parts.model->snapshot();
  if (!picture || picture->location != *listed) {
    keepForModel(reach);
    return;
  }
  if (reach.whole) {
    m_parts.model->reachFolder();
  }
  for (const auto& name : reach.children) {
    const auto child = listed->child(name);
    if (m_parts.cache != nullptr
        && m_awaited.size() < Reach::kMaxChildren
        && !std::ranges::contains(m_awaited, child, &Awaited::folder)) {
      m_awaited.push_back({.folder = child, .measured = m_parts.cache->own(child).measured});
    }
    m_parts.model->reachChild(name);
  }
}

// Once per frame: what waited for the model's picture is handed over when it has one, and waits again when not.
void luciole::LiveReach::retryUnhanded() {
  if (!unhanded() || !live()) {
    return;
  }
  folder(); // another folder drops what waited
  const auto held = std::exchange(m_unhanded, {});
  measureAgain(held);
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

// Without a model: the page's walk of its folder, no sooner than its gap after the last walk of that folder, and not
// at all after one that took too long.
void luciole::LiveReach::requestListMeasure() {
  const auto earliest = m_listGap.earliest(m_options.listGap);
  if (!m_listMeasure || !earliest) {
    m_listDue.reset();
    return;
  }
  if (now() < *earliest) {
    m_listDue = *earliest;
    arm();
    return;
  }
  m_listDue.reset();
  m_listMeasure();
}

// A walk of `listed` ended, whoever asked for it. A walk of a folder the page no longer lists says nothing.
void luciole::LiveReach::listWalkEnded(const Location& listed, std::chrono::steady_clock::duration took, bool stale) {
  const auto& shown = folder();
  if (shown && *shown == listed) {
    m_listGap.ended(now(), took, stale);
  }
}
