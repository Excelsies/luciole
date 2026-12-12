#include "workbench_view_rig.h"

#include <print>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

// The list's cursor mirrors in the instrument and the ribbon as a ring in the focus color: it shows in keyboard
// modality while the list, or the part itself, has the focus, and goes with the next pointer press. A part needs no
// focus of its own to mirror the list; the list holds it in every case here. The Ladder draws no cursor.
namespace {
  using namespace luciole;
  using namespace luciole::test::view;
  namespace wb = luciole::workbench;

  // Ends with the pointer as the last input, where every other test expects the modality to be.
  struct PointerAfter {
    ~PointerAfter() { InputDispatcher::notePointerPress(); }
  };

  std::vector<wb::Shape> shapesOf(const PartView& part, wb::NodeId node) {
    std::vector<wb::Shape> found;
    for (const auto& shape : part.shapeView().shapes()) {
      if (shape.id.node == node) {
        found.push_back(shape);
      }
    }
    return found;
  }

  void ringFollowsTheListCursor(WorkbenchInstrument instrument, WorkbenchRibbon ribbon, bool inRibbon) {
    const PointerAfter pointerLast;
    InputDispatcher::notePointerPress();
    Rig rig;
    auto choices = rig.view->choices();
    choices.instrument = instrument;
    choices.ribbon = ribbon;
    rig.view->setChoices(choices);
    rig.settle();
    const auto& part = inRibbon ? static_cast<const PartView&>(rig.view->ribbon())
                                : static_cast<const PartView&>(rig.view->instrument());
    const auto node = rig.node("big");
    rig.view->setCursor(WorkbenchEntry{.location = rig.fixture.at("big"), .folder = true});
    rig.frame();
    rig.settle();
    const auto plain = shapesOf(part, node);
    TEST_CHECK(!plain.empty());
    TEST_CHECK(!part.shapeView().marks().focusVisible);
    rig.dispatcher.setFocus(rig.list);
    TEST_CHECK(rig.dispatcher.focusedArea() == rig.list);
    TEST_CHECK(rig.dispatcher.focusedArea() != &part.shapeView().inputArea());
    InputDispatcher::noteKeyPress(XKB_KEY_Down);
    rig.until([&] { return shapesOf(part, node) != plain; });
    TEST_CHECK(part.shapeView().marks().focusVisible && part.shapeView().marks().cursor == node);
    InputDispatcher::notePointerPress();
    rig.until([&] { return shapesOf(part, node) == plain; });
    TEST_CHECK(!part.shapeView().marks().focusVisible && part.shapeView().marks().cursor == node);
  }

  // The ring needs the list's focus: it goes when the focus moves to an area outside the Workbench, and a switch to
  // the keyboard while the list is not focused shows none.
  void ringNeedsTheListFocus() {
    const PointerAfter pointerLast;
    InputDispatcher::notePointerPress();
    Rig rig;
    rig.settle();
    const auto& part = static_cast<const PartView&>(rig.view->instrument());
    const auto node = rig.node("big");
    rig.view->setCursor(WorkbenchEntry{.location = rig.fixture.at("big"), .folder = true});
    rig.frame();
    rig.settle();
    const auto plain = shapesOf(part, node);
    auto outside = std::make_unique<InputArea>();
    outside->setFocusable(true);
    auto* elsewhere = static_cast<InputArea*>(rig.root.addChild(std::move(outside)));
    TEST_CHECK(rig.dispatcher.focusedArea() != rig.list);
    InputDispatcher::noteKeyPress(XKB_KEY_Down); // the modality flips while the list is not focused
    rig.frame();
    rig.settle();
    TEST_CHECK(shapesOf(part, node) == plain && !part.shapeView().marks().focusVisible);
    rig.dispatcher.setFocus(rig.list);
    rig.until([&] { return shapesOf(part, node) != plain; });
    TEST_CHECK(part.shapeView().marks().focusVisible);
    rig.dispatcher.setFocus(elsewhere);
    TEST_CHECK(rig.dispatcher.focusedArea() == elsewhere);
    rig.until([&] { return shapesOf(part, node) == plain; });
    TEST_CHECK(!part.shapeView().marks().focusVisible && part.shapeView().marks().cursor == node);
  }
} // namespace

int main() {
  for (const auto instrument : {WorkbenchInstrument::Nest, WorkbenchInstrument::Iris, WorkbenchInstrument::Atlas}) {
    ringFollowsTheListCursor(instrument, WorkbenchRibbon::Flame, false);
  }
  for (const auto ribbon : {WorkbenchRibbon::Flame, WorkbenchRibbon::Flow}) {
    ringFollowsTheListCursor(WorkbenchInstrument::Nest, ribbon, true);
  }
  ringNeedsTheListFocus();
  std::println("workbench view cursor checks passed");
  return 0;
}
