#include "config/state_store.h"
#include "garden_rig.h"
#include "git_repository.h"
#include "i18n/i18n.h"
#include "ui/controls/diff_view.h"
#include "ui/controls/markdown_view.h"
#include "ui/controls/pane_header.h"

#include <chrono>
#include <format>
#include <source_location>
#include <string>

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

  // Rows of a broken line are the text's as well: the keys that go by them, and any press and drag among them.
  void keepsTheKeysOnRows(const LateEngine& /*engine*/) {
    const Garden files;
    files.write("bed.rs", kLongBed);
    if (!wrapsAll()) {
      files.set("workbench_incant_editor = true", "workbench_incant_editor = true\nworkbench_wrap_code = true");
    }
    Rig rig(files);
    rig.edit("bed.rs");
    rig.until([&] { return rig.editor()->wrapped() && rig.edits("bed.rs"); });
    const auto rests = [&](std::source_location caller = std::source_location::current()) {
      rig.until([&] { return rig.edits("bed.rs"); }, caller);
      rig.frames();
      luciole::test::check(
          !rig.page().hasKeys() && !rig.page().popup() && files.untouched(), "the text has the keys", caller
      );
    };
    // Past the first row and the last one there is nothing else to go to.
    for (const auto way : {XKB_KEY_Up, XKB_KEY_Down, XKB_KEY_Page_Up, XKB_KEY_Page_Down, XKB_KEY_Up}) {
      for (int i = 0; i < 40; ++i) {
        rig.key(way);
      }
      rests();
    }
    const auto view = sceneRect(*rig.editor());
    const auto list = sceneRect(*rig.list());
    const auto top = rig.editor()->cellRect(0, 0);
    const auto from = rig.editor()->cellRect(0, 200);
    const auto to = rig.editor()->cellRect(0, 300);
    TEST_CHECK(top && from && to && top->y < from->y && from->y < to->y);
    const float x = view.x + from->x + 2;
    const float y = view.y + from->y + (from->height / 2);
    const float toX = view.x + to->x + 2;
    const float toY = view.y + to->y + (to->height / 2);
    const auto selects = [&] {
      const auto state = rig.editor()->textInputState();
      return state.cursor != state.anchor;
    };
    rig.drag(x, y, toX, toY);
    rests();
    TEST_CHECK(selects());
    rig.frames(500ms); // else it is a double click
    rig.press(x, y);
    rests();
    TEST_CHECK(!selects() && rig.editor()->textInputState().cursor == 200);
    rig.press(x, y, false, BTN_MIDDLE);
    rests();
    rig.drag(x, y, toX, toY, BTN_MIDDLE);
    rests();
    TEST_CHECK(!selects() && rig.editor()->textInputState().cursor == 200);
    rig.press(x, y, false, BTN_RIGHT);
    rig.until([&] { return rig.page().popup(); });
    rig.key(XKB_KEY_Escape);
    rests();
    rig.drag(x, y, list.x + 60, list.y + 60);
    rests();
    rig.key(XKB_KEY_Home, kCtrl);
    rig.remove(2);
    same(rig.saved("bed.rs"), kLongBed.substr(2));
    TEST_CHECK(files.untouched());
  }

  // What is typed after the command that wraps lines is for the text, however late the answers are.
  void wrapsWithoutTakingTheKeys(const LateEngine& engine) {
    const Garden files;
    files.write("bed.rs", kLongBed);
    Rig rig(files);
    rig.edit("bed.rs");
    std::string text = kLongBed;
    for (const int delay : {0, 200, 0}) {
      const bool wrapped = rig.editor()->wrapped();
      rig.key(XKB_KEY_Menu);
      rig.until([&] { return rig.page().popup(); });
      rig.frames();
      engine.delay(delay, delay, 1);
      TEST_CHECK(rig.pressWrap() && !rig.page().popup());
      rig.key(XKB_KEY_Home, kCtrl);
      rig.remove();
      rig.key(XKB_KEY_Down);
      rig.key(XKB_KEY_Up);
      rig.remove();
      TEST_CHECK(!rig.page().hasKeys());
      rig.until([&] { return rig.edits("bed.rs") && rig.editor()->wrapped() != wrapped; });
      text.erase(0, 2);
      same(rig.saved("bed.rs"), text);
      TEST_CHECK(files.untouched());
      engine.delay(0, 0, 1);
    }
  }

  // Nor does the setting give the keys to anybody when it is changed in the file of the settings.
  void wrapsByTheSettingAlone(const LateEngine& /*engine*/) {
    const Garden files;
    files.write("bed.rs", kLongBed);
    if (!wrapsAll()) {
      files.set("workbench_incant_editor = true", "workbench_incant_editor = true\nworkbench_wrap_code = true");
    }
    Rig rig(files);
    rig.edit("bed.rs");
    TEST_CHECK(rig.editor()->wrapped());
    const auto changes = [&](bool on) {
      files.set(std::format("workbench_wrap_code = {}", !on), std::format("workbench_wrap_code = {}", on));
      rig.until([&] { return rig.editor()->wrapped() == on; });
      rig.frames();
      TEST_CHECK(!rig.page().hasKeys());
    };
    changes(false);
    rig.until([&] { return rig.edits("bed.rs"); });
    rig.context().dispatcher().setFocus(nullptr);
    changes(true);
    TEST_CHECK(!rig.page().editorFocused());
    rig.remove(2);
    rig.key(XKB_KEY_Return);
    rig.frames();
    TEST_CHECK(files.untouched() && files.read("bed.rs") == kLongBed);
  }
  // A script of the user's, which writes down the file it got.
  fs::path markingScript(const Garden& files) {
    const auto scripts = files.home / ".local/share/luciole/scripts";
    fs::create_directories(scripts);
    AppFiles::put(scripts / "mark", std::format("#!/bin/sh\nprintf %s \"$1\" > '{}'\n", files.opened().native()));
    for (const auto& path : {scripts.parent_path(), scripts, scripts / "mark"}) {
      fs::permissions(path, fs::perms::owner_all);
    }
    return scripts / "mark";
  }

  // The menu of the text and its Scripts submenu are opened by keys, and a script runs on the edited file.
  void runsAScriptFromTheMenu(const LateEngine& /*engine*/) {
    const Garden files;
    markingScript(files);
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_Menu);
    rig.until([&] { return rig.page().popup(); });
    rig.frames();
    TEST_CHECK(rig.highlight(i18n::tr("actions.scripts.label")));
    rig.key(XKB_KEY_Right);
    rig.frames(500ms);
    rig.key(XKB_KEY_Return);
    rig.until([&] { return fs::exists(files.opened()) && fs::file_size(files.opened()) > 0; });
    std::ifstream input(files.opened());
    const std::string got{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    same(got, (files.folder / "bed.rs").native());
  }

  // So do they for a file that is edited from the list of recent files, which has an address of its own there.
  void runsAScriptForARecentFile(const LateEngine& /*engine*/) {
    const Garden files;
    markingScript(files);
    Rig rig(files);
    DirectoryEntry recent{
        .id = 1,
        .place = Location::fromUri("recent:///r1"),
        .name = "bed.rs",
        .type = FileType::Regular,
        .size = kBed.size(),
        .modifiedSeconds = 0,
        .contentType = std::string("text/rust"),
    };
    recent.setShortcutTarget(Location::fromPath((files.folder / "bed.rs").native()));
    rig.context().browser().stop(); // whose own listing would replace this one
    rig.context().browser().model().applySnapshot({
        .generation = rig.model().snapshot().generation + 1,
        .location = Location::recent(),
        .status = DirectoryStatus::Ready,
        .entries = {recent},
        .error = {},
        .monitorError = {},
    });
    rig.frames(300ms);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_Menu);
    rig.until([&] { return rig.page().popup(); });
    rig.frames();
    TEST_CHECK(rig.highlight(i18n::tr("actions.scripts.label")));
    rig.key(XKB_KEY_Right);
    rig.frames(500ms);
    rig.key(XKB_KEY_Return);
    rig.until([&] { return fs::exists(files.opened()) && fs::file_size(files.opened()) > 0; });
    std::ifstream input(files.opened());
    const std::string got{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    same(got, (files.folder / "bed.rs").native());
  }

  // Scripts run on a file of the list: for one that is edited from a column ahead the row does nothing.
  void disablesScriptsForAFileTheListLacks(const LateEngine& /*engine*/) {
    const Garden files;
    markingScript(files);
    Rig rig(files);
    rig.editAhead();
    rig.key(XKB_KEY_Menu);
    rig.until([&] { return rig.page().popup(); });
    rig.frames();
    // The arrow keys pass over a row that is disabled.
    TEST_CHECK(!rig.highlight(i18n::tr("actions.scripts.label")));
    TEST_CHECK(rig.highlight(i18n::tr("editing.command.wrap")));
  }
  std::string numberedLines(std::string_view word) {
    std::string out;
    for (int i = 0; i < 300; ++i) {
      out += std::format("{} {}\n\n", word, i);
    }
    return out;
  }

  // A press in the view of changes, and on its buttons, leaves it the keys.
  void keepsTheKeysInTheChanges(const LateEngine& /*engine*/) {
    if (!haveGit()) {
      return;
    }
    const Garden files;
    const Repository repository(files.folder);
    files.write("long.txt", numberedLines("line"));
    repository.commit();
    files.write("long.txt", numberedLines("row"));
    Rig rig(files);
    rig.choose("long.txt");
    rig.until([&] { return rig.shownName() == "long.txt" && rig.slot()->changes().available; });
    rig.frames();
    rig.click(rig.slot()->showChangesButton());
    const auto view = [&] { return dynamic_cast<DiffView*>(rig.slot()->content()); };
    rig.until([&] { return view() != nullptr && view()->settled(); });
    rig.frames();
    const auto focused = [&] { return rig.context().dispatcher().focusedArea() == &view()->inputArea(); };
    TEST_CHECK(focused());
    const auto keys = [&](std::source_location caller = std::source_location::current()) {
      rig.frames();
      if (!focused()) {
        std::println("line {}: the view of changes lost the keys", caller.line());
        TEST_CHECK(false);
      }
      rig.key(XKB_KEY_Home);
      const auto top = view()->scrollY();
      rig.key(XKB_KEY_Down);
      rig.until([&] { return view()->scrollY() > top; }, caller);
      const auto line = view()->scrollY();
      rig.key(XKB_KEY_Page_Down);
      rig.until([&] { return view()->scrollY() > line; }, caller);
      rig.key(XKB_KEY_Home);
      rig.until([&] { return view()->scrollY() == top; }, caller);
      rig.key('a', kCtrl);
      rig.key(XKB_KEY_Escape); // which drops that selection, and would close a view that has none
      rig.frames();
      TEST_CHECK(view() != nullptr && focused());
    };
    const auto at = sceneRect(*view());
    rig.press(at.x + 40, at.y + 20);
    keys();
    rig.drag(at.x + 40, at.y + 20, at.x + 90, at.y + 60);
    rig.key(XKB_KEY_Escape); // the drag selected
    rig.frames();
    TEST_CHECK(view() != nullptr && focused());
    keys();
    rig.press(at.x + 40, at.y + 20, false, BTN_RIGHT);
    keys();
    for (const auto* const label : {"diff-view.bar.side-by-side", "diff-view.bar.ignore-blanks"}) {
      auto* const button = AppRig::button(rig.slot(), i18n::tr(label));
      TEST_CHECK(button != nullptr);
      rig.click(*button);
      rig.until([&] { return view()->settled(); });
      keys();
      const auto shown = sceneRect(*view());
      rig.press(shown.x + shown.width - 40, shown.y + 20);
      keys();
    }
    rig.key(XKB_KEY_Escape); // nothing is selected, so the text is shown again
    rig.until([&] { return view() == nullptr; });
    TEST_CHECK(rig.page().hasKeys());
  }

  // So does a press in a Markdown file as it reads.
  void keepsTheKeysInTheFormattedView(const LateEngine& /*engine*/) {
    const Garden files;
    files.write("notes.md", numberedLines("Paragraph"));
    Rig rig(files);
    rig.choose("notes.md");
    rig.until([&] { return rig.shownName() == "notes.md" && rig.bar().enableAvailable; });
    rig.frames();
    rig.click(rig.slot()->enableEditingButton());
    // The text and how it reads share the slot.
    const auto text = [&] { return AppRig::find<EngineEditorView>(rig.slot()); };
    rig.until([&] { return text() != nullptr && text()->settled() && rig.page().editorFocused(); });
    rig.frames();
    rig.click(rig.slot()->formattedButton());
    const auto view = [&] { return AppRig::find<MarkdownView>(rig.slot()); };
    rig.until([&] { return view() != nullptr && view()->settled(); });
    rig.frames();
    const auto at = sceneRect(*view());
    for (const bool dragged : {false, true}) {
      if (dragged) {
        rig.drag(at.x + 20, at.y + 20, at.x + 80, at.y + 60);
      } else {
        rig.press(at.x + 20, at.y + 20);
      }
      rig.frames();
      TEST_CHECK(rig.context().dispatcher().focusedArea() == &view()->inputArea() && rig.page().editorFocused());
      const auto top = view()->topLine();
      rig.key(XKB_KEY_Page_Down);
      rig.until([&] { return view()->topLine() > top; });
    }
    rig.key(XKB_KEY_Escape);
    rig.until([&] { return view() == nullptr; });
    rig.frames(); // the closed view goes
    TEST_CHECK(rig.page().editorFocused());
  }

  // While the editor waits for where a name is declared, Escape is for the menu that is open on the find bar.
  void escapeClosesTheMenuOfTheFindBar(const LateEngine& engine) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key('f', kCtrl);
    rig.until([&] { return AppRig::find<Input>(rig.slot()) != nullptr; });
    rig.frames();
    rig.context().dispatcher().setFocus(&rig.editor()->inputArea());
    rig.until([&] { return rig.edits("bed.rs"); });
    engine.delay(600, 600, 1);
    rig.key(XKB_KEY_F12);
    const auto field = sceneRect(*AppRig::find<Input>(rig.slot()));
    rig.press(field.x + 20, field.y + (field.height / 2), false, BTN_RIGHT);
    TEST_CHECK(rig.page().popup());
    rig.key(XKB_KEY_Escape);
    TEST_CHECK(rig.runs([&] { return !rig.page().popup(); }, 100ms));
    engine.delay(0, 0, 1);
    TEST_CHECK(files.untouched());
  }

  // Quitting shows the tab with unsaved edits to ask, and the next start still opens on the tab that was in front.
  void quitsFromTheTabItWasAskedIn(const LateEngine& /*engine*/) {
    const Garden files;
    files.set("show_sidebar = false", "show_sidebar = false\nrestore_last_window = true");
    {
      Rig rig(files);
      rig.edit("bed.rs");
      rig.type("x");
      rig.until([&] { return rig.bar().unsaved; });
      auto* const edited = &rig.page();
      rig.key(XKB_KEY_Escape);
      rig.key('t', kCtrl);
      rig.until([&] { return &rig.page() != edited; });
      rig.frames(200ms);
      rig.key('q', kCtrl);
      rig.until([&] { return rig.asks(); });
      TEST_CHECK(&rig.page() == edited);
      rig.answer("No");
      rig.frames(500ms);
      TEST_CHECK(!rig.app->running());
    }
    StateStore store(StateStore::pathFromEnvironment());
    TEST_CHECK(store.load() && store.state().windows.size() == 1);
    const auto& window = store.state().windows.front();
    TEST_CHECK(window.tabs.size() == 2);
    TEST_CHECK(window.activeTab == 1);
  }
} // namespace

int main(int argc, char** argv) {
  luciole::test::isolateGit();
  return runCases(
      argc, argv,
      {
          {"others", leavesTheMenusOfOthers},
          {"changes", keepsTheKeysInTheChanges},
          {"formatted", keepsTheKeysInTheFormattedView},
          {"scripts", runsAScriptFromTheMenu},
          {"scripts-recent", runsAScriptForARecentFile},
          {"scripts-ahead", disablesScriptsForAFileTheListLacks},
          {"windows", waitsForTheEditorsWindows},
          {"composing", endsOnlyTheComposing},
          {"buttons", keepsTheFocusOnAnyButton},
          {"commands", runsNoCommandOfTheList},
          {"covered", pressesWhatCoversTheList},
          {"control", givesAControlItsKeys},
          {"rows", keepsTheKeysOnRows},
          {"wrap", wrapsWithoutTakingTheKeys},
          {"wrap-setting", wrapsByTheSettingAlone},
          {"find-menu", escapeClosesTheMenuOfTheFindBar},
          {"quit-tab", quitsFromTheTabItWasAskedIn},
      }
  );
}
