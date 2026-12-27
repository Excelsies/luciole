#include "garden_rig.h"
#include "ui/controls/pane_header.h"

#include <chrono>

// What windows, menus, buttons and the commands of the application do with the keys of an editor: what waited for the
// editor goes to nothing of others, and nothing of theirs takes the keys from it for good.
namespace {
  using namespace luciole;
  using namespace luciole::test;

  // What was typed for a list of the editor's, which is late, is not for the menu that the user opened instead.
  void leavesTheMenusOfOthers(const LateEngine& engine) {
    for (int downs = 0; downs <= 6; ++downs) {
      const Garden files;
      Rig rig(files);
      rig.choose("tools.txt");
      rig.remove();
      rig.until([&] { return files.trashed() == 1; });
      rig.frames(300ms);
      const auto left = files.names();
      rig.edit("bed.rs");
      engine.delay(300, 300, 1);
      rig.key('o', kCtrl | KeyMod::Shift);
      for (int i = 0; i < downs; ++i) {
        rig.key(XKB_KEY_Down);
      }
      rig.key(XKB_KEY_Return);
      rig.press(1054, 70);
      rig.key(XKB_KEY_Escape); // which that one has at once, whatever the editor is doing
      TEST_CHECK(!rig.page().popup());
      rig.press(1054, 70);
      TEST_CHECK(rig.context().activePopup().kind() == ActivePopup::Kind::Menu);
      rig.until([&] { return rig.editor()->line().idle(); }); // each of these keys had its turn
      rig.frames(700ms);
      engine.delay(0, 0, 1);
      TEST_CHECK(files.names() == left && files.trashed() == 1 && !fs::exists(files.opened()));
      TEST_CHECK(rig.context().activePopup().kind() == ActivePopup::Kind::Menu);
    }
    // And no window of the editor's comes in its place.
    const std::pair<std::uint32_t, std::uint32_t> windows[]{
        {XKB_KEY_Menu, 0}, {XKB_KEY_F12, KeyMod::Shift}, {XKB_KEY_F2, 0}
    };
    for (const auto& [sym, modifiers] : windows) {
      const Garden files;
      Rig rig(files);
      rig.edit("bed.rs");
      engine.delay(300, 300, 1);
      if (sym == XKB_KEY_Menu) {
        rig.key(XKB_KEY_End); // which it waits for, as it needs no answer itself
      }
      rig.key(sym, modifiers);
      rig.type("x");
      rig.press(1054, 70);
      const auto menu = rig.context().activePopup().generation();
      rig.until([&] { return rig.editor()->line().idle(); }); // else the letter is for the text again after the click
      rig.frames(900ms);
      engine.delay(0, 0, 1);
      TEST_CHECK(rig.context().activePopup().kind() == ActivePopup::Kind::Menu);
      TEST_CHECK(rig.context().activePopup().generation() == menu);
      rig.key(XKB_KEY_Escape);
      rig.click(*rig.slot()->content());
      same(rig.saved("bed.rs"), kBed);
    }
    // Nor its menu, which waits for the caret that the press puts there. And a press that waited for a window which
    // does not come is not done either.
    for (const bool menuOfText : {true, false}) {
      const Garden files;
      Rig rig(files);
      rig.edit("bed.rs");
      const auto text = sceneRect(*rig.slot()->content());
      engine.delay(300, 300, 1);
      if (!menuOfText) {
        rig.key(XKB_KEY_F2);
      }
      rig.press(text.x + 60, text.y + 10, false, menuOfText ? BTN_RIGHT : BTN_LEFT);
      rig.press(1054, 70);
      const auto menu = rig.context().activePopup().generation();
      TEST_CHECK(rig.context().activePopup().kind() == ActivePopup::Kind::Menu);
      rig.until([&] { return rig.editor()->line().idle(); });
      rig.frames(900ms);
      engine.delay(0, 0, 1);
      TEST_CHECK(rig.context().activePopup().generation() == menu);
      if (!menuOfText) {
        rig.key(XKB_KEY_Escape);
        rig.context().dispatcher().setFocus(&rig.editor()->inputArea());
        rig.until([&] { return rig.edits("bed.rs"); });
        rig.type("y");
        same(rig.saved("bed.rs"), "ywater();\n");
      }
    }
  }

  // And what was typed for a window of the editor's is, whichever that is.
  void waitsForTheEditorsWindows(const LateEngine& engine) {
    using enum ActivePopup::Kind;
    const std::pair<ActivePopup::Kind, std::pair<std::uint32_t, std::uint32_t>> windows[]{
        {Menu, {XKB_KEY_Menu, 0}}, {Uses, {XKB_KEY_F12, KeyMod::Shift}}, {RenameUses, {XKB_KEY_F2, 0}}
    };
    for (const auto& [kind, key] : windows) {
      const Garden files;
      Rig rig(files);
      rig.edit("bed.rs");
      bool there = false;
      rig.key(key.first, key.second);
      rig.until([&] { return rig.context().activePopup().kind() == kind; });
      rig.key(XKB_KEY_Escape);
      rig.until([&] { return !rig.page().popup(); });
      rig.until([&] { return rig.edits("bed.rs"); });
      engine.delay(300, 300, 1);
      rig.key(XKB_KEY_Home);
      rig.key(key.first, key.second);
      rig.key(XKB_KEY_Escape);
      rig.type("x");
      rig.until([&] {
        there = there || rig.context().activePopup().kind() == kind;
        return there && !rig.page().popup() && rig.bar().unsaved;
      });
      engine.delay(0, 0, 1);
      same(rig.saved("bed.rs"), "xwater();\n");
      TEST_CHECK(files.untouched());
    }
  }

  void endsOnlyTheComposing(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    rig.app->keyboard({.sym = XKB_KEY_dead_acute, .utf32 = 0xb4, .pressed = true, .preedit = true});
    rig.until([&] { return rig.editor()->composing() == "\u00b4"; });
    rig.key(XKB_KEY_Escape);
    rig.frames();
    rig.until([&] { return rig.edits("bed.rs") && rig.editor()->composing().empty(); });
    rig.remove();
    same(rig.saved("bed.rs"), "ater();\n");
    TEST_CHECK(files.untouched());
    rig.key(XKB_KEY_Escape);
    rig.until([&] { return rig.page().hasKeys(); });
  }

  void keepsTheFocusOnAnyButton(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_Home, kCtrl);
    const auto text = sceneRect(*rig.slot()->content());
    for (const std::uint32_t button : {BTN_MIDDLE, BTN_SIDE}) {
      rig.press(text.x + 60, text.y + text.height - 20, false, button);
      rig.frames();
      TEST_CHECK(rig.page().editorFocused() && !rig.page().popup());
    }
    rig.type("x");
    same(rig.saved("bed.rs"), "xwater();\n");
    // It selects nothing when it is moved after a click.
    rig.drag(text.x + 60, text.y + 10, text.x + 120, text.y + 10, BTN_MIDDLE);
    rig.frames();
    rig.until([&] { return rig.edits("bed.rs"); });
    rig.type("y");
    same(rig.saved("bed.rs"), "xywater();\n");
    // Nor after one of the left button, which does select when it is moved.
    rig.press(text.x + 60, text.y + 10);
    rig.until([&] { return rig.edits("bed.rs"); });
    rig.drag(text.x + 60, text.y + 10, text.x + 120, text.y + 10, BTN_MIDDLE);
    rig.frames();
    rig.type("z");
    auto kept = rig.saved("bed.rs");
    std::erase(kept, 'z');
    same(kept, "xywater();\n");
  }

  // Commands that make, or bring back, a file are the list's.
  void runsNoCommandOfTheList(const LateEngine& /*engine*/) {
    const Garden files;
    Nobodys rig(files);
    rig.choose("plant.rs");
    rig.remove();
    rig.until([&] { return files.trashed() == 1; });
    rig.frames(300ms);
    const auto left = files.names();
    rig.again();
    for (const auto& [sym, modifiers] : std::initializer_list<std::pair<std::uint32_t, std::uint32_t>>{
             {'z', kCtrl}, {'z', kCtrl | KeyMod::Shift}, {'n', kCtrl | KeyMod::Shift}, {'n', kCtrl | kAlt}, {'v', kCtrl}
         }) {
      rig.key(sym, modifiers);
      rig.frames(200ms);
      TEST_CHECK(files.trashed() == 1 && !rig.page().popup() && files.names() == left);
    }
    // They are there again with the list.
    rig.key(XKB_KEY_Escape);
    rig.key('z', kCtrl);
    rig.until([&] { return fs::exists(files.folder / "plant.rs"); });
  }

  // The list is still in its place under an instrument that covers it.
  void pressesWhatCoversTheList(const LateEngine& /*engine*/) {
    const Garden files;
    files.set("workbench_instrument_collapsed = true", "workbench_instrument_collapsed = false");
    Nobodys rig(files);
    const auto* const header = AppRig::find<PaneHeader>(rig.page().root(), [](const PaneHeader& each) {
      return each.expandButton() != nullptr;
    });
    TEST_CHECK(header != nullptr);
    rig.click(*header->expandButton());
    rig.frames(300ms);
    TEST_CHECK(rig.context().filePaneCovered() && !rig.page().hasKeys());
    const auto list = sceneRect(*rig.list());
    rig.press(list.x + 60, list.y + 60, false, BTN_RIGHT);
    rig.frames();
    TEST_CHECK(!rig.page().hasKeys());
    rig.key(XKB_KEY_Escape);
    TEST_CHECK(!rig.page().popup());
    rig.pressAll();
    TEST_CHECK(files.untouched());
  }

  // A control that has the focus takes its keys, and what it does not take is still not for the list.
  void givesAControlItsKeys(const LateEngine& /*engine*/) {
    const Garden files;
    Nobodys rig(files);
    auto* const button = rig.slot()->enableEditingButton().inputArea();
    rig.context().dispatcher().setFocus(button);
    rig.remove(2);
    rig.key(XKB_KEY_F2);
    rig.type("x");
    TEST_CHECK(files.untouched() && rig.context().dispatcher().focusedArea() == button);
    rig.type(" ");
    rig.until([&] { return rig.edits("tools.txt"); });
  }
} // namespace

int main(int argc, char** argv) {
  return runCases(
      argc, argv,
      {
          {"others", leavesTheMenusOfOthers},
          {"windows", waitsForTheEditorsWindows},
          {"composing", endsOnlyTheComposing},
          {"buttons", keepsTheFocusOnAnyButton},
          {"commands", runsNoCommandOfTheList},
          {"covered", pressesWhatCoversTheList},
          {"control", givesAControlItsKeys},
      }
  );
}
