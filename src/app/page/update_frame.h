#pragma once

#include "render/scene/node.h"

#include <functional>
#include <utility>

// A request for a frame that asks for no layout, and the pass that answers it. The pass runs ahead of the frame and
// the frame lays out only when the pass left a layout dirty.
class UpdateFrame {
public:
  // `ask` asks the window for an update-only frame.
  explicit UpdateFrame(std::function<void()> ask) : m_ask(std::move(ask)) {}

  void request() {
    m_pending = true;
    m_ask();
  }
  bool pending() const { return m_pending; }
  // A frame that updates the whole page already did the work.
  void clear() { m_pending = false; }

  // When a frame was asked for: clears the request, runs `update`, then `settled` if `root` is still laid out.
  void run(const Node& root, const std::function<void()>& update, const std::function<void()>& settled) {
    if (!m_pending) {
      return;
    }
    m_pending = false;
    update();
    if (!root.layoutDirty()) {
      settled();
    }
  }

private:
  std::function<void()> m_ask;
  bool m_pending = false;
};

// Runs the pass of each frame in `passes` (callables with no arguments); true when `root` needs a layout after.
template <typename Passes> bool runUpdatePasses(const Node& root, Passes&& passes) {
  for (auto&& pass : passes) {
    pass();
  }
  return root.layoutDirty();
}
