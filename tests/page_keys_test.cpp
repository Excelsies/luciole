#include "config/text_places.h"
#include "cursor-shape-v1-client-protocol.h"
#include "garden_rig.h"
#include "incant/engine_path.h"
#include "late_engine.h"

#include <chrono>
#include <functional>
#include <print>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

// Who has the keys of a page, in the application itself. After the editor had them the file list gets none until the
// user goes there: by a press on it, by Tab, by Escape once nothing waits, or by opening another folder.
#define SAME(actual, expected)                                                                                         \
  if (const std::string is = (actual), wants = (expected); is != wants) {                                              \
    std::println("line {}: '{}', and not '{}'", __LINE__, is, wants);                                                  \
    TEST_CHECK(false);                                                                                                 \
  }
namespace {
  using namespace luciole;
  using namespace luciole::test;

  using Spoil = std::function<void(const Garden& files)>; // has a file be one that cannot be edited

  void tabStaysInTheText(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_Tab);
    rig.type("x");
    TEST_CHECK(rig.saved("bed.rs").ends_with("xwater();\n"));
    rig.until([&] { return rig.edits("bed.rs"); });
    TEST_CHECK(files.read("bed.rs") != "xwater();\n" && files.untouched());
  }

  // The press that answers the question is no way to the list, and what is typed goes on waiting for the file.
  void waitsThroughTheAnswer(const LateEngine& engine) {
    for (const char* const answer : {"Save", "No"}) {
      const Garden files;
      Rig rig(files);
      rig.edit("bed.rs");
      rig.type("x");
      rig.key(XKB_KEY_Left);
      rig.key(XKB_KEY_Right);
      rig.until([&] { return rig.edits("bed.rs") && rig.bar().unsaved; });
      // The name is another one now, so the caret goes to it with the text that is to be left.
      rig.key(XKB_KEY_BackSpace);
      rig.key(XKB_KEY_F12);
      rig.until([&] { return rig.asks(); });
      engine.delay(300, 300, 1);
      rig.answer(answer);
      rig.remove(2);
      rig.until([&] { return rig.edits("plant.rs"); });
      rig.remove();
      engine.delay(0, 0, 1);
      SAME(rig.saved("plant.rs"), "// here\npub fn er() {}\n");
      TEST_CHECK(files.read("bed.rs") == kBed && files.untouched());
    }
  }

  // Presses beside the list.
  void waitsThroughPresses(const LateEngine& engine) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    engine.delay(250, 250, 1);
    rig.key(XKB_KEY_F12);
    const auto pane = sceneRect(*rig.slot());
    rig.until([&] { return rig.page().root() != nullptr && rig.editor() == nullptr; });
    rig.press(pane.x + pane.width / 2, pane.y + pane.height / 2);
    rig.press(pane.x + pane.width / 2, pane.y + pane.height - 4);
    rig.remove(3);
    engine.delay(0, 0, 1);
    SAME(rig.saved("plant.rs"), "// here\npub fn er() {}\n");
    TEST_CHECK(files.untouched());
  }

  // A press on the list does go there, and what was typed for the other file goes to none.
  void goesToTheListByAPress(const LateEngine& engine) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    engine.delay(600, 600, 1);
    rig.key(XKB_KEY_F12);
    rig.until([&] { return rig.editor() == nullptr; });
    rig.type("lost");
    rig.choose("tools.txt");
    rig.frames();
    TEST_CHECK(files.untouched() && rig.bar().notice == kGivenUp);
    rig.remove();
    rig.until([&] { return files.trashed() == 1; });
    TEST_CHECK(!fs::exists(files.folder / "tools.txt") && files.read("plant.rs") == kPlant);
    engine.delay(0, 0, 1);
  }

  // A key that waits for the engine, and a press on another file: the text it was typed for still gets it, and the
  // question is asked.
  void asksAfterAPressOnAnotherFile(const LateEngine& engine) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key('a', kCtrl);
    rig.frames(200ms);
    engine.delay(600, 600, 1);
    rig.key('c', kCtrl);
    rig.type("x");
    rig.choose("tools.txt");
    TEST_CHECK(!rig.asks() && files.read("bed.rs") == kBed);
    rig.until([&] { return rig.asks() || rig.editor() == nullptr; });
    TEST_CHECK(rig.asks());
    engine.delay(0, 0, 1);
    rig.answer("Save");
    rig.until([&] { return !rig.page().popup() && files.read("bed.rs") == "x"; });
    TEST_CHECK(files.untouched());
  }

  void dropsWhatIsNobodys(const LateEngine& /*engine*/) {
    const Garden files;
    Nobodys rig(files);
    rig.pressAll();
    rig.frames(200ms);
    TEST_CHECK(files.untouched() && rig.cursorAt() == "tools.txt" && rig.folder() == "/garden");
    TEST_CHECK(!rig.page().popup() && rig.context().browser().searchQuery().empty() && !rig.cursorShown());
    // Escape leads to the list, and so does Tab. The list shows then that it has the keys.
    rig.key(XKB_KEY_Escape);
    rig.frames();
    TEST_CHECK(rig.page().hasKeys() && rig.cursorShown());
    rig.key(XKB_KEY_Up);
    TEST_CHECK(rig.cursorAt() == "shed" || rig.cursorAt() == "plant.rs");
    Nobodys other(files);
    other.key(XKB_KEY_Tab);
    TEST_CHECK(other.page().hasKeys());
    // A press beside the list does not.
    Nobodys third(files);
    const auto pane = sceneRect(*third.slot());
    third.press(pane.x + pane.width / 2, pane.y + pane.height - 4);
    third.remove();
    third.frames(200ms);
    TEST_CHECK(!third.page().hasKeys() && files.untouched());
  }

  // A folder that the user opens is one to work in, once it is there. Until then the keys are not for the one before.
  void goesToAFolderOfTheUser(const LateEngine& /*engine*/) {
    struct Way {
      const char* name;
      std::function<void(Nobodys&)> go;
      const char* folder;
    };
    const Way ways[]{
        {"up", [](Nobodys& rig) { rig.key(XKB_KEY_Up, kAlt); }, ""},
        {"home", [](Nobodys& rig) { rig.key(XKB_KEY_Home, kAlt); }, ""},
        {"forward", [](Nobodys& rig) { rig.key(XKB_KEY_Right, kAlt); }, "/garden/shed"},
        {"crumb",
         [](Nobodys& rig) {
           auto* const crumb = AppRig::button(rig.page().root()->parent(), "Home");
           TEST_CHECK(crumb != nullptr);
           rig.click(*crumb);
         },
         ""},
        {"location",
         [](Nobodys& rig) {
           rig.key('l', kCtrl);
           rig.type((rig.files.home / "garden/shed").native());
           rig.key(XKB_KEY_Return);
         },
         "/garden/shed"},
    };
    for (const auto& way : ways) {
      std::println("goes {}", way.name);
      const Garden files;
      Nobodys rig(files);
      if (way.name == std::string_view("forward")) {
        rig.key(XKB_KEY_Escape);
        rig.choose("shed");
        rig.key(XKB_KEY_Return);
        rig.until([&] { return rig.folder() == "/garden/shed"; });
        rig.key(XKB_KEY_Left, kAlt);
        rig.until([&] { return rig.folder() == "/garden" && rig.cursorAt() == "shed"; }); // where it was
        rig.frames();
        rig.choose("tools.txt");
        rig.until([&] { return rig.shownName() == "tools.txt" && rig.bar().enableAvailable; });
        rig.frames();
        rig.click(rig.slot()->enableEditingButton());
        rig.key(XKB_KEY_Escape);
        TEST_CHECK(!rig.page().hasKeys());
      }
      way.go(rig);
      rig.pressAll();
      TEST_CHECK(!rig.page().hasKeys());
      rig.until([&] { return rig.folder() == way.folder; });
      rig.until([&] { return rig.page().hasKeys(); });
      rig.frames(100ms);
      TEST_CHECK(files.untouched() && !rig.page().popup() && rig.folder() == way.folder);
      rig.key(XKB_KEY_Down);
      TEST_CHECK(!rig.cursorAt().empty());
    }
  }

  // A folder that is not there is shown as well, and so is the one that was opened already.
  void goesToAnyFolder(const LateEngine& /*engine*/) {
    const Garden files;
    files.write("../notes.txt", "one\n");
    Nobodys rig(files);
    rig.key('l', kCtrl);
    rig.type((rig.files.home / "nowhere").native());
    rig.key(XKB_KEY_Return);
    rig.until([&] { return rig.folder() == "/nowhere" && rig.page().hasKeys(); });
    rig.key(XKB_KEY_Home, kAlt);
    rig.until([&] { return rig.folder().empty() && rig.model().rows().size() == 2; });
    rig.frames(300ms);
    rig.choose("notes.txt");
    rig.until([&] { return rig.shownName() == "notes.txt" && rig.bar().enableAvailable; });
    rig.frames();
    rig.click(rig.slot()->enableEditingButton());
    rig.key(XKB_KEY_Escape);
    TEST_CHECK(!rig.page().hasKeys());
    rig.key(XKB_KEY_Home, kAlt); // which is shown already
    rig.until([&] { return rig.page().hasKeys(); });
  }

  // One that never comes, as of a drive that cannot be mounted: the keys lead to the list again.
  void goesOnWithoutTheFolder(const LateEngine& /*engine*/) {
    const Garden files;
    Nobodys rig(files);
    rig.context().opensFolder();
    rig.remove(2);
    rig.frames(200ms);
    TEST_CHECK(files.untouched() && !rig.page().hasKeys());
    rig.key(XKB_KEY_Escape);
    TEST_CHECK(rig.page().hasKeys());
  }

  // A folder opened over an unsaved text asks about it. The text outlives its view, which goes with the old folder.
  void asksBeforeAFolder(const LateEngine& /*engine*/) {
    for (const bool stopped : {false, true}) {
      const Garden files;
      Rig rig(files);
      rig.edit("bed.rs");
      rig.type("x");
      if (stopped) {
        killEngines();
      }
      rig.key(XKB_KEY_Up, kAlt);
      rig.remove(2);
      rig.until([&] { return rig.asks() && rig.folder().empty(); });
      rig.remove(2);
      rig.frames(200ms);
      TEST_CHECK(rig.asks() && files.untouched() && files.read("bed.rs") == kBed);
      if (!stopped) {
        rig.answer("Save");
        rig.until([&] { return !rig.page().popup(); });
        TEST_CHECK(files.untouched() && files.read("bed.rs") == "xwater();\n");
      }
    }
  }

  // Another tab, and this one again.
  void goesToATabOfTheUser(const LateEngine& /*engine*/) {
    const Garden files;
    Nobodys rig(files);
    auto& first = rig.page();
    rig.key('t', kCtrl);
    rig.until([&] { return &rig.page() != &first && rig.page().root() != nullptr && !rig.model().rows().empty(); });
    TEST_CHECK(rig.page().hasKeys() && !first.hasKeys());
    rig.key(XKB_KEY_Tab, kCtrl);
    rig.until([&] { return &rig.page() == &first; });
    rig.frames();
    TEST_CHECK(first.hasKeys());
    // To a text that had the keys, which has them again.
    rig.edit("bed.rs");
    rig.key(XKB_KEY_Tab, kCtrl);
    rig.until([&] { return &rig.page() != &first; });
    rig.key(XKB_KEY_Tab, kCtrl);
    rig.until([&] { return &rig.page() == &first && rig.edits("bed.rs"); });
    TEST_CHECK(!first.hasKeys());
    rig.type("x");
    TEST_CHECK(rig.saved("bed.rs") == "xwater();\n" && files.untouched());
  }

  // The editor goes to a file in another folder, which opens for that.
  void staysAwayFromAFolderOfTheEditor(const LateEngine& engine) {
    const Garden files;
    files.write("bed.rs", "soil();\n");
    files.write("shed/soil.rs", "pub fn soil() {}\n");
    Nobodys rig(files);
    rig.key(XKB_KEY_Escape);
    rig.edit("bed.rs");
    engine.delay(400, 400, 1);
    rig.key(XKB_KEY_F12);
    rig.until([&] { return rig.editor() == nullptr && !rig.page().popup(); });
    rig.key(XKB_KEY_Escape);
    rig.until([&] { return rig.folder() == "/garden/shed" && rig.cursorAt() == "soil.rs"; });
    rig.frames(100ms);
    TEST_CHECK(!rig.page().hasKeys());
    rig.pressAll();
    rig.frames(200ms);
    TEST_CHECK(files.untouched() && rig.cursorAt() == "soil.rs" && fs::exists(files.folder / "shed/soil.rs"));
    engine.delay(0, 0, 1);
  }

  // The user closes the editor.
  void closesOnPurpose(const LateEngine& engine) {
    const Garden files;
    Rig rig(files);
    const auto closes = [&](const std::function<void()>& close) {
      rig.edit("bed.rs");
      close();
      rig.until([&] { return rig.editor() == nullptr; });
      TEST_CHECK(rig.page().hasKeys());
    };
    closes([&] { rig.key(XKB_KEY_Escape); });
    closes([&] { rig.click(rig.slot()->stopEditingButton()); });
    closes([&] {
      rig.type("x");
      rig.until([&] { return rig.edits("bed.rs"); });
      rig.key(XKB_KEY_Escape);
      rig.until([&] { return rig.asks(); });
      rig.answer("No");
    });
    // What was typed after that is not for the list, and neither is what comes next.
    rig.edit("bed.rs");
    engine.delay(200, 200, 1);
    rig.key('o', kCtrl | KeyMod::Shift);
    rig.key(XKB_KEY_Escape); // the outline
    rig.key(XKB_KEY_Escape);
    rig.remove(3);
    rig.until([&] { return rig.editor() == nullptr; });
    rig.until([&] { return !rig.bar().notice.empty(); });
    SAME(rig.bar().notice, kGivenUp);
    rig.remove(3);
    rig.frames(200ms);
    SAME(rig.bar().notice, kGivenUp);
    TEST_CHECK(files.untouched() && !rig.page().hasKeys());
    engine.delay(0, 0, 1);
  }

  // What an input method makes of keys goes where the keys go.
  void takesTextsInTurn(const LateEngine& engine) {
    const Garden files;
    {
      Rig rig(files);
      rig.edit("bed.rs");
      engine.delay(200, 200, 1);
      rig.key(XKB_KEY_F12);
      rig.compose("a");
      rig.until([&] { return rig.editor() == nullptr && !rig.page().popup(); });
      rig.compose("\u00e9"); // now the list's client is the one that gets it
      rig.remove();
      engine.delay(0, 0, 1);
      SAME(rig.saved("plant.rs"), "// here\npub fn a\u00e9ater() {}\n");
      TEST_CHECK(files.untouched() && rig.context().browser().searchQuery().empty());
      files.write("plant.rs", kPlant);
    }
    // For the field of a window, and of a bar in the editor, and for a list.
    Rig rig(files);
    rig.edit("bed.rs");
    engine.delay(200, 200, 1);
    rig.type("w");
    rig.key(XKB_KEY_BackSpace);
    rig.key(XKB_KEY_F2);
    rig.compose("bath");
    rig.until([&] { return rig.context().activePopup().kind() == ActivePopup::Kind::RenameUses; });
    rig.until([&] {
      const auto* const name = AppRig::find<Input>(rig.context().activePopup().scene());
      return name != nullptr && name->value() == "bath";
    });
    rig.key(XKB_KEY_Escape);
    rig.until([&] { return !rig.page().popup(); });
    rig.key('o', kCtrl | KeyMod::Shift);
    rig.compose("q");
    rig.key('h', kCtrl);
    rig.compose("z");
    rig.until([&] { return rig.editor()->line().idle(); });
    rig.frames(1500ms);
    engine.delay(0, 0, 1);
    rig.key(XKB_KEY_Escape);
    SAME(rig.saved("bed.rs"), std::string(kBed));
    TEST_CHECK(files.untouched());
  }

  // Files that cannot be edited any more once the text before them was left: the bar says why, and that what was typed
  // is gone, and it says so until a key does something.
  void refusesOnceItIsShown(const LateEngine& engine) {
    // Permission bits do not stop the superuser, so the spoils that are only these are not for it.
    const bool locks = ::geteuid() != 0;
    const Spoil spoils[]{
        [](const Garden& files) { TEST_CHECK(::chmod((files.folder / "plant.rs").c_str(), 0444) == 0); },
        [](const Garden& files) { fs::create_hard_link(files.folder / "plant.rs", files.home / "other"); },
        [](const Garden& files) { fs::remove(files.folder / "plant.rs"); },
        [](const Garden& files) { TEST_CHECK(::chmod((files.folder / "plant.rs").c_str(), 0) == 0); },
        // Past the start, by which it is judged at first.
        [](const Garden& files) {
          files.write(
              "plant.rs", std::string(100'000, '\n') + "-----BEGIN PRIVATE KEY-----\nAAAA\n-----END PRIVATE KEY-----\n"
          );
        },
    };
    for (const auto& spoil : spoils) {
      const auto number = &spoil - spoils;
      if (!locks && (number == 0 || number == 3)) {
        continue;
      }
      std::println("refused later: {}", number);
      const Garden files;
      Rig rig(files);
      rig.edit("bed.rs");
      engine.delay(300, 300, 1);
      rig.key(XKB_KEY_F12);
      rig.until([&] { return rig.editor() == nullptr && !rig.page().popup(); });
      spoil(files);
      const auto left = files.names();
      rig.remove(3);
      engine.delay(0, 0, 1);
      const auto start = std::chrono::steady_clock::now();
      const auto told = [&] { return rig.bar().notice.contains("dropped"); };
      while (!told() && !rig.page().editorFocused() && std::chrono::steady_clock::now() - start < 20s) {
        rig.frames();
        rig.remove();
        rig.key(XKB_KEY_Return);
        rig.compose("y");
      }
      TEST_CHECK(told() && std::chrono::steady_clock::now() - start < EditorLine::kPatience + 2s);
      rig.pressAll();
      rig.frames(200ms);
      TEST_CHECK(told() && !rig.page().hasKeys() && !rig.cursorShown());
      TEST_CHECK(files.names() == left && files.trashed() == 0 && !fs::exists(files.opened()));
      TEST_CHECK(rig.context().browser().searchQuery().empty() && !rig.page().popup());
    }
  }

  // A window that is closed gets no more keys, though it is there until the main loop goes on.
  void leavesAWindowAtOnce(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_F12, KeyMod::Shift);
    rig.until([&] { return rig.context().activePopup().kind() == ActivePopup::Kind::Uses; });
    rig.frames(200ms);
    rig.key(XKB_KEY_Escape);
    rig.type("x");
    TEST_CHECK(!rig.page().popup());
    SAME(rig.saved("bed.rs"), "xwater();\n");
    TEST_CHECK(files.untouched());
  }

  // Keys whose turn comes when the user is somewhere else by then: at the list, or at a question that they did not see
  // when they typed.
  void dropsWhatComesLate(const LateEngine& engine) {
    const Garden files;
    {
      Rig rig(files);
      rig.edit("bed.rs");
      engine.delay(600, 600, 1);
      rig.type("x");
      rig.key('o', kCtrl | KeyMod::Shift);
      rig.key(XKB_KEY_Escape);
      rig.remove();
      rig.key(XKB_KEY_Return);
      rig.type("y");
      engine.delay(0, 0, 1);
      const auto list = sceneRect(*rig.list());
      rig.press(list.x + 60, list.y + list.height - 40); // below the last file
      TEST_CHECK(rig.page().hasKeys());
      rig.until([&] { return !rig.bar().notice.empty(); });
      rig.frames(500ms);
      TEST_CHECK(files.untouched() && !rig.page().popup() && rig.context().browser().searchQuery().empty());
    }
    Rig asked(files);
    asked.edit("bed.rs");
    engine.delay(300, 300, 1);
    asked.type("x");
    asked.key('o', kCtrl | KeyMod::Shift);
    asked.key(XKB_KEY_Escape);
    asked.key(XKB_KEY_Escape);
    asked.key('o', kCtrl | KeyMod::Shift);
    asked.key(XKB_KEY_Return); // its turn comes with the question there
    asked.until([&] { return asked.asks(); });
    asked.frames(800ms);
    TEST_CHECK(asked.asks() && files.read("bed.rs") == kBed);
    engine.delay(0, 0, 1);
  }

  // The file changes again while the user is asked about it: another question comes, which leads nowhere but where its
  // answer does.
  void staysThroughAnotherQuestion(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    const auto says = [&](std::string_view what) {
      auto* const scene = rig.asks() ? rig.context().activePopup().scene() : nullptr;
      return AppRig::find<Label>(scene, [&](const Label& each) { return each.text().contains(what); }) != nullptr;
    };
    const auto changes = [&](std::string_view text) {
      files.write("bed.rs", text);
      rig.until([&] { return says("once more") || rig.page().hasKeys(); });
      TEST_CHECK(!rig.page().hasKeys());
      rig.remove(2);
      rig.type("x");
      rig.frames(200ms);
      TEST_CHECK(says("once more") && !rig.page().hasKeys() && files.untouched());
    };
    // Whether a save may replace it.
    rig.edit("bed.rs");
    rig.type("x");
    files.write("bed.rs", "theirs();\n");
    rig.key('s', kCtrl);
    rig.until([&] { return says("Replacing it"); });
    changes("theirs again();\n");
    rig.key(XKB_KEY_Escape);
    rig.until([&] { return !rig.page().popup(); });
    rig.frames(200ms);
    rig.until([&] { return rig.edits("bed.rs"); });
    TEST_CHECK(!rig.page().hasKeys());
    // Whether to save before the editor closes, as the user asked.
    rig.key(XKB_KEY_Escape);
    rig.until([&] { return rig.asks(); });
    rig.answer("Save");
    rig.until([&] { return says("changed"); });
    changes("and theirs once more();\n");
    rig.answer("No");
    rig.until([&] { return rig.editor() == nullptr; });
    TEST_CHECK(rig.page().hasKeys() && files.untouched() && files.read("bed.rs") == "and theirs once more();\n");
  }

  // The question goes by itself, as the name leads to another file by then: nobody answered it, so it leads nowhere.
  void staysWhenTheQuestionGoes(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    rig.type("x");
    files.write("bed.rs", "theirs();\n");
    rig.key('s', kCtrl);
    rig.until([&] { return rig.asks(); });
    fs::remove(files.folder / "bed.rs");
    fs::create_symlink(files.folder / "plant.rs", files.folder / "bed.rs");
    rig.until([&] { return !rig.page().popup(); });
    TEST_CHECK(!rig.page().hasKeys());
    rig.remove(2);
    rig.type("y");
    rig.frames(300ms);
    TEST_CHECK(!rig.page().popup() && !rig.page().hasKeys());
    TEST_CHECK(files.untouched() && files.read("plant.rs") == kPlant);
  }

  // A press in a field of the window: what comes next is typed there, and not for the file on its way.
  void typesInAFieldPressed(const LateEngine& engine) {
    const Garden files;
    Rig rig(files);
    rig.key('f', kCtrl);
    rig.type("r");
    rig.until([&] { return rig.model().rows().size() == 2; });
    rig.frames(300ms);
    rig.edit("bed.rs");
    auto* const field =
        AppRig::find<Input>(rig.page().root()->parent(), [](const Input& each) { return each.value() == "r"; });
    TEST_CHECK(field != nullptr);
    engine.delay(600, 600, 1);
    rig.key(XKB_KEY_F12);
    rig.until([&] { return rig.editor() == nullptr; });
    rig.type("lost");
    rig.click(*field);
    SAME(rig.bar().notice, kGivenUp);
    rig.key(XKB_KEY_End);
    rig.type("s");
    rig.remove();
    SAME(field->value(), "rs");
    TEST_CHECK(files.untouched() && !rig.page().hasKeys() && !rig.page().editorFocused());
    // Down leads on from there, to what was found.
    rig.until([&] { return rig.context().browser().searchQuery() == "rs" && rig.model().rows().size() == 2; });
    rig.key(XKB_KEY_Down);
    TEST_CHECK(rig.page().hasKeys());
    engine.delay(0, 0, 1);
  }

  // The engine hangs, and one key waits for it.
  void givesASingleKeyUp(const LateEngine& engine) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    engine.delay(30'000, 30'000, 1);
    rig.type("x");
    rig.key('g', kCtrl);
    const auto start = std::chrono::steady_clock::now();
    rig.until([&] { return rig.bar().notice == kGivenUp; });
    TEST_CHECK(std::chrono::steady_clock::now() - start >= EditorLine::kPatience - 1s);
    engine.delay(0, 0, 1);
  }

  // Files that cannot be edited once the editor goes back to them.
  void staysWhenRefused(const char* what, const Spoil& spoil) {
    std::println("a file that {}", what);
    const Garden files;
    Rig rig(files);
    rig.jump();
    spoil(files);
    const auto left = files.names();
    rig.frames(300ms);
    rig.back();
    rig.remove(5);
    const auto refused = [&] { return !rig.bar().reason.empty() || rig.bar().notice.contains("dropped"); };
    rig.until(refused);
    TEST_CHECK(rig.bar().notice.contains("bed.rs ") && !rig.bar().notice.contains("This file")); // which is another one
    rig.remove(5);
    rig.key(XKB_KEY_Return);
    rig.type("y");
    rig.compose("z");
    rig.frames(200ms);
    TEST_CHECK(files.names() == left && files.trashed() == 0 && !fs::exists(files.opened()));
    // The text that was there still is, and has the keys.
    SAME(rig.saved("plant.rs"), "// here\npub fn \nyz() {}\n");
  }

  void staysWhereItCannotGo(const LateEngine& /*engine*/) {
    const auto bed = [](const Garden& files) { return files.folder / "bed.rs"; };
    // Permission bits do not stop the superuser.
    const bool locks = ::geteuid() != 0;
    if (locks) {
      staysWhenRefused("is read-only", [&](const Garden& files) {
        TEST_CHECK(::chmod(bed(files).c_str(), 0444) == 0);
      });
    }
    staysWhenRefused("has a second name", [&](const Garden& files) {
      fs::create_hard_link(bed(files), files.home / "other");
    });
    staysWhenRefused("is a link", [&](const Garden& files) {
      fs::rename(bed(files), files.home / "other");
      fs::create_symlink(files.home / "other", bed(files));
    });
    staysWhenRefused("is gone", [&](const Garden& files) { fs::remove(bed(files)); });
    if (locks) {
      staysWhenRefused("cannot be read", [&](const Garden& files) { TEST_CHECK(::chmod(bed(files).c_str(), 0) == 0); });
    }
    staysWhenRefused("has a key", [&](const Garden& files) {
      files.write("bed.rs", "-----BEGIN PRIVATE KEY-----\nAAAA\n-----END PRIVATE KEY-----\n");
    });
    staysWhenRefused("is no text", [&](const Garden& files) { files.write("bed.rs", std::string("\0\1\2\0wa", 6)); });
    staysWhenRefused("is too large", [&](const Garden& files) {
      files.write("bed.rs", "x\n");
      fs::resize_file(bed(files), std::uintmax_t{3} << 30U);
    });
  }

  // Counts the layouts of the window it is in.
  class LayoutProbe final : public Node {
  public:
    int layouts = 0;

  private:
    void doLayout(Renderer& /*renderer*/) override { ++layouts; }
  };

  // The pointer on a fold sign repaints the editor, and the page is not laid out for it.
  void repaintsAFoldSignWithoutALayout(const LateEngine& /*engine*/) {
    const Garden files;
    files.write("tree.rs", "fn tree() {\n    water();\n    water();\n}\n");
    Rig rig(files);
    rig.edit("tree.rs");
    auto* const probe =
        static_cast<LayoutProbe*>(rig.page().root()->parent()->addChild(std::make_unique<LayoutProbe>()));
    const auto at = sceneRect(*rig.editor());
    const auto first = rig.editor()->cellRect(0, 0);
    TEST_CHECK(first.has_value());
    const auto point = [&](float x) {
      auto* const surface = rig.page().boundSurface()->wlSurface();
      PointerEvent event{
          .type = PointerEvent::Type::Enter,
          .serial = 1000,
          .surface = surface,
          .sx = at.x + x,
          .sy = at.y + first->y + first->height / 2,
      };
      rig.app->pointer(event);
      event.type = PointerEvent::Type::Motion;
      rig.app->pointer(event);
      rig.frames(300ms);
    };
    const float text = first->x + first->width * 4;
    const std::function<bool()> onSign = [&] {
      return rig.editor()->inputArea().cursorShape() == WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
    };
    // The sign is left of the text's margin, which is as wide as the style has it.
    float sign = first->x;
    for (int step = 0; step < 8 && !onSign(); ++step) {
      sign -= first->width * 0.5F;
      point(sign);
    }
    TEST_CHECK(onSign());
    point(text);
    TEST_CHECK(!onSign());
    rig.frames(300ms);
    TEST_CHECK(rig.page().editorFocused() && rig.editor()->blinking());
    // The probe does see a layout of the window.
    const auto before = probe->layouts;
    rig.page().boundSurface()->requestLayout();
    rig.frames();
    TEST_CHECK(probe->layouts > before);
    const auto laidOut = probe->layouts;
    // The caret blinks on and off, which only repaints.
    rig.frames(1500ms);
    TEST_CHECK(rig.editor()->blinking() && probe->layouts == laidOut);
    point(sign);
    TEST_CHECK(onSign() && probe->layouts == laidOut);
  }
} // namespace

int main(int argc, char** argv) {
  if (!incant::findEngine(incant::EnginePlaces::fromProcess())) {
    std::println("skipped, as there is no text engine");
    return 77;
  }
  const LateEngine engine;
  const std::pair<std::string_view, void (*)(const LateEngine&)> tests[]{
      {"tab", tabStaysInTheText},
      {"answer", waitsThroughTheAnswer},
      {"presses", waitsThroughPresses},
      {"list", goesToTheListByAPress},
      {"leaves-with-keys", asksAfterAPressOnAnotherFile},
      {"refused", staysWhereItCannotGo},
      {"refused-later", refusesOnceItIsShown},
      {"nobody", dropsWhatIsNobodys},
      {"folder", goesToAFolderOfTheUser},
      {"any-folder", goesToAnyFolder},
      {"no-folder", goesOnWithoutTheFolder},
      {"asks-first", asksBeforeAFolder},
      {"tabs", goesToATabOfTheUser},
      {"other-folder", staysAwayFromAFolderOfTheEditor},
      {"close", closesOnPurpose},
      {"texts", takesTextsInTurn},
      {"window", leavesAWindowAtOnce},
      {"late", dropsWhatComesLate},
      {"question", staysThroughAnotherQuestion},
      {"withdrawn", staysWhenTheQuestionGoes},
      {"field", typesInAFieldPressed},
      {"hangs", givesASingleKeyUp},
      {"fold-sign", repaintsAFoldSignWithoutALayout},
  };
  for (const auto& [name, test] : tests) {
    if (argc < 2 || name == argv[1]) {
      std::println("{}", name);
      test(engine);
    }
  }
  return 0;
}
