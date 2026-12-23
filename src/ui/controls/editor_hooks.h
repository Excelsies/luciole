#pragma once

#include <cstdint>
#include <functional>

// What an application takes part in of an editor view, which knows nothing of the application itself. Every field may
// stay empty: the view then does what its comment says, and nothing is prepared for a hook nobody set. A hook is
// called on the main thread, and never while the view changes its own state, so it may use the view.
struct EditorHooks {
  // Ctrl+S. Nothing happens when unset.
  std::function<void()> saveRequested;
  // Escape with a single caret. Nothing happens when unset.
  std::function<void()> escape;
  // The view has something new to draw: update() wants a call before the next layout.
  std::function<void()> frameNeeded;
  // The keyboard modifiers held now (KeyMod bits), for the pointer; none when unset.
  std::function<std::uint32_t()> modifiers;
};
