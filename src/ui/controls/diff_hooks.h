#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>

// What an application takes part in of a view of changes, which knows nothing of the application itself. Every field
// may stay empty: the view then does what its comment says, and nothing is prepared for a hook nobody set. A hook is
// called on the main thread, and never while the view changes its own state, so it may use the view.
struct DiffHooks {
  // The view has something new to draw: update() wants a call before the next layout.
  std::function<void()> frameNeeded;
  // The keyboard modifiers held now (KeyMod bits), for the pointer; none when unset.
  std::function<std::uint32_t()> modifiers;
  // Escape with nothing selected. The key is left to the caller when unset.
  std::function<void()> escape;
  // A comparison was answered, so summary() is of the texts as they are now, or failure() has a reason.
  std::function<void()> compared;
  // Another change is the one in view: the one last gone to while a part of it shows, else the first that shows; none
  // when no change does.
  std::function<void(std::optional<std::size_t> change)> changeInView;
};
