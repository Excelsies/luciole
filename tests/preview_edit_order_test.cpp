#include "app/close_gate.h"
#include "app/page/preview_edit_engine.h"
#include "app/page/uses_dialog.h"
#include "config/text_places.h"
#include "incant/engine_path.h"
#include "late_engine.h"
#include "preview_edit_rig.h"
#include "ui/controls/engine_editor_view.h"

#include <csignal>
#include <string>
#include <thread>

// What is typed while the editor is not ready for it: another file on its way, one that opens where it was left, a
// question, a dialog, and an engine that ends. None of it reaches the file list.
namespace {
  using namespace luciole;
  using namespace luciole::test::edit;

  constexpr auto kCtrl = KeyMod::Ctrl;

  EngineEditorView* view(const Rig& rig) { return dynamic_cast<EngineEditorView*>(rig.slot().content()); }

  struct EngineRig : Rig {
    EngineRig(const Files& files, ::test::SceneCapture& capture) : Rig(files, capture, files.folder) {
      editor->setUsesEngine(true);
    }
    bool settled() const { return view(*this) != nullptr && view(*this)->settled(); }
    void settle(std::source_location caller = std::source_location::current()) {
      frames([this] { return settled(); }, caller);
    }
    void open(std::string_view name) {
      visit(name);
      click(slot().enableEditingButton());
    }
    void edit(std::string_view name, std::source_location caller = std::source_location::current()) {
      open(name);
      settle(caller);
    }
    // The list shows the file the editor asked for, which then opens by itself.
    void show(std::string_view name) {
      select(name);
      frame();
      skew += WorkbenchPreview::kDwell;
    }
    // What is edited, once all that was typed is done, by a save.
    std::string content() {
      settle();
      idle(); // what an answer leads to, such as the next key
      settle();
      saveKeys();
      return files.read(fs::path(*editor->file()->nativePath()).filename());
    }
    static void until(const std::function<bool()>& done) {
      for (int i = 0; i < 20'000 && !done(); ++i) {
        pump();
        std::this_thread::sleep_for(std::chrono::microseconds(500));
      }
      TEST_CHECK(done());
    }
    std::uint32_t caret() const { return view(*this)->caretPosition().value(); }
    void remove() { key(XKB_KEY_Delete); }
  };

  Location at(const Files& files, std::string_view name) { return Location::fromPath((files.folder / name).native()); }

  const std::string kGivenUp = "The editor was busy, so what was typed last was dropped.";

  // The declaration is in another file, which the search finds after a while.
  void waitsForAnotherFile(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    const Files files;
    files.write("a.rs", "fn main() { away(); }\n");
    files.write("b.rs", "// here\npub fn away() {}\n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    rig.editor->goTo(at(files, "a.rs"), 13);
    rig.settle();
    engine.delay(20, 60, 1);
    rig.key(XKB_KEY_F12);
    rig.remove(); // before it is known that this file does not declare it
    rig.frames([&] { return rig.uses.has_value(); });
    TEST_CHECK(rig.uses->places.of == incant::PlacesOf::Declarations && rig.uses->turn);
    // The dialog is open and searches. It can be ended, and what it has be chosen once there is something.
    rig.popup = true;
    const auto keeps = [&](std::uint32_t sym) { return rig.editor->keeps({.sym = sym, .pressed = true}, true); };
    TEST_CHECK(keeps(XKB_KEY_Down)); // for the text, as the keys after it
    rig.type("x");
    TEST_CHECK(rig.popupKeys.empty());
    rig.popup = false;
    const auto choose = rig.uses->choose;
    rig.uses->turn.reset();
    choose({.file = at(files, "b.rs"), .position = 15, .line = 1, .name = "away"});
    rig.uses.reset();
    rig.type("y"); // while the first file closes and the list goes to the second one
    rig.frames([&] { return rig.opens.size() == 1; });
    rig.remove();
    rig.show("b.rs");
    rig.type("z");
    rig.frames([&] { return rig.editor->file() == at(files, "b.rs"); });
    rig.remove();
    // Delete, Down to the last line and the letters there, with Delete between them doing nothing at the end.
    TEST_CHECK(rig.content() == "// here\npub fn way() {}\nxyz" && files.read("a.rs") == "fn main() { away(); }\n");
    TEST_CHECK(rig.listKeys.empty() && rig.popupKeys.empty() && rig.bar().notice.empty());
    engine.delay(0, 0, 1);
  }

  // The bar has said it for long enough, and then a key comes.
  void isRead(EngineRig& rig) {
    std::this_thread::sleep_for(std::chrono::seconds(3));
    rig.editor->heard();
    TEST_CHECK(rig.bar().notice.empty());
  }

  // The keys a dialog that looks for a declaration gets at once.
  void letsTheSearchBeEnded(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.rs", "fn main() { away(); }\n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    rig.editor->goTo(at(files, "a.rs"), 13);
    rig.settle();
    rig.key(XKB_KEY_F12);
    rig.frames([&] { return rig.uses.has_value(); });
    const auto keeps = [&](std::uint32_t sym) { return rig.editor->keeps({.sym = sym, .pressed = true}, true); };
    TEST_CHECK(!keeps(XKB_KEY_Escape));
    rig.uses->listed();
    TEST_CHECK(!keeps(XKB_KEY_Down) && !keeps(XKB_KEY_Return) && !keeps(XKB_KEY_Shift_L));
    TEST_CHECK(keeps('x') && keeps(XKB_KEY_Return)); // in the order they are typed
    // A change on disk waits as well, and is taken over in any case.
    files.write("a.rs", "fn main() { away(); } // theirs\n");
    rig.frames([&] { return rig.editor->reloading(); });
    rig.idle();
    TEST_CHECK(rig.editor->reloading());
    // Closed before it was known where to go, as UsesDialog does: what was typed for that place is not for this one.
    rig.uses->turn->giveUp();
    rig.uses.reset();
    rig.idle();
    rig.frames([&] { return !rig.editor->reloading(); });
    TEST_CHECK(rig.bar().notice == kGivenUp && !rig.editor->unsaved() && rig.listKeys.empty());
    rig.type("k");
    TEST_CHECK(rig.bar().notice == kGivenUp); // not only until the next key
    isRead(rig);
    rig.settle();
    TEST_CHECK(rig.content() == "fn main() { akway(); } // theirs\n");
    // Before there is something to choose the arrows wait as well, also when the dialog has the keyboard to itself.
    rig.key(XKB_KEY_F12);
    rig.frames([&] { return rig.uses.has_value(); });
    rig.dispatcher.setFocus(rig.listFocus);
    TEST_CHECK(keeps(XKB_KEY_Down));
    rig.uses->turn->giveUp();
    rig.uses.reset();
    TEST_CHECK(!keeps(XKB_KEY_Down));
  }

  // The window that searches is closed: what was typed for the place it was to find goes nowhere.
  void endsWithTheSearch() {
    const Files files;
    files.write("a.rs", "fn main() { away(); }\n");
    const auto program = incant::findEngine(incant::EnginePlaces::fromProcess()).value();
    EditorLine line;
    std::size_t dropped = 0;
    line.onGivenUp = [&](std::size_t count) { dropped += count; };
    std::optional<UsesDialog> dialog(
        std::in_place, at(files, "a.rs"),
        incant::Places{.of = incant::PlacesOf::Declarations, .name = "away", .places = {}}, program,
        UsesDialog::Hooks{.close = [] {}, .changed = [] {}, .chosen = [](const TextTarget&) {}}, line.turn()
    );
    TEST_CHECK(line.keeps({.sym = 'a', .utf32 = 'a', .pressed = true}) && dropped == 0);
    dialog.reset();
    TEST_CHECK(dropped == 1 && line.idle());
  }

  // The question about unsaved changes gets its keys, and nothing typed before it was there. That was for the other
  // file, so staying with this one drops it.
  void asksFirst(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.rs", "one\n");
    files.write("b.rs", "two\n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    rig.type("X");
    rig.settle();
    rig.mayAsk = false;
    rig.editor->goTo(at(files, "b.rs"), 0);
    rig.type("Y");
    rig.mayAsk = true;
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(!rig.editor->keeps({.sym = XKB_KEY_Return, .pressed = true}, true));
    std::exchange(rig.question, std::nullopt)->closed();
    rig.settle();
    rig.idle();
    TEST_CHECK(rig.bar().notice.starts_with(kGivenUp));
    TEST_CHECK(rig.content() == "Xone\n" && rig.listKeys.empty() && rig.opens.empty());
  }

  // The file does not come: what was typed for it is dropped, and so is what comes after that, until the user goes to
  // the list.
  void givesUp(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.rs", "one\n");
    files.write("b.rs", "two\n");
    EngineRig rig(files, capture);
    const auto nobodys = [&](std::uint32_t sym) { return !rig.key(sym, 0, sym) && rig.listKeys.empty(); };
    const auto lists = [&](std::uint32_t sym) {
      return !rig.key(sym, 0, sym) && std::exchange(rig.listKeys, {}) == std::string(1, static_cast<char>(sym));
    };
    // By the user, who went to the list.
    rig.edit("a.rs");
    rig.editor->goTo(at(files, "b.rs"), 0);
    rig.frames([&] { return !rig.opens.empty(); });
    rig.remove();
    rig.editor->stay();
    rig.idle();
    TEST_CHECK(rig.bar().notice == kGivenUp && rig.listKeys.empty() && !rig.editor->file());
    TEST_CHECK(nobodys('a') && rig.bar().notice == kGivenUp); // for the page to say
    rig.keys.goToPage();
    TEST_CHECK(lists('a') && rig.bar().notice == kGivenUp);
    isRead(rig);
    // Because it cannot be edited, which is known before the text is left: it stays, and has the keys that follow.
    const auto opened = [&] {
      rig.opens.clear();
      rig.editor->goTo(at(files, "b.rs"), 0);
      rig.remove();
    };
    const auto link = [&] {
      fs::remove(files.folder / "b.rs");
      fs::create_symlink(files.folder / "a.rs", files.folder / "b.rs");
      rig.idle();
    };
    rig.edit("a.rs");
    link();
    opened();
    rig.frames([&] { return !rig.bar().notice.empty(); });
    TEST_CHECK(rig.key(XKB_KEY_Left)); // which takes no sentence away that nobody had the time to read
    TEST_CHECK(
        rig.bar().notice
        == "b.rs is a link: open its target to edit it. What was typed after it was dropped. You are still in a.rs."
    );
    TEST_CHECK(rig.opens.empty() && rig.editor->textFocused() && rig.content() == "one\n");
    std::this_thread::sleep_for(std::chrono::seconds(3));
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice.empty()); // until the next key
    // Because it cannot be edited any more once it is shown.
    fs::remove(files.folder / "b.rs");
    files.write("b.rs", "two\n");
    opened();
    rig.frames([&] { return !rig.opens.empty(); });
    link();
    rig.show("b.rs");
    rig.frames([&] { return !rig.bar().reason.empty(); });
    rig.idle();
    TEST_CHECK(!rig.editor->file() && rig.listKeys.empty() && !rig.bar().enableAvailable);
    TEST_CHECK(nobodys('b'));
    rig.keys.goToPage();
    TEST_CHECK(lists('b'));
    // Or shows nothing that could be, and has no bar but for this.
    files.write("c.bin", "text\n");
    rig.idle();
    rig.edit("a.rs");
    isRead(rig);
    rig.opens.clear();
    rig.editor->goTo(at(files, "c.bin"), 0);
    rig.frames([&] { return !rig.opens.empty(); });
    rig.remove();
    files.write("c.bin", std::string("\0\1\2\0", 4));
    rig.idle();
    rig.show("c.bin");
    rig.frames([&] { return !rig.bar().shown; });
    rig.editor->stay();
    rig.frames([&] { return rig.bar().shown; });
    TEST_CHECK(rig.bar().notice == kGivenUp && !rig.bar().enableAvailable && rig.listKeys.empty());
    isRead(rig);
    // By Escape, as long as nothing is typed for it: the file is shown then, and not edited.
    fs::remove(files.folder / "b.rs");
    files.write("b.rs", "two\n");
    rig.frames([&] { // the list hears that it is no link any more
      const auto row = rig.row("b.rs");
      return row && !rig.browser.model().entry(*row)->symlink;
    });
    rig.idle();
    rig.edit("a.rs");
    rig.opens.clear();
    rig.editor->goTo(at(files, "b.rs"), 0);
    rig.frames([&] { return !rig.opens.empty(); });
    TEST_CHECK(rig.key(XKB_KEY_Escape) && rig.listKeys.empty());
    TEST_CHECK(nobodys('q')); // nothing waits any more, but the list is not where the keys were
    rig.show("b.rs");
    rig.frames([&] { return rig.offered(); });
    rig.idle();
    TEST_CHECK(!rig.editor->file() && rig.bar().enableAvailable && rig.bar().notice.empty());
    rig.click(rig.slot().enableEditingButton());
    TEST_CHECK(rig.key(XKB_KEY_Escape));
    rig.idle();
    TEST_CHECK(!rig.editor->file() && rig.bar().enableAvailable && nobodys('r'));
    // Or before the text is left, which stays then.
    rig.edit("a.rs");
    rig.opens.clear();
    rig.editor->goTo(at(files, "b.rs"), 0);
    TEST_CHECK(rig.editor->keeps({.sym = XKB_KEY_Escape, .pressed = true}, false));
    rig.idle();
    rig.type("X");
    TEST_CHECK(rig.opens.empty() && rig.content() == "Xone\n");
    // Not by Escape once something was typed: that stands in the line, and closes the other file when it is there.
    opened();
    rig.frames([&] { return !rig.opens.empty(); });
    TEST_CHECK(rig.key(XKB_KEY_Escape) && rig.bar().notice.empty());
    rig.show("b.rs");
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.editor->file() == at(files, "b.rs") && rig.listKeys.empty());
    const auto asked = *std::exchange(rig.question, std::nullopt);
    asked.no();
    asked.closed();
    rig.idle();
    rig.edit("a.rs");
    const auto losesAKey = [&] {
      rig.editor->goTo(at(files, "b.rs"), 0);
      TEST_CHECK(rig.editor->keeps({.sym = XKB_KEY_Delete, .pressed = true}, false));
      rig.editor->stay();
    };
    // The next command leads nowhere before anybody could read that: the bar says both.
    rig.opens.clear();
    losesAKey();
    TEST_CHECK(rig.bar().notice == kGivenUp);
    link();
    rig.editor->goTo(at(files, "b.rs"), 0);
    rig.frames([&] { return rig.bar().notice != kGivenUp; });
    TEST_CHECK(
        rig.bar().notice
        == "b.rs is a link: open its target to edit it. The editor was busy, so what was typed last was dropped. "
           "You are still in a.rs."
    );
    // With another file it is only told of what was lost, and not where the user was.
    rig.key(XKB_KEY_Escape);
    rig.idle();
    rig.edit("a.rs");
    TEST_CHECK(!rig.bar().notice.contains("still in"));
    isRead(rig);
    // What was lost before is not told of again with a file that the user opens later.
    fs::remove(files.folder / "b.rs");
    files.write("b.rs", "two\n");
    rig.idle();
    losesAKey();
    std::this_thread::sleep_for(std::chrono::seconds(3));
    TEST_CHECK(rig.bar().notice == kGivenUp);
    rig.editor->goTo(at(files, "b.rs"), 0);
    rig.frames([&] { return !rig.opens.empty(); });
    rig.show("b.rs");
    rig.frames([&] { return rig.editor->file() == at(files, "b.rs"); });
    TEST_CHECK(rig.bar().notice.empty());
    rig.key(XKB_KEY_Escape);
    rig.idle();
    rig.edit("a.rs");
    // Because nothing ever shows it.
    const auto start = std::chrono::steady_clock::now();
    opened();
    while (rig.bar().notice.empty() && std::chrono::steady_clock::now() - start < EditorLine::kPatience * 2) {
      rig.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(rig.bar().notice == kGivenUp && rig.listKeys.empty());
    TEST_CHECK(std::chrono::steady_clock::now() - start >= EditorLine::kPatience);
    TEST_CHECK(nobodys('c') && rig.bar().notice == kGivenUp);
    // Also when nothing was typed until then: what comes after that has nothing to wait for.
    rig.edit("a.rs");
    rig.opens.clear();
    rig.editor->goTo(at(files, "b.rs"), 0);
    rig.frames([&] { return !rig.opens.empty(); });
    std::this_thread::sleep_for(EditorLine::kPatience);
    TEST_CHECK(!rig.editor->keeps({.sym = XKB_KEY_Delete, .pressed = true}, false));
  }

  // Why the file is not edited is known, so nothing goes on waiting for it: long before the time is over.
  void givesUpAtOnce(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.rs", "one\n");
    const std::string key = "-----BEGIN PRIVATE KEY-----\nAAAA\n-----END PRIVATE KEY-----\n";
    // Its start tells, or all of it.
    for (const auto& now : {key, std::string(100'000, '\n') + key}) {
      files.write("b.rs", "two\n");
      EngineRig rig(files, capture);
      rig.edit("a.rs");
      rig.editor->goTo(at(files, "b.rs"), 0);
      rig.frames([&] { return !rig.opens.empty(); });
      const auto start = std::chrono::steady_clock::now();
      rig.remove();
      files.write("b.rs", now);
      rig.idle();
      rig.show("b.rs");
      rig.frames([&] { return !rig.bar().notice.empty(); });
      TEST_CHECK(rig.bar().notice.ends_with(kGivenUp) && !rig.editor->file() && rig.listKeys.empty());
      TEST_CHECK(std::chrono::steady_clock::now() - start < EditorLine::kPatience);
    }
    // Another file was chosen while this one is read.
    files.write("b.rs", "two\n");
    EngineRig rig(files, capture);
    rig.visit("a.rs");
    const auto& rows = rig.listModel().rows();
    const auto other = std::ranges::find_if(rows, [&](auto id) { return rig.listModel().entry(id)->name == "b.rs"; });
    rig.slot().onEnableEditing();
    TEST_CHECK(rig.editor->keeps({.sym = XKB_KEY_Delete, .pressed = true}, false) && rig.bar().notice.empty());
    rig.editor->offer(rig.listModel().entry(*other));
    TEST_CHECK(rig.bar().notice == kGivenUp && !rig.editor->file() && rig.listKeys.empty());
  }

  // Enable Editing takes the keyboard before the file is there.
  void waitsForTheEditor(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    const Files files;
    files.write("a.rs", "one\n");
    EngineRig rig(files, capture);
    engine.delay(40, 60, 1);
    rig.open("a.rs");
    rig.remove();
    rig.type("ab");
    TEST_CHECK(rig.content() == "abne\n" && rig.listKeys.empty());
    engine.delay(0, 0, 1);
  }

  // A file that opens where it was left.
  void waitsForThePlace(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    const Files files;
    files.write("a.txt", "one\ntwo\nthree\n");
    TextPlaceService places(files.temp.path() / "places.toml");
    places.setEnabled(true);
    EngineRig::until([&] { return !places.busy(); });
    const auto open = [&](EngineRig& rig, TextPlace place) {
      places.leave(at(files, "a.txt"), place);
      rig.editor->setPlaces(&places);
      engine.delay(40, 60, 1);
      rig.open("a.txt");
      rig.frames([&] { return view(rig) != nullptr; });
    };
    const auto end = [&](EngineRig& rig) {
      const auto content = rig.content();
      engine.delay(0, 0, 1);
      files.write("a.txt", "one\ntwo\nthree\n");
      return content;
    };
    {
      EngineRig rig(files, capture);
      open(rig, {.line = 1, .column = 1});
      rig.type("X");
      TEST_CHECK(end(rig) == "one\ntXwo\nthree\n");
    }
    { // What is pressed comes after it, and stays.
      EngineRig rig(files, capture);
      open(rig, {.line = 1, .column = 1});
      rig.key(XKB_KEY_End, kCtrl);
      rig.type("X");
      TEST_CHECK(end(rig) == "one\ntwo\nthree\nX");
    }
    { // Past the end of the text, which takes two answers.
      EngineRig rig(files, capture);
      open(rig, {.line = 9, .column = 1});
      rig.type("X");
      TEST_CHECK(end(rig) == "one\ntwo\nthree\nX");
    }
    { // Another place is asked for meanwhile: that one counts.
      EngineRig rig(files, capture);
      open(rig, {.line = 2, .column = 1});
      rig.editor->goTo(at(files, "a.txt"), 0);
      TEST_CHECK(end(rig) == "one\ntwo\nthree\n" && rig.caret() == 0);
    }
    EngineRig::until([&] { return !places.busy(); });
  }

  // A place in a file that is not the one that was searched any more is gone to by its name.
  void goesByName(::test::SceneCapture& capture) {
    const Files files;
    const std::string first = "fn main() { away(); }\nfn other() { away(); }\n";
    const std::string second = "pub fn away() {}\n";
    files.write("a.rs", first);
    files.write("b.rs", second);
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    const auto identity = readEngineFile(at(files, "b.rs"), CancelToken{}).value().identity;
    const TextTarget target{.file = at(files, "b.rs"), .position = 7, .line = 0, .name = "away", .identity = identity};
    const auto choose = [&] {
      rig.editor->goTo(at(files, "a.rs"), 13);
      rig.settle();
      rig.key(XKB_KEY_F12);
      rig.frames([&] { return rig.uses.has_value(); });
      auto uses = *std::exchange(rig.uses, std::nullopt);
      uses.turn.reset();
      return uses.choose;
    };
    choose()(target);
    rig.show("b.rs");
    rig.settle();
    TEST_CHECK(rig.caret() == 7);
    rig.key(XKB_KEY_Escape);
    rig.idle();

    const auto open = [&](std::string_view now) {
      files.write("b.rs", now);
      rig.edit("a.rs");
      choose()(target);
      rig.show("b.rs");
      rig.settle();
      rig.idle();
      rig.settle();
      const auto caret = rig.caret();
      const auto notice = rig.bar().notice;
      rig.key(XKB_KEY_Escape);
      rig.idle();
      return std::pair(caret, notice);
    };
    TEST_CHECK(open("// new\npub fn away() { away(); }\nfn b() { away(); }\n") == std::pair(14U, std::string()));
    TEST_CHECK(open("pub fn other() {}\n") == std::pair(0U, std::string("away is no longer in this file.")));

    // The edited file itself, taken over again while the list was open.
    rig.edit("a.rs");
    const auto go = choose();
    files.write("a.rs", "// new\n" + first);
    rig.frames([&] { return rig.settled() && view(rig)->lineCount() == 4; });
    go({.file = at(files, "a.rs"), .position = 36, .line = 1, .name = "away"});
    rig.settle();
    TEST_CHECK(rig.caret() == 7 + 12); // in line 1 now
  }

  // The engine ends while something is typed for later.
  void outlivesTheEngine(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    const Files files;
    files.write("a.rs", "fn main() { away(); }\n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    engine.delay(2000, 2000, 1); // so that it is over before the first answer
    rig.key(XKB_KEY_F12);
    rig.remove();
    rig.type("ab");
    const auto running = incant::Engine::shared(incant::findEngine(incant::EnginePlaces::fromProcess()).value());
    TEST_CHECK(::kill((*running)->pid(), SIGKILL) == 0);
    rig.frames([&] { return !rig.bar().notice.empty(); });
    rig.idle();
    TEST_CHECK(rig.listKeys.empty() && rig.editor->textFocused());
    TEST_CHECK(rig.bar().notice.starts_with("The text engine stopped."));
    engine.delay(0, 0, 1);
  }

  // A save is of the text as it is after what was typed before, so it waits for no answer. A file that changed on disk
  // is another text, and what is typed from then on is for that one, and counts as not saved while it waits.
  void savesAtOnce(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    const Files files;
    files.write("a.rs", "one\n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    rig.settle();
    engine.delay(600, 600, 1);
    rig.type("x");
    TEST_CHECK(rig.key('s', kCtrl) && rig.editor->saving());
    engine.delay(0, 0, 1);
    rig.frames([&] { return !rig.editor->saving(); });
    TEST_CHECK(files.read("a.rs") == "xone\n");
    rig.settle();
    rig.idle();
    engine.delay(600, 600, 1);
    files.write("a.rs", "changed\n");
    rig.frames([&] { return !view(rig)->line().idle(); });
    rig.type("y");
    TEST_CHECK(rig.editor->unsaved() && !rig.editor->gate().dirty());
    engine.delay(0, 0, 1);
    rig.frames([&] { return rig.editor->gate().dirty(); });
    rig.settle();
    TEST_CHECK(rig.content() == "cyhanged\n" && rig.bar().notice.empty());
  }

  // A second renaming while one runs is told, not left out.
  void saysThatARenamingRuns(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    const Files files;
    files.write("a.rs", "fn own() { own(); }\n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    rig.editor->goTo(at(files, "a.rs"), 4);
    rig.settle();
    rig.key(XKB_KEY_F2);
    rig.popup = true;
    rig.type("new"); // for the dialog, before it is there
    rig.frames([&] { return rig.renaming.has_value(); });
    rig.idle();
    TEST_CHECK(rig.popupKeys == "new" && !rig.editor->unsaved());
    rig.popup = false;
    auto asked = *std::exchange(rig.renaming, std::nullopt);
    const auto other = files.write("other.rs", "fn own() {}\n");
    const auto read = luciole::readUserFile(Location::fromPath(other.native()), 0, CancelToken{});
    engine.delay(600, 600, 1); // each of its answers, of which another file takes several
    asked.start(
        "own",
        {.to = "new",
         .own = {3, 11},
         .root = files.folder,
         .files = {{.name = "other.rs", .identity = read.value().identity, .starts = {3}}}},
        {}
    );
    TEST_CHECK(rig.editor->renaming());
    TEST_CHECK(rig.key(XKB_KEY_F2));
    rig.type("go");
    rig.frames([&] { return !rig.bar().notice.empty(); });
    TEST_CHECK(rig.bar().notice.starts_with(
        "The renaming before this one still runs. What was typed after it was dropped. You are still in"
    ));
    TEST_CHECK(rig.editor->renaming());
    engine.delay(0, 0, 1);
    rig.frames([&] { return !rig.editor->renaming(); });
    TEST_CHECK(files.read("other.rs") == "fn new() {}\n");
    // What is typed for the window that does not open is dropped, not typed into the text.
    rig.key(XKB_KEY_End, kCtrl);
    rig.settle();
    engine.delay(600, 600, 1);
    rig.key(XKB_KEY_F2);
    rig.type("go");
    rig.frames([&] { return rig.bar().notice.starts_with("There is no name"); });
    engine.delay(0, 0, 1);
    TEST_CHECK(rig.bar().notice.starts_with(
        "There is no name at the caret. What was typed after it was dropped. You are still in"
    ));
    // A renaming of another file than the one that is edited now is not begun.
    files.write("b.rs", "fn own() {}\n");
    rig.settle();
    TEST_CHECK(rig.content() == "fn new() { new(); }\n");
    bool ended = false;
    asked.start("new", {.to = "own", .own = {3}, .root = files.folder, .files = {}}, {.told = {}, .ended = [&] {
                                                                                        ended = true;
                                                                                      }});
    rig.frames([&] { return ended; });
    rig.settle();
    TEST_CHECK(rig.content() == "fn new() { new(); }\n"); // the places are of an older text
    // Not written again: a listing that hears of it once the edit is asked for drops that request.
    TEST_CHECK(files.read("b.rs") == "fn own() {}\n");
    rig.key(XKB_KEY_Escape);
    rig.idle();
    rig.edit("b.rs");
    ended = false;
    asked.start("own", {.to = "new", .own = {3}, .root = files.folder, .files = {}}, {.told = {}, .ended = [&] {
                                                                                        ended = true;
                                                                                      }});
    TEST_CHECK(ended && !rig.editor->renaming() && rig.content() == "fn own() {}\n");
  }

  // Closing a tab asks about a key that the engine has not answered yet. Escape keeps the tab and the edit, and does
  // not stop a save that is on its way: once the file is written, the tab closes.
  void keepsTheTabOnEscape(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    const Files files;
    files.write("a.txt", "one\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    CloseGate gate;
    int closed = 0;
    int answered = 0;
    const auto close = [&] {
      closePagesThen(
          gate, {0}, [&](auto) { return rig.editor->unsaved(); },
          [&](auto, std::function<void()> resume) {
            return rig.editor->leave([&answered, resume = std::move(resume)] {
              ++answered;
              resume();
            });
          },
          [&] { ++closed; }
      );
      rig.frames([&] { return rig.question.has_value(); });
    };
    engine.delay(100, 100, 1);
    rig.type("1");
    TEST_CHECK(!view(rig)->settled());
    close();
    rig.dismiss();
    rig.frames([&] { return answered == 1; });
    rig.settle();
    rig.idle();
    TEST_CHECK(closed == 0 && rig.asks == 1 && !rig.question);
    TEST_CHECK(rig.editor->unsaved() && rig.bar().editing && files.read("a.txt") == "one\n");
    // The editor goes on as before, and the next close asks again.
    rig.type("2");
    close();
    rig.question->save();
    TEST_CHECK(rig.editor->saving() && files.read("a.txt") == "one\n"); // the engine has yet to give the text
    rig.dismiss();
    // Closed while the save runs, the question comes back, and the tab stays for as long as the text is not written.
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(closed == 0 && rig.editor->saving() && files.read("a.txt") == "one\n");
    rig.frames([&] { return closed == 1; });
    TEST_CHECK(answered == 2 && files.read("a.txt") == "12one\n" && !rig.editor->unsaved() && !rig.question);
    engine.delay(0, 0, 0);
  }

  // A key that waits behind a paste without an answer is text that is not saved: closing asks, once it is done, and a
  // save keeps it or leaves the text marked as changed.
  void countsAWaitingKey(::test::SceneCapture& capture) {
    const auto waitBehindAPaste = [](EngineRig& rig, std::optional<std::string> pasted) {
      rig.clipboard.hold = true;
      rig.clipboard.text = std::move(pasted);
      TEST_CHECK(rig.key('v', kCtrl));
      TEST_CHECK(rig.clipboard.waiting() == 1);
    };
    const auto answer = [](EngineRig& rig) {
      rig.clipboard.hold = false;
      rig.clipboard.answer();
    };
    for (const bool stop : {false, true}) {
      const Files files;
      files.write("a.txt", "one\n");
      EngineRig rig(files, capture);
      rig.edit("a.txt");
      waitBehindAPaste(rig, "Z");
      rig.type("1");
      TEST_CHECK(rig.editor->unsaved());
      if (stop) {
        rig.click(rig.slot().stopEditingButton());
      } else {
        TEST_CHECK(!rig.editor->leave([] {}));
      }
      rig.idle();
      TEST_CHECK(!rig.question && rig.editor->gate().editing()); // asked once the keys are done
      answer(rig);
      rig.frames([&] { return rig.question.has_value(); });
      rig.answerSave();
      rig.frames([&] { return !rig.editor->gate().editing(); });
      TEST_CHECK(files.read("a.txt") == "Z1one\n");
    }
    // A key that changes nothing leaves nothing to ask about.
    {
      const Files files;
      files.write("a.txt", "one\n");
      EngineRig rig(files, capture);
      rig.edit("a.txt");
      waitBehindAPaste(rig, std::nullopt);
      rig.key(XKB_KEY_Right);
      bool resumed = false;
      TEST_CHECK(!rig.editor->leave([&resumed] { resumed = true; }));
      rig.idle();
      TEST_CHECK(!resumed && rig.editor->gate().editing());
      answer(rig);
      rig.frames([&] { return resumed; });
      TEST_CHECK(rig.asks == 0 && !rig.editor->gate().editing() && files.read("a.txt") == "one\n");
    }
    // A save while the key waits writes what there is, and the key is asked about.
    const Files files;
    files.write("a.txt", "one\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("a");
    rig.settle();
    waitBehindAPaste(rig, "Z");
    rig.type("1");
    rig.click(rig.slot().saveButton());
    TEST_CHECK(!rig.editor->leave([] {}));
    rig.frames([&] { return !rig.editor->saving(); });
    rig.idle();
    TEST_CHECK(files.read("a.txt") == "aone\n" && rig.editor->gate().editing() && rig.editor->unsaved());
    TEST_CHECK(!rig.question);
    answer(rig);
    rig.frames([&] { return rig.question.has_value(); });
    rig.answerSave();
    rig.frames([&] { return !rig.editor->gate().editing(); });
    TEST_CHECK(files.read("a.txt") == "aZ1one\n");
  }

  // Keys given up because a paste took too long: the question that waited for them comes by itself, also when the bar
  // says already that keys were dropped and so asks for no frame.
  void asksOnceTheTimeIsUp(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "one\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("a");
    rig.settle();
    rig.clipboard.hold = true;
    rig.clipboard.text = "Z";
    rig.key('v', kCtrl);
    rig.type("1");
    const auto givenUp = [&] { rig.until([&] { return view(rig)->line().idle(); }); };
    givenUp();
    rig.frame();
    TEST_CHECK(rig.bar().notice == kGivenUp);
    rig.key('v', kCtrl);
    rig.type("2");
    TEST_CHECK(rig.bar().notice == kGivenUp);
    TEST_CHECK(!rig.editor->leave([] {}));
    rig.idle();
    TEST_CHECK(!rig.question);
    const auto asked = rig.frameRequests;
    givenUp();
    TEST_CHECK(rig.frameRequests > asked); // a page draws only then
    rig.frames([&] { return rig.question.has_value(); });
    rig.answerSave();
    rig.frames([&] { return !rig.editor->gate().editing(); });
    TEST_CHECK(files.read("a.txt") == "aone\n");
  }

  // Leaving by a press on the list, which takes the keyboard from the text: what waited is still done in that text,
  // the paste before it too, and asked about.
  void keepsKeysWhenTheListTakesTheKeyboard(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "one\n");
    files.write("b.txt", "other\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.clipboard.hold = true;
    rig.clipboard.text = "Z";
    rig.key('v', kCtrl);
    rig.type("1");
    rig.dispatcher.setFocus(rig.listFocus);
    rig.select("b.txt");
    rig.idle();
    TEST_CHECK(!rig.question && rig.editor->gate().editing());
    rig.clipboard.hold = false;
    rig.clipboard.answer();
    rig.idle();
    TEST_CHECK(rig.question && rig.listKeys.empty());
    rig.answerSave();
    rig.frames([&] { return !rig.editor->gate().editing(); });
    TEST_CHECK(files.read("a.txt") == "Z1one\n" && files.read("b.txt") == "other\n");
  }

  // A text of an input method that waits for the engine, as after a caret move: it is asked about once it is in.
  void waitsForComposedText(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    const Files files;
    files.write("a.txt", "one\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    engine.delay(300, 300, 1);
    rig.key(XKB_KEY_Right); // which the engine has yet to answer
    auto* const area = rig.dispatcher.focusedArea();
    TEST_CHECK(area != nullptr && area->textInputClient() != nullptr);
    area->textInputClient()->textInputApplyEdit({.commitText = "2", .preeditText = {}, .hasCommitText = true});
    TEST_CHECK(!rig.editor->leave([] {}));
    rig.idle();
    rig.frames([&] { return rig.question.has_value(); });
    rig.answerSave();
    rig.frames([&] { return !rig.editor->gate().editing(); });
    TEST_CHECK(files.read("a.txt") == "o2ne\n");
    engine.delay(0, 0, 1);
  }

  // A paste that waited in the line and is then on its way itself: nothing closes until it is there, also when the
  // one before it brought nothing.
  void waitsForAPasteThatWaited(::test::SceneCapture& capture) {
    for (const bool leftForTheList : {false, true}) {
      const Files files;
      files.write("a.txt", "one\n");
      files.write("b.txt", "other\n");
      EngineRig rig(files, capture);
      rig.edit("a.txt");
      rig.clipboard.hold = true;
      rig.clipboard.text = std::nullopt;
      rig.key('v', kCtrl);
      rig.key('v', kCtrl);
      TEST_CHECK(rig.clipboard.waiting() == 1);
      if (leftForTheList) {
        rig.dispatcher.setFocus(rig.listFocus);
        rig.select("b.txt");
      } else {
        TEST_CHECK(!rig.editor->leave([] {}));
      }
      rig.idle();
      rig.clipboard.answer(); // nothing
      rig.clipboard.text = "Z";
      rig.until([&] { return rig.clipboard.waiting() == 1; });
      rig.idle();
      TEST_CHECK(!rig.question && rig.editor->gate().editing() && rig.editor->unsaved());
      rig.clipboard.answer();
      rig.frames([&] { return rig.question.has_value(); });
      rig.answerSave();
      rig.frames([&] { return !rig.editor->gate().editing(); });
      TEST_CHECK(files.read("a.txt") == "Zone\n");
    }
  }

  // A paste, and a cut, that are not answered yet are waited for when the file is left, with no key behind them.
  void waitsForAPasteAlone(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "one\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.clipboard.hold = true;
    rig.clipboard.text = "Z";
    rig.key('v', kCtrl);
    TEST_CHECK(rig.clipboard.waiting() == 1);
    TEST_CHECK(!rig.editor->leave([] {}));
    rig.idle();
    TEST_CHECK(!rig.question && rig.editor->gate().editing());
    rig.clipboard.hold = false;
    rig.clipboard.answer();
    rig.frames([&] { return rig.question.has_value(); });
    rig.answerSave();
    rig.frames([&] { return !rig.editor->gate().editing(); });
    TEST_CHECK(files.read("a.txt") == "Zone\n");
  }

  // One that is never answered has the time a waiting key has.
  void givesUpAPasteAlone(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "one\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.clipboard.hold = true;
    rig.clipboard.text = "Z";
    rig.key('v', kCtrl);
    bool resumed = false;
    TEST_CHECK(!rig.editor->leave([&resumed] { resumed = true; }));
    rig.until([&] { return view(rig)->line().idle(); });
    rig.frames([&] { return resumed; });
    TEST_CHECK(rig.asks == 0 && !rig.editor->gate().editing() && files.read("a.txt") == "one\n");
  }

  void waitsForACut(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    const Files files;
    files.write("a.txt", "one\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.key('a', kCtrl);
    rig.settle();
    engine.delay(200, 200, 1);
    rig.key('x', kCtrl); // whose text the engine has yet to give
    TEST_CHECK(!rig.editor->leave([] {}));
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.clipboard.text == "one\n");
    rig.answerSave();
    rig.frames([&] { return !rig.editor->gate().editing(); });
    TEST_CHECK(files.read("a.txt").empty());
    engine.delay(0, 0, 1);
  }

  // Text composed for a view that went out of sight does not go in, and the bar says so.
  void saysThatTextForAHiddenViewIsDropped(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "one\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.clipboard.hold = true;
    rig.clipboard.text = "Z";
    rig.key('v', kCtrl);
    auto* const area = rig.dispatcher.focusedArea();
    TEST_CHECK(area != nullptr && area->textInputClient() != nullptr);
    area->textInputClient()->textInputApplyEdit({.commitText = "2", .preeditText = {}, .hasCommitText = true});
    rig.width = 480;
    rig.frames([&] { return !rig.session->shows(rig.slot()); });
    TEST_CHECK(!rig.editor->leave([] {}));
    rig.clipboard.hold = false;
    rig.clipboard.answer();
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.bar().notice == kGivenUp);
    rig.answerSave();
    rig.frames([&] { return !rig.editor->gate().editing(); });
    TEST_CHECK(files.read("a.txt") == "Zone\n");
  }

  // A paste that is answered after the view was taken away is dropped, and the bar says so.
  void saysThatAPasteWithoutAViewIsDropped(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "one\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    rig.settle();
    rig.clipboard.hold = true;
    rig.clipboard.text = "Z";
    rig.key('v', KeyMod::Ctrl);
    TEST_CHECK(rig.clipboard.waiting() == 1);
    rig.unmount();
    rig.clipboard.hold = false;
    rig.clipboard.answer();
    rig.frames([&] { return rig.question.has_value(); });
    rig.dismiss();
    rig.mount();
    rig.frames([&] { return view(rig) != nullptr; });
    rig.idle();
    TEST_CHECK(rig.bar().notice == kGivenUp);
    TEST_CHECK(rig.content() == "1one\n");
  }

  // Keys typed while another file is on its way are for that one: staying with this file drops them, and says so.
  void dropsKeysForAnotherFile(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "one\n");
    files.write("b.txt", "other\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    rig.settle();
    rig.editor->goTo(at(files, "b.txt"), 0);
    for (const char c : {'z', 'z'}) {
      const auto code = static_cast<std::uint32_t>(c);
      TEST_CHECK(rig.editor->keeps({.sym = code, .utf32 = code, .modifiers = 0, .pressed = true}, false));
    }
    rig.frames([&] { return rig.question.has_value(); });
    rig.dismiss();
    rig.idle();
    TEST_CHECK(rig.bar().notice == kGivenUp);
    TEST_CHECK(rig.content() == "1one\n" && rig.opens.empty());
  }
} // namespace

int main() {
  if (!incant::findEngine(incant::EnginePlaces::fromProcess())) {
    std::println("skipped, as there is no text engine");
    return 77;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  const luciole::test::LateEngine engine;
  waitsForAnotherFile(*capture, engine);
  letsTheSearchBeEnded(*capture);
  endsWithTheSearch();
  asksFirst(*capture);
  givesUp(*capture);
  givesUpAtOnce(*capture);
  waitsForTheEditor(*capture, engine);
  waitsForThePlace(*capture, engine);
  goesByName(*capture);
  outlivesTheEngine(*capture, engine);
  savesAtOnce(*capture, engine);
  saysThatARenamingRuns(*capture, engine);
  keepsTheTabOnEscape(*capture, engine);
  countsAWaitingKey(*capture);
  asksOnceTheTimeIsUp(*capture);
  keepsKeysWhenTheListTakesTheKeyboard(*capture);
  waitsForAPasteThatWaited(*capture);
  waitsForComposedText(*capture, engine);
  waitsForAPasteAlone(*capture);
  givesUpAPasteAlone(*capture);
  waitsForACut(*capture, engine);
  saysThatTextForAHiddenViewIsDropped(*capture);
  dropsKeysForAnotherFile(*capture);
  saysThatAPasteWithoutAViewIsDropped(*capture);
  return 0;
}
