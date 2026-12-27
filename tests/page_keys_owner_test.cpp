#include "app/page/key_owner.h"
#include "browser/browser_controller.h"
#include "fs/location.h"
#include "garden_rig.h"
#include "ui/controls/code_editor_view.h"

#include <chrono>
#include <format>
#include <fstream>
#include <string_view>

// Who has the keys while a folder or an editor is on its way, by the three rules of KeyOwner: the text while it has the
// focus, whatever is opening; the list once the folder that the user opened is there, or the user closed the text; and
// nobody until then.
namespace {
  using namespace luciole;
  using namespace luciole::test;

  void hasTheKeysWithTheFocus(const LateEngine& /*engine*/) {
    const Garden files;
    {
      Rig rig(files);
      rig.edit("bed.rs");
      pressDrive(rig);
      rig.click(*rig.slot()->content());
      TEST_CHECK(rig.page().editorFocused());
      rig.type("x");
      rig.key(XKB_KEY_Tab);
      rig.until([&] { return rig.edits("bed.rs") && rig.bar().unsaved; });
      TEST_CHECK(!rig.page().hasKeys());
      rig.key(XKB_KEY_Escape); // asks, as ever
      rig.until([&] { return rig.asks(); });
      rig.answer("No");
      rig.until([&] { return rig.page().hasKeys(); });
      TEST_CHECK(files.untouched() && files.read("bed.rs") == kBed);
    }
    Rig rig(files);
    rig.edit("bed.rs");
    pressDrive(rig);
    rig.click(*rig.slot()->content());
    rig.key(XKB_KEY_Home, kCtrl);
    rig.key('f', kCtrl);
    rig.type("ter");
    rig.key(XKB_KEY_Escape);
    rig.remove();
    same(rig.saved("bed.rs"), "wa();\n");
    TEST_CHECK(files.untouched());
  }

  // A folder with many files, before which the user goes back to the text.
  void typesWhileAFolderLoads(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_Up, kAlt);
    TEST_CHECK(!rig.page().editorFocused() && !rig.page().hasKeys());
    rig.remove(2);
    rig.click(*rig.slot()->content());
    rig.key(XKB_KEY_Home, kCtrl);
    rig.type("abc");
    rig.until([&] { return rig.asks(); });
    rig.answer("Save");
    rig.until([&] { return !rig.page().popup() && rig.folder().empty(); });
    rig.frames(200ms);
    same(files.read("bed.rs"), "abcwater();\n");
    // The folder was opened before the user went back to the text, so it leads nowhere now.
    TEST_CHECK(!rig.page().hasKeys() && files.untouched());
  }

  // Whoever had the keys has them again.
  void goesBackWhenAFolderFails(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.choose("tools.txt");
    rig.context().opensFolder();
    rig.context().dispatcher().setFocus(nullptr); // as after a press on a button
    rig.context().folderSettled();
    TEST_CHECK(rig.page().hasKeys());
    rig.key(XKB_KEY_Up);
    TEST_CHECK(rig.cursorAt() != "tools.txt");

    rig.edit("bed.rs");
    rig.context().dispatcher().setFocus(nullptr); // which the press takes first
    pressDrive(rig);
    rig.remove(2); // which are nobody's
    rig.context().folderSettled();
    TEST_CHECK(rig.page().editorFocused());
    rig.key(XKB_KEY_Home, kCtrl);
    rig.type("x");
    same(rig.saved("bed.rs"), "xwater();\n");
    // Not from a field that the user went to meanwhile.
    pressDrive(rig);
    rig.key('l', kCtrl);
    rig.context().folderSettled();
    TEST_CHECK(!rig.page().editorFocused() && !rig.page().hasKeys());
    rig.remove();
    rig.key(XKB_KEY_Escape);
    TEST_CHECK(files.untouched());
  }

  // The view is changed while the first editor of the page is still to come, or the first one after a table, which
  // keeps up with what is typed.
  void changesTheViewBeforeTheEditorComes(const LateEngine& engine) {
    for (const bool table : {false, true}) {
      const Garden files;
      files.write("beds.csv", "bed,plant\n1,kale\n");
      Rig rig(files);
      const auto enable = [&](std::string_view name) {
        rig.choose(name);
        rig.until([&] { return rig.shownName() == name && rig.bar().enableAvailable; });
        rig.frames();
        rig.click(rig.slot()->enableEditingButton());
      };
      if (table) {
        enable("beds.csv");
        rig.until([&] { return rig.page().editorFocused(); });
        rig.key(XKB_KEY_Escape);
        rig.until([&] { return rig.page().hasKeys(); });
      }
      const auto left = files.names();
      engine.delay(300, 300, 1);
      enable("bed.rs");
      rig.type("abc");
      rig.key('2', kCtrl);
      TEST_CHECK(!rig.page().hasKeys());
      rig.remove();
      rig.frames(700ms);
      rig.remove();
      rig.frames(200ms);
      engine.delay(0, 0, 1);
      TEST_CHECK(!rig.page().hasKeys() && files.names() == left && files.trashed() == 0);
      rig.key('4', kCtrl); // which the next one starts with
      rig.frames(300ms);
    }
  }

  // A folder that comes after so long that its keys were given up. All wait at the same time.
  void goesToAFolderThatComesLate(const LateEngine& /*engine*/) {
    const Garden files;
    Rig fromText(files);
    Rig fromControl(files);
    Rig thenField(files);
    for (auto* const rig : {&fromText, &fromControl, &thenField}) {
      rig->edit("bed.rs");
      if (rig == &fromControl) { // which keeps the focus, as a drive in the sidebar may
        rig->context().dispatcher().setFocus(rig->slot()->stopEditingButton().inputArea());
        rig->context().opensFolder();
        TEST_CHECK(!rig->page().hasKeys() && !rig->page().editorFocused());
      } else {
        pressDrive(*rig);
      }
    }
    thenField.frames(KeyOwner::kPatience + 300ms);
    for (auto* const rig : {&fromText, &fromControl, &thenField}) {
      rig->remove();
      TEST_CHECK(!rig->page().hasKeys());
      if (rig == &thenField) {
        rig->key('l', kCtrl); // the user went on
        rig->frames();
      }
      rig->context().browser().open(Location::fromPath((files.folder / "shed").native()));
      rig->until([&] { return rig->folder() == "/garden/shed" && !rig->model().rows().empty(); });
      rig->frames(200ms);
      const bool listFocused = rig->context().dispatcher().focusedArea() == rig->list()->focusArea();
      TEST_CHECK(rig->page().hasKeys() != (rig == &thenField) && files.untouched());
      TEST_CHECK(listFocused || !rig->page().hasKeys());
    }
  }

  // The list still shows the folder before when the browser was told of the next one.
  void waitsForTheListing(const LateEngine& /*engine*/) {
    const Garden files;
    Nobodys rig(files);
    rig.context().opensFolder();
    rig.context().browser().open(Location::network());
    TEST_CHECK(rig.model().snapshot().status == DirectoryStatus::Loading && !rig.page().hasKeys());
    rig.pressAll();
    TEST_CHECK(files.untouched());
    // And a field that the user goes to before it comes keeps the focus.
    Nobodys other(files);
    const auto here = *other.model().snapshot().location;
    other.context().opensFolder();
    other.context().browser().open(here);
    other.key('l', kCtrl);
    other.until([&] { return other.page().hasKeys(); });
    auto* const field = other.context().dispatcher().focusedArea();
    TEST_CHECK(field != nullptr && field != other.list()->focusArea());
    other.remove();
    TEST_CHECK(files.untouched());
  }

  void goesByColumns(const LateEngine& /*engine*/) {
    const Garden files;
    files.write("../notes.txt", "one\n");
    for (const bool left : {false, true}) {
      Rig rig(files);
      rig.edit("bed.rs");
      rig.key('3', kCtrl);
      rig.until([&] { return rig.editor() == nullptr && !rig.model().rows().empty(); });
      rig.frames(200ms);
      TEST_CHECK(!rig.page().hasKeys());
      if (left) {
        rig.key(XKB_KEY_Escape);
      }
      for (const auto* const folder : {"up", "back"}) {
        rig.key(folder == std::string_view("up") ? XKB_KEY_Up : XKB_KEY_Left, kAlt);
        if (!rig.page().hasKeys()) {
          rig.remove(); // the column is not there yet
        }
        rig.until([&] { return rig.page().hasKeys() && !rig.model().rows().empty(); });
        rig.frames(200ms);
        TEST_CHECK(files.untouched());
        rig.key(XKB_KEY_Home);
        const auto first = rig.cursorAt();
        rig.key(XKB_KEY_Down);
        TEST_CHECK(!first.empty() && rig.cursorAt() != first);
        rig.frames(200ms);
      }
      rig.key('4', kCtrl); // which the next one starts with
      rig.frames(300ms);
    }
  }

  // Two acts, of which the second leads to the column that the first one opened and that is still loading.
  void goesBackToTheColumn(const LateEngine& /*engine*/) {
    const Garden files;
    files.set("show_drives = false", "show_drives = false\nmiller_show_parents = false");
    for (int i = 0; i < 40000; ++i) {
      std::ofstream(files.home / std::format("seed{}", i)); // so many that it takes a while
    }
    Rig rig(files);
    const auto garden = *rig.model().snapshot().location;
    rig.context().browser().open(Location::fromPath(files.home.native()));
    rig.context().browser().open(garden);
    rig.until([&] { return rig.model().rows().size() == files.before.size(); });
    rig.frames(100ms);
    rig.edit("bed.rs");
    rig.key('3', kCtrl);
    rig.until([&] { return rig.editor() == nullptr && !rig.model().rows().empty(); });
    rig.frames(200ms);
    TEST_CHECK(!rig.page().hasKeys());
    rig.key(XKB_KEY_Up, kAlt);
    rig.until([&] { return rig.model().snapshot().status == DirectoryStatus::Loading; });
    rig.key(XKB_KEY_Left, kAlt);
    TEST_CHECK(rig.model().snapshot().status == DirectoryStatus::Loading && !rig.page().hasKeys());
    rig.remove(); // it is not there yet
    rig.until([&] { return rig.page().hasKeys(); });
    TEST_CHECK(rig.model().snapshot().location != garden && files.untouched());
  }

  // The editor that the user closed before says nothing about one that closes by itself.
  void closesByItself(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_Escape);
    rig.until([&] { return rig.page().hasKeys() && !rig.bar().editing; });
    rig.edit("bed.rs");
    fs::remove(files.folder / "bed.rs");
    rig.until([&] { return !rig.page().editorFocused(); });
    rig.frames(300ms);
    TEST_CHECK(!rig.page().hasKeys());
    rig.remove();
    rig.frames(200ms);
    TEST_CHECK(files.trashed() == 0);
  }

  // A folder that is opened from the text takes the focus from it, and the list has the keys once it is there.
  void leavesTheText(const LateEngine& /*engine*/) {
    const Garden files;
    for (const auto way : {XKB_KEY_Up, XKB_KEY_Left}) {
      Rig rig(files);
      const auto garden = *rig.model().snapshot().location;
      rig.context().browser().open(Location::fromPath(files.home.native()));
      rig.context().browser().open(garden);
      rig.until([&] { return rig.model().rows().size() == files.before.size(); });
      rig.frames(100ms);
      rig.edit("bed.rs");
      rig.key(way, kAlt);
      TEST_CHECK(!rig.page().hasKeys() && !rig.page().editorFocused());
      rig.remove();
      rig.until([&] { return rig.page().hasKeys() && rig.model().snapshot().location != garden; });
      TEST_CHECK(files.untouched() && files.read("bed.rs") == kBed);
    }
  }

  // The other half of a split window.
  void goesToTheOtherHalf(const LateEngine& /*engine*/) {
    const Garden files;
    Nobodys rig(files);
    auto& first = rig.page();
    rig.key(XKB_KEY_F3);
    rig.until([&] { return &rig.page() != &first && rig.page().root() != nullptr && !rig.model().rows().empty(); });
    rig.frames(200ms);
    TEST_CHECK(!first.hasKeys());
    rig.key(XKB_KEY_F6);
    rig.until([&] { return &rig.page() == &first; });
    TEST_CHECK(first.hasKeys());
  }

  // Without the engine an editor keeps up with what is typed, so a view that the user asks for has the keys after it.
  void changesTheViewOfAnEditorThatKeepsUp(const LateEngine& /*engine*/) {
    const auto edit = [](Rig& rig) {
      rig.choose("bed.rs");
      rig.until([&] { return rig.shownName() == "bed.rs" && rig.bar().enableAvailable; });
      rig.frames();
      rig.click(rig.slot()->enableEditingButton());
      rig.until([&] { return rig.page().editorFocused(); });
      rig.frames();
      return dynamic_cast<CodeEditorView*>(rig.slot()->content());
    };
    const Garden files;
    files.set("workbench_incant_editor = true", "workbench_incant_editor = false");
    { // But not while a folder is to come, whose keys are not for the one before.
      Rig rig(files);
      (void)edit(rig);
      pressDrive(rig);
      rig.key('2', kCtrl);
      rig.frames(300ms);
      TEST_CHECK(!rig.page().hasKeys());
      rig.key('4', kCtrl);
      rig.frames(300ms);
    }
    Rig rig(files);
    auto* const text = edit(rig);
    TEST_CHECK(text != nullptr);
    // What puts a file at risk is as it is with the engine.
    rig.app->keyboard({.sym = XKB_KEY_dead_acute, .utf32 = 0xb4, .pressed = true, .preedit = true});
    TEST_CHECK(!text->composing().empty());
    rig.key(XKB_KEY_Escape);
    TEST_CHECK(rig.page().editorFocused() && text->composing().empty());
    const auto area = sceneRect(*text);
    for (const std::uint32_t button : {BTN_MIDDLE, BTN_RIGHT}) {
      rig.press(area.x + 60, area.y + area.height - 20, false, button);
      TEST_CHECK(rig.page().editorFocused());
    }
    rig.key('2', kCtrl);
    rig.frames(300ms);
    TEST_CHECK(rig.page().hasKeys());
    rig.key(XKB_KEY_Down);
    TEST_CHECK(rig.cursorAt() != "bed.rs" && files.untouched());
  }
} // namespace

int main(int argc, char** argv) {
  return runCases(
      argc, argv,
      {
          {"focus", hasTheKeysWithTheFocus},
          {"loads", typesWhileAFolderLoads},
          {"fails", goesBackWhenAFolderFails},
          {"awaited", changesTheViewBeforeTheEditorComes},
          {"long", goesToAFolderThatComesLate},
          {"listing", waitsForTheListing},
          {"columns", goesByColumns},
          {"column-back", goesBackToTheColumn},
          {"by-itself", closesByItself},
          {"up", leavesTheText},
          {"half", goesToTheOtherHalf},
          {"keeps-up", changesTheViewOfAnEditorThatKeepsUp},
      }
  );
}
