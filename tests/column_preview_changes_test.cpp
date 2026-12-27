#include "metrics_renderer.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "test_check.h"
#include "ui/controls/button.h"
#include "ui/controls/label.h"
#include "ui/controls/segmented.h"
#include "ui/workbench/column_preview_changes.h"
#include "ui/workbench/column_preview_view.h"

#include <linux/input-event-codes.h>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

// The controls of a file's changes under a column preview's header, driven through a real dispatcher over the view.
namespace {
  using luciole::ColumnPreviewChanges;
  using luciole::ColumnPreviewView;

  struct Rig {
    test::MetricsRenderer renderer;
    std::unique_ptr<ColumnPreviewView> view = std::make_unique<ColumnPreviewView>();
    InputDispatcher dispatcher;
    std::uint32_t serial = 0;
    float width = 360;
    int shows = 0;
    int closes = 0;
    std::vector<bool> layouts;
    std::vector<bool> steps;
    std::vector<bool> blanks;

    Rig() {
      dispatcher.setSceneRoot(view.get());
      view->setFile("notes.txt", "Plain text document");
      view->onShowChanges = [this] { ++shows; };
      auto& row = view->changesRow();
      row.onClose = [this] { ++closes; };
      row.onLayoutChosen = [this](bool sideBySide) { layouts.push_back(sideBySide); };
      row.onStep = [this](bool forward) { steps.push_back(forward); };
      row.onIgnoreBlanks = [this](bool ignore) { blanks.push_back(ignore); };
      layout();
    }

    void layout() { view->arrange(renderer, {0, 0, width, 480}); }

    void clickAt(const Node& node, float across) {
      float x = 0;
      float y = 0;
      Node::absolutePosition(&node, x, y);
      x += node.width() * across;
      y += node.height() / 2;
      dispatcher.pointerEnter(x, y, ++serial);
      dispatcher.pointerButton(x, y, BTN_LEFT, true, ++serial, 0, false);
      dispatcher.pointerButton(x, y, BTN_LEFT, false, ++serial, 0, false);
      layout();
    }
    void click(const Node& node) { clickAt(node, 0.5F); }

    void set(const ColumnPreviewChanges& changes) {
      view->setChanges(changes);
      layout();
    }

    bool shown(const Node& node) const {
      // Bounded by the depth of the scene.
      for (const Node* at = &node; at != nullptr; at = at->parent()) {
        if (!at->visible()) {
          return false;
        }
      }
      return node.width() > 0 && node.height() > 0;
    }
    // Shown whole, inside the view.
    bool fits(const Node& node) const {
      float x = 0;
      float y = 0;
      Node::absolutePosition(&node, x, y);
      return shown(node)
          && x >= 0
          && x + node.width() <= width + 0.5F
          && y + node.height() <= view->headerHeight() + 0.5F;
    }
  };

  std::string tooltipOf(const Button& button) {
    const auto content = button.inputArea()->tooltipContent();
    const auto* text = std::get_if<std::string>(&content);
    return text != nullptr ? *text : std::string{};
  }

  void takesNoRoomUnlessOffered() {
    Rig rig;
    const float bare = rig.view->headerHeight();
    TEST_CHECK(!rig.shown(rig.view->showChangesButton()) && !rig.shown(rig.view->changesRow()));
    rig.view->setEditBar({.shown = true, .enableAvailable = true});
    rig.layout();
    TEST_CHECK(rig.shown(rig.view->enableEditingButton()) && !rig.shown(rig.view->showChangesButton()));
    rig.view->setEditBar({});
    rig.set({.offered = true, .available = true});
    // The button stands without the one that edits.
    TEST_CHECK(rig.shown(rig.view->showChangesButton()) && !rig.shown(rig.view->enableEditingButton()));
    TEST_CHECK(rig.view->headerHeight() > bare);
    rig.set({});
    TEST_CHECK(rig.view->headerHeight() == bare);
  }

  // Both buttons stand below each other where they do not fit side by side.
  void standsBesideEnableEditing() {
    Rig rig;
    rig.view->setEditBar({.shown = true, .enableAvailable = true});
    for (const float width : {360.0F, 190.0F}) {
      rig.width = width;
      rig.set({.offered = true, .available = true});
      TEST_CHECK(rig.fits(rig.view->enableEditingButton()) && rig.fits(rig.view->showChangesButton()));
      TEST_CHECK((rig.view->enableEditingButton().y() == rig.view->showChangesButton().y()) == (width > 300));
    }
  }

  void saysWhetherThereAreAny() {
    Rig rig;
    auto& button = rig.view->showChangesButton();
    rig.set({.offered = true, .available = true});
    TEST_CHECK(button.enabled() && button.label()->text() == "Show Changes");
    rig.click(button);
    TEST_CHECK(rig.shows == 1);
    rig.set({.offered = true, .unchanged = true, .reason = "None."});
    TEST_CHECK(!button.enabled() && button.label()->text() == "No Changes" && tooltipOf(button) == "None.");
    rig.click(button);
    TEST_CHECK(rig.shows == 1);
    rig.set({.offered = true, .reason = "It is binary.", .note = "It is binary."});
    TEST_CHECK(tooltipOf(button) == "It is binary." && rig.shown(rig.view->changesNoteLabel()));
    TEST_CHECK(rig.view->changesNoteLabel().text() == "It is binary.");
  }

  void controlsTheOpenView(float width) {
    Rig rig;
    rig.width = width;
    rig.view->setTextSize(12);
    rig.view->setEditBar({.shown = false});
    rig.set({
        .offered = true,
        .open = true,
        .available = true,
        .changes = 5,
        .inView = 1,
        .added = 12,
        .removed = 3,
        .note = "A new file.",
    });
    auto& row = rig.view->changesRow();
    TEST_CHECK(!rig.shown(rig.view->showChangesButton()));
    for (const Node* control : std::initializer_list<const Node*>{
             &row.closeButton(), &row.layoutChoice(), &row.previousButton(), &row.nextButton(), &row.countLabel(),
             &row.blanksButton(), &rig.view->changesNoteLabel()
         }) {
      TEST_CHECK(rig.fits(*control));
    }
    TEST_CHECK(row.countLabel().text() == "2 of 5  +12 \u22123");
    rig.click(row.previousButton());
    rig.click(row.nextButton());
    TEST_CHECK(rig.steps == (std::vector{false, true}));
    rig.clickAt(row.layoutChoice(), 0.8F);
    TEST_CHECK(rig.layouts == std::vector{true});
    rig.click(row.blanksButton());
    TEST_CHECK(rig.blanks == std::vector{true});
    rig.click(row.closeButton());
    TEST_CHECK(rig.closes == 1);
    // The state is the owner's: setting it reports nothing.
    rig.set({.offered = true, .open = true, .available = true, .sideBySide = true, .ignoresBlanks = true});
    TEST_CHECK(rig.layouts.size() == 1 && row.layoutChoice().selectedIndex() == 1);
    TEST_CHECK(!row.previousButton().enabled() && !row.nextButton().enabled() && row.countLabel().text().empty());
    rig.click(row.blanksButton());
    TEST_CHECK(rig.blanks == (std::vector{true, false}));
    rig.set({.offered = true, .open = true, .available = true, .changes = 1, .added = 1});
    TEST_CHECK(row.countLabel().text() == "1 change  +1 \u22120");
  }

  // While the view has the keyboard, a press on a control leaves it there.
  void leavesTheKeyboard() {
    Rig rig;
    rig.set({.offered = true, .open = true, .available = true, .changes = 2});
    rig.view->setKeepsKeyboard(true);
    InputArea* const holder = rig.view->openButton().inputArea(); // stands in for the view of changes
    rig.dispatcher.setFocus(holder);
    auto& row = rig.view->changesRow();
    for (const Button* button : {&row.closeButton(), &row.previousButton(), &row.nextButton(), &row.blanksButton()}) {
      rig.click(*button);
      TEST_CHECK(rig.dispatcher.focusedArea() == holder);
    }
    rig.clickAt(row.layoutChoice(), 0.8F);
    TEST_CHECK(rig.dispatcher.focusedArea() == holder && rig.layouts.size() == 1);
    rig.view->setKeepsKeyboard(false);
    rig.click(row.nextButton());
    TEST_CHECK(rig.dispatcher.focusedArea() != holder);
  }
} // namespace

int main() {
  takesNoRoomUnlessOffered();
  standsBesideEnableEditing();
  saysWhetherThereAreAny();
  for (const float width : {720.0F, 360.0F, 190.0F}) {
    controlsTheOpenView(width);
  }
  leavesTheKeyboard();
  return 0;
}
