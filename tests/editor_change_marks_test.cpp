#include "app/page/editor_change_marks.h"
#include "engine_editor_rig.h"
#include "fs/background_job.h"
#include "git_repository.h"
#include "i18n/i18n.h"
#include "preview_edit_rig.h"

#include <chrono>
#include <map>
#include <string>
#include <unistd.h>

// What changed since the last commit, marked beside the line numbers: with real repositories and the real engine, and
// in the column preview, where a setting decides and the menu leads to the user's scripts.
namespace fs = std::filesystem;
using luciole::EditorChangeMarks;
using luciole::Location;
using luciole::test::Repository;
using luciole::test::writeFile;
using luciole::test::engine::caret;
using luciole::test::engine::program;
namespace incant = luciole::incant;
namespace request = luciole::incant::request;
using EditorRig = luciole::test::engine::Rig;

namespace {
  constexpr auto kPause = std::chrono::milliseconds(20);

  struct Marked : EditorRig {
    fs::path file;
    std::unique_ptr<EditorChangeMarks> marks;

    // `drawn`: the view has its rows before the marks are asked for.
    Marked(::test::SceneCapture& capture, const fs::path& path, bool drawn = true)
        : EditorRig(capture, luciole::test::readFile(path)), file(path) {
      if (drawn) {
        settle();
      }
      follow();
    }
    void follow(std::chrono::milliseconds pause = kPause) {
      marks = std::make_unique<EditorChangeMarks>(
          *view, *text, *incant::Engine::shared(program().value()), Location::fromPath(file.native()), pause
      );
    }
    void rest() {
      until([&] { return marks->atRest() && text->settled(); });
      settle();
      for (int i = 0; i < 3; ++i) {
        (void)content(); // the marks of the last comparison are on their way
      }
      settle();
    }
    // What the marks say, by line.
    std::map<std::uint32_t, std::string> said() {
      rest();
      std::map<std::uint32_t, std::string> out;
      for (std::uint32_t line = 0; line < view->lineCount(); ++line) {
        const auto at = view->cellRect(line, 0);
        if (!at) {
          break;
        }
        dispatcher.pointerMotion(8, at->y + (at->height / 2), ++serial);
        const auto content = view->inputArea().tooltipContent();
        if (const auto* words = std::get_if<std::string>(&content); words != nullptr) {
          out[line] = *words;
        }
      }
      return out;
    }
    void save() {
      writeFile(file, content());
      text->saved(text->revision());
    }
    void put(std::uint32_t line, std::string_view words) {
      const auto& row = text->rows().rows.at(line);
      select({caret(row.position)});
      text->edit(request::insert(words));
      settle();
    }
  };

  const auto& added() {
    static const auto text = i18n::tr("editing.changes.added");
    return text;
  }
  const auto& changed() {
    static const auto text = i18n::tr("editing.changes.changed");
    return text;
  }
  const auto& removed() {
    static const auto text = i18n::tr("editing.changes.removed");
    return text;
  }
  using Said = std::map<std::uint32_t, std::string>;

  void marksWhatDiffers(::test::SceneCapture& capture, const fs::path& base) {
    const Repository repo(base / "differs");
    repo.write("a.txt", "one\ntwo\nthree\nfour\nfive\n");
    repo.commit();
    repo.write("a.txt", "one\nTWO\nthree\nfive\nsix\n");
    Marked rig(capture, repo.folder / "a.txt");
    TEST_CHECK((rig.said() == Said{{1, changed()}, {3, removed()}, {4, added()}}));
    TEST_CHECK(rig.marks->holdsCommitted());
    // They follow the text at once, and the comparison comes with the pause.
    rig.put(0, "zero\n");
    TEST_CHECK((rig.said() == Said{{0, added()}, {2, changed()}, {4, removed()}, {5, added()}}));
    rig.save();
    TEST_CHECK(rig.said().size() == 4);
    // Another commit has another text to compare with.
    repo.commit();
    rig.put(1, "x");
    TEST_CHECK(rig.said().size() == 5);
    rig.save();
    TEST_CHECK((rig.said() == Said{{1, changed()}}));
    rig.marks.reset();
    EditorRig::until([&] { return rig.text->rows().marks.empty(); });
  }

  // Git and the engine may answer before the view is drawn for the first time.
  void marksAViewNotYetDrawn(::test::SceneCapture& capture, const fs::path& base) {
    const Repository repo(base / "undrawn");
    repo.write("a.txt", "one\ntwo\nthree\nfour\nfive\n");
    repo.commit();
    repo.write("a.txt", "one\nTWO\nthree\nfive\nsix\n");
    Marked rig(capture, repo.folder / "a.txt", false);
    EditorRig::until([&] { return rig.marks->atRest(); });
    TEST_CHECK(rig.text->heard() == 0);
    TEST_CHECK((rig.said() == Said{{1, changed()}, {3, removed()}, {4, added()}}));
  }

  // A file as the last commit has it: its committed text is read with the first edit, and let go once it is so again.
  void readsOnlyWhenNeeded(::test::SceneCapture& capture, const fs::path& base) {
    const Repository repo(base / "same");
    repo.write("a.txt", "one\ntwo\n");
    repo.commit();
    Marked rig(capture, repo.folder / "a.txt");
    TEST_CHECK(rig.said().empty() && !rig.marks->holdsCommitted());
    rig.put(1, "x");
    TEST_CHECK((rig.said() == Said{{1, changed()}}) && rig.marks->holdsCommitted());
    rig.text->edit(request::undo());
    TEST_CHECK(rig.said().empty());
    rig.save();
    TEST_CHECK(rig.said().empty() && !rig.marks->holdsCommitted());
    rig.put(0, "y");
    TEST_CHECK((rig.said() == Said{{0, changed()}}));
    // An edit that comes before git has answered counts as well.
    rig.text->edit(request::undo());
    rig.save();
    rig.marks.reset();
    rig.follow();
    rig.text->edit(request::insert("z"));
    TEST_CHECK(rig.said().size() == 1);
    // Made while there are unsaved changes, they are there at once.
    rig.marks.reset();
    rig.follow();
    TEST_CHECK((rig.said() == Said{{0, changed()}}));
  }

  void leavesOthersAlone(::test::SceneCapture& capture, const fs::path& base) {
    writeFile(base / "alone/a.txt", "one\n");
    const Repository repo(base / "others");
    repo.write("a.txt", "one\n");
    repo.write("key.txt", "-----BEGIN PRIVATE KEY-----\nMIIB\n-----END PRIVATE KEY-----\n");
    repo.write("bytes.txt", std::string("a\0b\n", 4));
    repo.write("large.txt", std::string(luciole::kMarkedChangesByteLimit + 1, 'a') + "\n");
    repo.commit();
    repo.write("new.txt", "one\n");
    for (const auto* name : {"key.txt", "bytes.txt", "large.txt"}) {
      repo.write(name, "one\n");
    }
    for (const auto& path :
         {base / "alone/a.txt", repo.folder / "new.txt", repo.folder / "key.txt", repo.folder / "bytes.txt",
          repo.folder / "large.txt"}) {
      Marked rig(capture, path);
      TEST_CHECK(rig.said().empty());
      rig.put(0, "x");
      TEST_CHECK(rig.said().empty() && !rig.marks->holdsCommitted());
    }
  }

  // Each change goes back to what the last commit has, alone and in one step.
  void revertsOneChange(::test::SceneCapture& capture, const fs::path& base) {
    const Repository repo(base / "reverts");
    const std::string committed = "one\ntwo\nthree\nfour\nfive\nsix\nseven\n";
    const std::string edited = "one\nTWO\nTWO\nthree\nfive\nnew\nsix\n";
    repo.write("a.txt", committed);
    repo.commit();
    repo.write("a.txt", edited);
    Marked rig(capture, repo.folder / "a.txt");
    std::vector<std::vector<EditorCommand>> menu;
    rig.view->hooks.menuWanted = [&](auto groups, LayoutRect) { menu = std::move(groups); };
    rig.rest();
    // What the menu offers for a line, opened on its number.
    const auto offered = [&](std::uint32_t line) -> std::optional<EditorCommand> {
      menu.clear();
      const auto at = rig.view->cellRect(line, 0).value();
      const auto y = at.y + (at.height / 2);
      rig.dispatcher.pointerMotion(8, y, ++rig.serial);
      (void)rig.dispatcher.pointerButton(8, y, BTN_RIGHT, true, ++rig.serial, 0, false);
      (void)rig.dispatcher.pointerButton(8, y, BTN_RIGHT, false, ++rig.serial, 0, false);
      EditorRig::until([&] { return !menu.empty(); });
      for (const auto& group : menu) {
        for (const auto& command : group) {
          if (command.label == i18n::tr("editing.command.revert")) {
            return command;
          }
        }
      }
      return std::nullopt;
    };
    if (!rig.text->offers(request::kTake)) {
      TEST_CHECK(!offered(1));
      std::println("skipped: this engine does not take request {}", request::kTake);
      return;
    }
    const auto reverted = [&](std::uint32_t line) {
      const auto command = offered(line);
      TEST_CHECK(command && command->enabled);
      command->run();
      rig.rest();
      return rig.content();
    };
    TEST_CHECK((rig.said() == Said{{1, changed()}, {2, changed()}, {4, removed()}, {5, added()}, {7, removed()}}));
    for (const std::uint32_t line : {0U, 3U, 6U}) {
      TEST_CHECK(!offered(line));
    }
    TEST_CHECK(reverted(2) == "one\ntwo\nthree\nfive\nnew\nsix\n");
    TEST_CHECK((rig.said() == Said{{3, removed()}, {4, added()}, {6, removed()}}));
    rig.key('z', KeyMod::Ctrl);
    TEST_CHECK(rig.content() == edited && rig.said().size() == 5);
    TEST_CHECK(reverted(4) == "one\nTWO\nTWO\nthree\nfour\nfive\nnew\nsix\n");
    TEST_CHECK(reverted(6) == "one\nTWO\nTWO\nthree\nfour\nfive\nsix\n");
    TEST_CHECK(reverted(7) == "one\nTWO\nTWO\nthree\nfour\nfive\nsix\nseven\n");
    TEST_CHECK(reverted(1) == "one\ntwo\nthree\nfour\nfive\nsix\nseven\n");

    // A menu that stayed open while the text changed, and one whose editor is gone, do nothing.
    rig.put(1, "x");
    rig.rest();
    const auto late = offered(1).value();
    rig.put(0, "new\n");
    const auto now = rig.content();
    late.run();
    rig.rest();
    TEST_CHECK(rig.content() == now);
    const auto last = offered(2).value();
    rig.marks.reset();
    last.run();
    TEST_CHECK(rig.content() == now);
    // The same change, but nobody has compared since: it is not where it was.
    rig.follow();
    rig.rest();
    const auto before = offered(2).value();
    rig.follow(std::chrono::hours(1));
    EditorRig::until([&] { return rig.marks->atRest() && rig.text->settled(); });
    const auto early = offered(2).value();
    rig.put(0, "newer\n");
    const auto moved = rig.content();
    early.run();
    before.run(); // whose marks are gone
    rig.settle();
    TEST_CHECK(rig.content() == moved && !offered(2) && !offered(3));
    rig.key('z', KeyMod::Ctrl);
    rig.settle();
    TEST_CHECK(rig.content() == now);
    // After an edit nobody knows what the lines of a change are, until they are compared again.
    rig.follow(std::chrono::hours(1));
    EditorRig::until([&] { return rig.marks->atRest() && rig.text->settled(); });
    offered(2).value().run();
    EditorRig::until([&] { return rig.marks->atRest() && rig.text->settled(); }); // this one is compared at once
    TEST_CHECK(rig.content() != now);
    rig.key('z', KeyMod::Ctrl);
    rig.settle();
    TEST_CHECK(rig.content() == now && !offered(2));
    rig.follow();
    rig.rest();
    TEST_CHECK(offered(2));
    // Another commit came while the menu was open.
    const auto older = offered(2).value();
    repo.write("a.txt", "zero\n" + committed);
    repo.commit();
    rig.save();
    rig.rest();
    older.run();
    rig.rest();
    TEST_CHECK(rig.content() == now);
    // Asked for and gone at once, and with the engine gone.
    const auto gone = offered(2).value();
    gone.run();
    rig.marks.reset();
    TEST_CHECK(rig.content() != now);
    rig.key('z', KeyMod::Ctrl);
    rig.settle();
    rig.follow();
    rig.rest();
    const auto dead = offered(2).value();
    ::kill(incant::Engine::shared(program().value()).value()->pid(), SIGKILL);
    dead.run();
    EditorRig::until([&] { return rig.text->stopped(); });
    dead.run();
    rig.frame();
  }

  // The text is compared with one commit when another one comes: what the engine then tells is of lines that are not
  // those of the new one.
  void forgetsWhatWasComparedBefore(::test::SceneCapture& capture, const fs::path& base) {
    const Repository repo(base / "another");
    repo.write("a.txt", "one\ntwo\n");
    repo.commit();
    repo.write("a.txt", "one\nTWO\n");
    Marked rig(capture, repo.folder / "a.txt");
    if (!rig.text->offers(request::kTake)) {
      return;
    }
    rig.follow(std::chrono::milliseconds(300));
    TEST_CHECK((rig.said() == Said{{1, changed()}}));
    std::optional<EditorCommand> offered;
    rig.view->hooks.menuWanted = [&](const auto& groups, LayoutRect) {
      for (const auto& group : groups) {
        for (const auto& command : group) {
          if (command.label == i18n::tr("editing.command.revert")) {
            offered = command;
          }
        }
      }
    };
    // Within the selection a menu opens at once, without a request to the engine.
    rig.select({{.anchor = 0, .head = 5}});
    const auto ask = [&] {
      const auto at = rig.view->cellRect(1, 0).value();
      const auto y = at.y + (at.height / 2);
      rig.dispatcher.pointerMotion(8, y, ++rig.serial);
      (void)rig.dispatcher.pointerButton(8, y, BTN_RIGHT, true, ++rig.serial, 0, false);
      (void)rig.dispatcher.pointerButton(8, y, BTN_RIGHT, false, ++rig.serial, 0, false);
    };
    ask();
    TEST_CHECK(offered);
    const auto pumpFor = [](std::chrono::milliseconds time) {
      for (const auto start = std::chrono::steady_clock::now(); std::chrono::steady_clock::now() - start < time;) {
        EditorRig::pump();
      }
    };
    const auto engine = incant::Engine::shared(program().value()).value()->pid();
    rig.select({caret(0)});
    rig.text->edit(request::insert("x"));
    rig.select({{.anchor = 0, .head = 6}});
    TEST_CHECK(!rig.marks->atRest() && ::kill(engine, SIGSTOP) == 0);
    pumpFor(std::chrono::milliseconds(600)); // the comparison is asked for
    // One that the engine reads for a while, so that there is time between the two answers.
    std::string large;
    while (large.size() < luciole::kMarkedChangesByteLimit - 100) {
      large += "a line that is nowhere in the other text\n";
    }
    repo.write("a.txt", large);
    repo.commit();
    repo.write("a.txt", "xone\nTWO\n");
    rig.text->saved(rig.text->revision());
    luciole::waitForBackgroundJobs(); // git has told the new commit's
    pumpFor(std::chrono::milliseconds(100));
    TEST_CHECK(::kill(engine, SIGCONT) == 0);
    offered.reset();
    EditorRig::until([&] {
      ask();
      return offered.has_value();
    });
    offered->run(); // the first there is
    rig.settle();
    TEST_CHECK(rig.content() == large);
  }

  // It may go while git, the engine or the pause is still at work, and the engine may stop.
  void goesAtAnyTime(::test::SceneCapture& capture, const fs::path& base) {
    const Repository repo(base / "goes");
    repo.write("a.txt", "one\ntwo\n");
    repo.commit();
    repo.write("a.txt", "one\nTWO\n");
    Marked rig(capture, repo.folder / "a.txt");
    for (int rounds = 0; rounds < 12; ++rounds) {
      rig.marks.reset();
      rig.follow();
      for (int i = 0; i < rounds; ++i) {
        rig.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
    TEST_CHECK((rig.said() == Said{{1, changed()}}));
    // What was left comes late and changes nothing.
    TEST_CHECK(rig.text->rows().marks.size() == 1);
    rig.text->edit(request::insert("x"));
    ::kill(incant::Engine::shared(program().value()).value()->pid(), SIGKILL);
    EditorRig::until([&] { return rig.text->stopped(); });
    rig.frame();
    rig.marks.reset();
  }

  void followsTheSetting(::test::SceneCapture& capture) {
    using namespace luciole;
    const luciole::test::edit::Files files;
    const Repository repo(files.folder);
    repo.write("a.txt", "one\ntwo\n");
    repo.commit();
    repo.write("a.txt", "one\nTWO\n");
    luciole::test::edit::Rig rig(files, capture, files.folder);
    rig.editor->setUsesEngine(true);
    rig.visit("a.txt");
    rig.click(rig.slot().enableEditingButton());
    const auto view = [&] { return dynamic_cast<EngineEditorView*>(rig.slot().content()); };
    rig.frames([&] { return view() != nullptr && view()->settled(); });
    const auto mark = [&] {
      const auto at = *view()->cellRect(1, 0);
      float x = 0;
      float y = 0;
      Node::absolutePosition(view(), x, y);
      rig.dispatcher.pointerMotion(x + 8, y + at.y + (at.height / 2), ++rig.serial);
      return view()->inputArea().hasTooltip();
    };
    TEST_CHECK(!mark());
    rig.editor->setMarksChanges(true);
    rig.frames([&] { return mark(); });
    rig.editor->setMarksChanges(false);
    rig.frames([&] { return !mark(); });
  }

  void offersScripts(::test::SceneCapture& capture) {
    using namespace luciole;
    const luciole::test::edit::Files files;
    files.write("a.txt", "one\n");
    luciole::test::edit::Rig rig(files, capture, files.folder);
    rig.editor->setUsesEngine(true);
    rig.visit("a.txt");
    rig.click(rig.slot().enableEditingButton());
    const auto view = [&] { return dynamic_cast<EngineEditorView*>(rig.slot().content()); };
    rig.frames([&] { return view() != nullptr && view()->settled(); });
    const auto scripts = [&] {
      rig.menu.clear();
      const auto at = *view()->cellRect(0, 1);
      float x = 0;
      float y = 0;
      Node::absolutePosition(view(), x, y);
      rig.dispatcher.pointerMotion(x + at.x, y + at.y + 3, ++rig.serial);
      (void)rig.dispatcher.pointerButton(x + at.x, y + at.y + 3, BTN_RIGHT, true, ++rig.serial, 0, false);
      (void)rig.dispatcher.pointerButton(x + at.x, y + at.y + 3, BTN_RIGHT, false, ++rig.serial, 0, false);
      rig.frames([&] { return !rig.menu.empty(); });
      TEST_CHECK(rig.menu.back().size() == 1 && rig.menu.back()[0].label == i18n::tr("actions.scripts.label"));
      return rig.menu.back()[0];
    };
    const auto command = scripts();
    TEST_CHECK(command.enabled && rig.scripts.empty());
    command.submenu(0, 0);
    TEST_CHECK(rig.scripts == std::vector{Location::fromPath((files.folder / "a.txt").native())});
    // The file does not have what is not saved.
    rig.type("X");
    rig.frames([&] { return view()->settled(); });
    TEST_CHECK(!scripts().enabled);
    command.submenu(0, 0);
    TEST_CHECK(rig.scripts.size() == 1);
    rig.saveKeys();
    rig.frames([&] { return view()->settled() && !rig.editor->unsaved(); });
    TEST_CHECK(scripts().enabled);
  }
} // namespace

int main() {
  if (!program()) {
    return 77;
  }
  if (!luciole::test::haveGit()) {
    std::println("skipped, as there is no git");
    return 77;
  }
  luciole::test::isolateGit();
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  const luciole::test::TempFolder temp("luciole-change-marks-test");
  marksWhatDiffers(*capture, temp.path());
  marksAViewNotYetDrawn(*capture, temp.path());
  readsOnlyWhenNeeded(*capture, temp.path());
  leavesOthersAlone(*capture, temp.path());
  revertsOneChange(*capture, temp.path());
  forgetsWhatWasComparedBefore(*capture, temp.path());
  goesAtAnyTime(*capture, temp.path());
  if (::geteuid() == 0) {
    std::println("the preview's part is skipped: file permissions do not hold for root");
    return 0;
  }
  followsTheSetting(*capture);
  offersScripts(*capture);
  return 0;
}
