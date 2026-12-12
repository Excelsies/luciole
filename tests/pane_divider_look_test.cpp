#include "metrics_renderer.h"
#include "render/scene/input_dispatcher.h"
#include "state_palette.h"
#include "test_check.h"
#include "ui/controls/box.h"
#include "ui/controls/pane_divider.h"

#include <cstdint>
#include <memory>
#include <print>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {
  using luciole::test::StatePalette;

  // Ends with the pointer as the last input, where every other test expects the modality to be.
  struct PointerAfter {
    ~PointerAfter() { InputDispatcher::notePointerPress(); }
  };

  struct Rig {
    test::MetricsRenderer renderer;
    Node root;
    PaneDivider* divider = nullptr;
    InputDispatcher dispatcher;
    std::uint32_t serial = 0;

    Rig() {
      root.setSize(400, 300);
      divider = static_cast<PaneDivider*>(root.addChild(std::make_unique<PaneDivider>(PaneDividerAxis::Column)));
      divider->setCallbacks({.preview = [](float) {}, .commit = [](float) {}, .cancel = [](float) {}, .reset = [] {}});
      divider->setValue(200);
      divider->arrange(renderer, {197, 0, 6, 300});
      dispatcher.setSceneRoot(&root);
    }
    Color line() const {
      const Box* found = nullptr;
      for (const auto& child : divider->children()) {
        if (const auto* box = dynamic_cast<const Box*>(child.get())) {
          found = box;
        }
      }
      TEST_CHECK(found != nullptr);
      return found->style().fill;
    }
  };

  // Primary while dragging, Secondary for keyboard focus, Hover under the pointer, as upstream's dividers.
  void linesFollowTheStateColors() {
    const StatePalette colors;
    const PointerAfter pointerLast;
    Rig rig;
    TEST_CHECK(rig.line() == palette.outlineVariant);
    rig.dispatcher.pointerEnter(200, 50, ++rig.serial);
    TEST_CHECK(rig.line() == palette.hover);
    rig.dispatcher.pointerButton(200, 50, BTN_LEFT, true, ++rig.serial, 1000, false);
    rig.dispatcher.pointerMotion(230, 50, ++rig.serial);
    TEST_CHECK(rig.divider->dragging());
    TEST_CHECK(rig.line() == palette.primary);
    rig.dispatcher.pointerButton(230, 50, BTN_LEFT, false, ++rig.serial, 1100, false);
    rig.dispatcher.pointerMotion(390, 50, ++rig.serial);
    TEST_CHECK(rig.line() == palette.outlineVariant);
  }

  // Focus alone marks the line only after keyboard input; the line turns with the modality, with no new focus.
  void keyboardFocusShowsTheFocusRingColor() {
    const StatePalette colors;
    const PointerAfter pointerLast;
    Rig rig;
    InputDispatcher::notePointerPress();
    rig.dispatcher.setFocus(rig.divider);
    TEST_CHECK(rig.line() == palette.outlineVariant && rig.divider->width() == 6);
    InputDispatcher::noteKeyPress(XKB_KEY_Tab);
    TEST_CHECK(rig.line() == palette.secondary);
    InputDispatcher::notePointerPress();
    TEST_CHECK(rig.line() == palette.outlineVariant);
  }
} // namespace

int main() {
  linesFollowTheStateColors();
  keyboardFocusShowsTheFocusRingColor();
  std::println("pane divider look checks passed");
}
