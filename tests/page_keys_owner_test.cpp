#include "app/page/key_owner.h"
#include "browser/browser_controller.h"
#include "fs/location.h"
#include "garden_rig.h"
#include "incant/engine_path.h"
#include "late_engine.h"
#include "ui/controls/code_editor_view.h"
#include "ui/controls/pane_header.h"

#include <chrono>
#include <format>
#include <fstream>
#include <functional>
#include <print>
#include <source_location>
#include <string>
#include <string_view>
#include <sys/stat.h>

// The three rules of KeyOwner in the application itself: the text has the keys while it has the focus, whatever folder
// is opening; a folder that is opening ends; and what waited for the editor goes to nothing of others.
namespace {
  using namespace luciole;
  using namespace luciole::test;

  void
  same(std::string_view is, std::string_view wants, std::source_location caller = std::source_location::current()) {
    if (is != wants) {
      std::println("line {}: '{}', and not '{}'", caller.line(), is, wants);
      TEST_CHECK(false);
    }
  }

  // A press on a drive: the folder comes once that is mounted, if it ever is.
  void pressDrive(Rig& rig) {
    rig.context().opensFolder();
    rig.context().dispatcher().setFocus(rig.list()->focusArea());
    rig.frames();
    TEST_CHECK(!rig.page().hasKeys() && !rig.page().editorFocused());
  }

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

  // A folder that comes after so long that its keys were given up.
  void goesToAFolderThatComesLate(const LateEngine& /*engine*/) {
    enum class From { Text, Control, ThenField };
    for (const auto from : {From::Text, From::Control, From::ThenField}) {
      const Garden files;
      Rig rig(files);
      rig.edit("bed.rs");
      if (from == From::Control) { // which keeps the focus, as a drive in the sidebar may
        rig.context().dispatcher().setFocus(rig.slot()->stopEditingButton().inputArea());
        rig.context().opensFolder();
      } else {
        pressDrive(rig);
      }
      rig.frames(KeyOwner::kPatience + 300ms);
      rig.remove();
      TEST_CHECK(!rig.page().hasKeys());
      if (from == From::ThenField) {
        rig.key('l', kCtrl); // the user went on
        rig.frames();
      }
      rig.context().browser().open(Location::fromPath((files.folder / "shed").native()));
      rig.until([&] { return rig.folder() == "/garden/shed" && !rig.model().rows().empty(); });
      rig.frames(200ms);
      const bool listFocused = rig.context().dispatcher().focusedArea() == rig.list()->focusArea();
      TEST_CHECK(rig.page().hasKeys() != (from == From::ThenField) && files.untouched());
      TEST_CHECK(listFocused || !rig.page().hasKeys());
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

  // A file that the list does not show now.
  void goesToAFileThatIsFilteredOut(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.key('f', kCtrl);
    rig.type("bed");
    rig.until([&] { return rig.model().rows().size() == 1; });
    rig.frames(300ms);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_F12);
    rig.type("x");
    same(rig.saved("plant.rs"), "// here\npub fn xwater() {}\n");
    TEST_CHECK(rig.context().browser().searchQuery().empty() && rig.cursorAt() == "plant.rs" && files.untouched());
    // One that stays hidden: the text is not left for it.
    AppFiles::put(files.folder / ".hidden", "bed.rs\n");
    rig.frames(300ms);
    rig.back();
    rig.until([&] { return !rig.bar().notice.empty(); });
    same(rig.bar().notice, "bed.rs is hidden, and the list does not show hidden files. You are still in plant.rs.");
    rig.until([&] { return rig.edits("plant.rs"); });
  }

  // A backup is one of the files that the list shows, or is not.
  void goesToABackup(const LateEngine& /*engine*/) {
    for (const bool shown : {true, false}) {
      const Garden files;
      files.write("bed.rs~", kBed);
      Rig rig(files);
      rig.edit("bed.rs~");
      rig.key(XKB_KEY_F12);
      rig.until([&] { return rig.edits("plant.rs"); });
      if (!shown) {
        rig.context().browser().setShowBackups(false);
        rig.frames(300ms);
      }
      rig.back();
      if (shown) {
        rig.until([&] { return rig.edits("bed.rs~"); });
      } else {
        rig.until([&] { return !rig.bar().notice.empty(); });
        TEST_CHECK(rig.bar().notice.contains("bed.rs~ ") && rig.shownName() == "plant.rs");
      }
    }
  }

  // Its folder is shown, and it is not there any more.
  void saysThatAFileIsMissing(const LateEngine& engine) {
    const Garden files;
    files.write("bed.rs", "soil();\n");
    files.write("shed/soil.rs", "pub fn soil() {}\n");
    Rig rig(files);
    rig.edit("bed.rs");
    engine.delay(300, 300, 1);
    rig.key(XKB_KEY_F12);
    rig.until([&] { return rig.editor() == nullptr && !rig.page().popup(); });
    fs::remove(files.folder / "shed/soil.rs");
    engine.delay(0, 0, 1);
    rig.until([&] {
      return AppRig::find<Label>(
                 rig.page().root(), [](const Label& each) { return each.text() == "The list does not show soil.rs."; }
             )
          != nullptr;
    });
    TEST_CHECK(!rig.page().hasKeys());
  }

  // Its folder is opened a while after the user asked for the file, as the first row in view has to be read before.
  // Until then the list says nothing about that file.
  void waitsForTheFolderOfAFile(const LateEngine& /*engine*/) {
    const Garden files;
    files.write("bed.rs", "soil();\n");
    files.write("shed/soil.rs", "pub fn soil() {}\n");
    Rig rig(files);
    rig.edit("bed.rs");
    constexpr std::size_t kSeeds = 3000; // so many that they are not all read
    for (std::size_t i = 0; i < kSeeds; ++i) {
      files.write(std::format("seeds{:04}.txt", i), "");
    }
    rig.until([&] {
      return rig.model().rows().size() > kSeeds && rig.model().snapshot().status == DirectoryStatus::Ready;
    });
    rig.until([&] { return rig.edits("bed.rs"); });
    bool waited = false;
    auto& browser = rig.context().browser();
    browser.setCaptureViewport([&] {
      const std::array last{rig.model().rows().back()};
      waited = waited || rig.model().metadataPending(last);
      return BrowseViewport{.first = last.front()};
    });
    rig.key(XKB_KEY_F12);
    rig.until([&] { return rig.edits("soil.rs"); });
    browser.setCaptureViewport({});
    TEST_CHECK(waited && rig.bar().notice.empty());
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

  // The other file comes after what was typed for it was given up. The bar still says so then, whatever is typed, for
  // long enough to be read.
  void saysWhatWasLost(const LateEngine& engine) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    engine.delay(300, 300, 1);
    rig.key(XKB_KEY_F12);
    rig.type("a");
    rig.until([&] { return rig.editor() == nullptr && !rig.page().popup(); });
    engine.delay(11'000, 11'000, 1); // more than the letter waits
    rig.until([&] { return rig.bar().notice == kGivenUp; });
    const auto given = std::chrono::steady_clock::now();
    TEST_CHECK(!rig.bar().editing);
    engine.delay(0, 0, 1);
    rig.until([&] { return rig.edits("plant.rs"); });
    same(rig.bar().notice, kGivenUp);
    while (std::chrono::steady_clock::now() - given < 2500ms) {
      rig.type("b");
      same(rig.bar().notice, kGivenUp);
      rig.frames(150ms);
    }
    rig.frames(3s);
    rig.type("c");
    rig.until([&] { return rig.bar().notice.empty(); });
    const auto without = [](std::string text) { // the letters typed after that
      std::erase_if(text, [](char each) { return each == 'b' || each == 'c'; });
      return text;
    };
    same(without(rig.saved("plant.rs")), without(std::string(kPlant)));
    TEST_CHECK(files.read("bed.rs") == kBed);
  }

  // The bar says that the text is still the one before, until the user stops typing for the other.
  void saysWhereTheUserIs(const LateEngine& /*engine*/) {
    const Garden files;
    TEST_CHECK(::chmod((files.folder / "plant.rs").c_str(), 0444) == 0);
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_F12);
    rig.type("a");
    const auto start = std::chrono::steady_clock::now();
    rig.until([&] { return !rig.bar().notice.empty(); });
    const std::string says = "plant.rs is read-only. What was typed after it was dropped. You are still in bed.rs.";
    same(rig.bar().notice, says);
    while (std::chrono::steady_clock::now() - start < 5s) {
      rig.type("b");
      rig.frames(150ms);
      same(rig.bar().notice, says);
    }
    rig.frames(1200ms);
    rig.type("c");
    rig.until([&] { return rig.bar().notice.empty(); });
    TEST_CHECK(rig.saved("bed.rs").ends_with("bcwater();\n") && files.read("plant.rs") == kPlant);
  }

  // The user closes the editor, and goes back to the file before that they are asked about.
  void goesOnFromTheQuestion(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_F12);
    rig.type("x");
    rig.until([&] { return rig.edits("plant.rs") && rig.bar().unsaved; });
    rig.key(XKB_KEY_Escape);
    rig.back();
    rig.until([&] { return rig.asks(); });
    rig.frames(300ms);
    rig.answer("No");
    rig.until([&] { return rig.page().hasKeys() || rig.edits("bed.rs"); });
    TEST_CHECK(!rig.page().hasKeys());
    rig.key(XKB_KEY_Home, kCtrl);
    rig.type("y");
    same(rig.saved("bed.rs"), "ywater();\n");
    TEST_CHECK(files.untouched() && files.read("plant.rs") == kPlant);
  }

  // The user closes the editor while it is on its way to another file, which then does not come.
  // The bar says so when the command had still to wait for a key before it, as with all that was typed and not done.
  void stopsOnTheWay(const LateEngine& engine) {
    for (const auto& [changed, waits] : {std::pair(false, false), {true, false}, {true, true}}) {
      const Garden files;
      Rig rig(files);
      rig.edit("bed.rs");
      if (changed) {
        rig.key(XKB_KEY_End);
        rig.type(" ");
        rig.key(XKB_KEY_Home);
        rig.until([&] { return rig.edits("bed.rs") && rig.bar().unsaved; });
      }
      engine.delay(400, 400, 1);
      if (waits) {
        rig.key(XKB_KEY_Home);
      }
      rig.key(XKB_KEY_F12);
      rig.click(rig.slot()->stopEditingButton());
      if (changed) {
        rig.until([&] { return rig.asks(); });
        rig.frames(1200ms);
        rig.answer("No");
      }
      rig.until([&] { return rig.page().hasKeys() && !rig.bar().editing; });
      rig.until([&] { return !waits || rig.bar().notice == kGivenUp; });
      rig.frames(1200ms);
      engine.delay(0, 0, 1);
      TEST_CHECK(rig.page().hasKeys() && !rig.bar().editing && rig.shownName() == "bed.rs");
      same(rig.bar().notice, waits ? std::string_view(kGivenUp) : "");
      TEST_CHECK(files.untouched() && files.read("bed.rs") == kBed);
    }
  }

  // The same once it is known where to go, and only the other file is looked at first.
  void stopsBeforeItIsLeft(const LateEngine& /*engine*/) {
    for (const bool changed : {false, true}) {
      const Garden files;
      Rig rig(files);
      rig.jump();
      if (changed) {
        rig.type("x");
        rig.until([&] { return rig.edits("plant.rs") && rig.bar().unsaved; });
      }
      rig.back();
      rig.click(rig.slot()->stopEditingButton());
      if (changed) {
        rig.until([&] { return rig.asks(); });
        rig.frames(500ms);
        rig.answer("No");
      }
      rig.until([&] { return rig.page().hasKeys() && !rig.bar().editing; });
      rig.frames(500ms);
      TEST_CHECK(rig.page().hasKeys() && !rig.bar().editing && rig.shownName() == "plant.rs");
      TEST_CHECK(files.untouched() && files.read("plant.rs") == kPlant);
    }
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
  if (!incant::findEngine(incant::EnginePlaces::fromProcess())) {
    std::println("skipped, as there is no text engine");
    return 77;
  }
  const LateEngine engine;
  const std::pair<std::string_view, void (*)(const LateEngine&)> tests[]{
      {"focus", hasTheKeysWithTheFocus},
      {"loads", typesWhileAFolderLoads},
      {"fails", goesBackWhenAFolderFails},
      {"awaited", changesTheViewBeforeTheEditorComes},
      {"long", goesToAFolderThatComesLate},
      {"listing", waitsForTheListing},
      {"columns", goesByColumns},
      {"column-back", goesBackToTheColumn},
      {"others", leavesTheMenusOfOthers},
      {"windows", waitsForTheEditorsWindows},
      {"composing", endsOnlyTheComposing},
      {"filtered", goesToAFileThatIsFilteredOut},
      {"backup", goesToABackup},
      {"missing", saysThatAFileIsMissing},
      {"folder-of-file", waitsForTheFolderOfAFile},
      {"buttons", keepsTheFocusOnAnyButton},
      {"lost", saysWhatWasLost},
      {"still", saysWhereTheUserIs},
      {"question", goesOnFromTheQuestion},
      {"stops", stopsOnTheWay},
      {"stops-back", stopsBeforeItIsLeft},
      {"by-itself", closesByItself},
      {"up", leavesTheText},
      {"commands", runsNoCommandOfTheList},
      {"covered", pressesWhatCoversTheList},
      {"half", goesToTheOtherHalf},
      {"keeps-up", changesTheViewOfAnEditorThatKeepsUp},
      {"control", givesAControlItsKeys},
  };
  for (const auto& [name, test] : tests) {
    if (argc < 2 || name == argv[1]) {
      std::println("{}", name);
      test(engine);
    }
  }
  return 0;
}
