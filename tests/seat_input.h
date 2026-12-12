#pragma once

#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"

#include <cstdint>

namespace luciole::test {
  // A key press as the seat delivers it: the shared modality notes the key, then the focused area gets it.
  inline void pressKey(
      InputDispatcher& dispatcher, InputArea& area, std::uint32_t sym, std::uint32_t utf32 = 0,
      std::uint32_t modifiers = 0
  ) {
    dispatcher.setFocus(&area);
    InputDispatcher::noteKeyPress(sym);
    dispatcher.keyEvent(sym, utf32, modifiers, true);
    dispatcher.keyEvent(sym, utf32, modifiers, false);
  }

  // Focus that came from the keyboard, as after Tab, without a key reaching the view.
  inline void focusByKeyboard(InputDispatcher& dispatcher, InputArea& area) {
    dispatcher.setFocus(&area);
    InputDispatcher::noteKeyPress(0xff09);
  }

  // The modality is shared by every view in the process, and the pointer is its rest state: a rig declares this as its
  // first member, so it is destroyed after the views and the next test starts there.
  struct PointerLast {
    PointerLast() = default;
    PointerLast(const PointerLast&) = delete;
    PointerLast& operator=(const PointerLast&) = delete;
    ~PointerLast() { InputDispatcher::notePointerPress(); }
  };
} // namespace luciole::test
