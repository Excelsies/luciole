#include "config/keybinds.h"
#include "fs/gio_ptr.h"
#include "preview_diff_rig.h"
#include "temp_folder.h"
#include "ui/workbench/column_preview_card.h"

#include <csignal>

// The changes of a file of a git repository in the column preview: what the preview offers for which file, opening and
// closing the view, and following the file on disk.
namespace {
  using namespace luciole;
  using namespace luciole::test::changes;
  using luciole::test::Repository;
  using luciole::test::writeFile;

  std::string engineProgram() { return incant::findEngine(incant::EnginePlaces::fromProcess()).value(); }

  void offersWhatDiffers(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("changed.txt", "one\n");
    repository.write("same.txt", "same\n");
    repository.commit();
    repository.write("changed.txt", "two\n");
    repository.write("new.txt", "first\nsecond\n");
    {
      Rig rig(files, capture, repository.folder);
      TEST_CHECK(!rig.state().offered);
      rig.look("changed.txt");
      TEST_CHECK(rig.state().available && rig.state().reason.empty() && !rig.state().unchanged);
      TEST_CHECK(rig.slot().showChangesButton().enabled());
      TEST_CHECK(rig.slot().showChangesButton().label()->text() == i18n::tr("diff-view.bar.show"));
      TEST_CHECK(engines() == 0); // looking at a file starts none

      rig.look("same.txt");
      TEST_CHECK(!rig.state().available && rig.state().unchanged && !rig.slot().showChangesButton().enabled());
      TEST_CHECK(rig.slot().showChangesButton().label()->text() == i18n::tr("diff-view.bar.none"));
      TEST_CHECK(rig.state().reason == i18n::tr("diff-view.note.no-changes"));
      rig.click(rig.slot().showChangesButton());
      TEST_CHECK(!rig.diff->isOpen());

      rig.openChanges("new.txt");
      TEST_CHECK(rig.state().note == i18n::tr("diff-view.note.new-file"));
      TEST_CHECK(rig.state().added == 2 && rig.state().removed == 0);
    }
    files.write("alone.txt", "text\n");
    Rig outside(files, capture, files.folder);
    outside.visit("alone.txt");
    for (int i = 0; i < 40; ++i) {
      outside.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    TEST_CHECK(!outside.state().offered && !outside.slot().showChangesButton().visible());
    TEST_CHECK(outside.slot().enableEditingButton().visible());
  }

  void opensAndCloses(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("a.txt", numbered(0, 60));
    repository.write("b.txt", "other\n");
    repository.commit();
    auto text = numbered(0, 60);
    text.replace(text.find("line 10\n"), 8, "line ten\n");
    text.replace(text.find("line 40\n"), 8, "");
    repository.write("a.txt", text);
    Rig rig(files, capture, repository.folder);
    rig.openChanges("a.txt");
    TEST_CHECK(!rig.view()->sideBySide() && rig.diff->focused() && engines() == 1);
    // On the same page card as the text.
    TEST_CHECK(dynamic_cast<const PageCard*>(rig.view()->parent()) != nullptr);
    TEST_CHECK(rig.state().changes == 2 && rig.state().added == 1 && rig.state().removed == 2);
    TEST_CHECK(rig.state().inView == 0 && rig.row().countLabel().text() == "1 of 2  +1 \u22122");
    TEST_CHECK(rig.preview->load() == nullptr && !rig.bar().shown); // the text is let go, and is not edited here
    TEST_CHECK(!rig.slot().showChangesButton().visible() && !rig.slot().factsLabel().visible());
    // A click leaves the view the keys, and what is selected there is copied.
    rig.click(*rig.view());
    TEST_CHECK(rig.diff->focused());
    TEST_CHECK(rig.press('a', KeyMod::Ctrl) && rig.press('c', KeyMod::Ctrl));
    rig.frames([&] { return rig.clipboard.clipboardText().value_or("").contains("line 59"); });
    TEST_CHECK(rig.press(XKB_KEY_Escape) && rig.view() != nullptr); // which drops the selection
    // From change to change by button and key; the key also while the list has the keyboard, but not a text field.
    rig.click(rig.row().nextButton());
    rig.click(rig.row().nextButton());
    rig.settle();
    TEST_CHECK(rig.state().inView == 1 && rig.row().countLabel().text().starts_with("2 of 2"));
    TEST_CHECK(rig.press(XKB_KEY_F7, KeyMod::Shift));
    rig.settle();
    TEST_CHECK(rig.state().inView == 0);
    rig.dispatcher.setFocus(rig.listFocus);
    TEST_CHECK(rig.press(XKB_KEY_F7) && !rig.press(XKB_KEY_Down));
    // With Ctrl, Alt or Super, F7 is not the view's: a command bound to it gets it from the file list.
    using K = luciole::KeybindCommand;
    luciole::KeybindConfig bound;
    luciole::setKeybindChord(bound, K::Rename, 0, luciole::parseKeybindChord("Ctrl+F7"));
    luciole::setKeybindChord(bound, K::Trash, 0, luciole::parseKeybindChord("Alt+F7"));
    luciole::setKeybindChord(bound, K::Copy, 0, luciole::parseKeybindChord("Super+F7"));
    luciole::setActiveKeybinds(bound);
    TEST_CHECK(luciole::keybindMatches(K::Rename, XKB_KEY_F7, KeyMod::Ctrl));
    for (const auto held : {KeyMod::Ctrl, KeyMod::Alt, KeyMod::Super}) {
      TEST_CHECK(!rig.press(XKB_KEY_F7, held));
    }
    // In the view they do not step either: a command on files is kept from the files, any other key goes on.
    rig.click(*rig.view());
    TEST_CHECK(rig.diff->focused() && rig.press(XKB_KEY_F7, KeyMod::Shift));
    rig.settle();
    TEST_CHECK(rig.press(XKB_KEY_F7, KeyMod::Alt) && !rig.press(XKB_KEY_F7, KeyMod::Super)); // no chord has Super
    luciole::setActiveKeybinds(luciole::KeybindConfig{});
    TEST_CHECK(!rig.press(XKB_KEY_F7, KeyMod::Alt) && !rig.press(XKB_KEY_F7, KeyMod::Super));
    rig.settle();
    TEST_CHECK(rig.state().inView == 0);
    rig.dispatcher.setFocus(rig.listFocus);
    rig.typing = true;
    TEST_CHECK(!rig.press(XKB_KEY_F7, KeyMod::Shift));
    rig.typing = false;
    // Show File goes back to the text, and the engine ends with the view.
    rig.click(rig.row().closeButton());
    rig.frames([&] { return rig.offered() && rig.state().available; });
    rig.frames([] { return engines() == 0; });
    TEST_CHECK(!rig.diff->isOpen() && rig.dispatcher.focusedArea() == rig.listFocus);
    TEST_CHECK(rig.slot().factsLabel().visible() && rig.slot().kindLabel().visible());
    // So does Escape, which also gives the keyboard back.
    rig.openChanges("a.txt");
    TEST_CHECK(rig.press(XKB_KEY_Escape));
    rig.frames([&] { return rig.offered(); });
    TEST_CHECK(!rig.diff->isOpen() && rig.dispatcher.focusedArea() == rig.listFocus);
    // And another file.
    rig.openChanges("a.txt");
    rig.visit("b.txt");
    rig.frames([] { return engines() == 0; });
    TEST_CHECK(!rig.diff->isOpen() && rig.tiles() != nullptr);
  }

  void remembersTheLayout(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("a.txt", "one\ntwo  words\n");
    repository.write("b.txt", "one\n");
    repository.commit();
    repository.write("a.txt", "one\ntwo words\n");
    repository.write("b.txt", "two\n");
    Rig rig(files, capture, repository.folder);
    rig.width = 1900;
    rig.openChanges("a.txt");
    TEST_CHECK(rig.chosen.empty());
    const auto& choice = rig.row().layoutChoice();
    float x = 0;
    float y = 0;
    Node::absolutePosition(&choice, x, y);
    rig.dispatcher.pointerEnter(x + (choice.width() * 0.75F), y + (choice.height() / 2), ++rig.serial);
    (void)rig.dispatcher.pointerButton(
        x + (choice.width() * 0.75F), y + (choice.height() / 2), BTN_LEFT, true, ++rig.serial, 0, false
    );
    (void)rig.dispatcher.pointerButton(
        x + (choice.width() * 0.75F), y + (choice.height() / 2), BTN_LEFT, false, ++rig.serial, 0, false
    );
    rig.settle();
    TEST_CHECK(rig.chosen == std::vector{true} && rig.state().sideBySide && rig.view()->sideBySide());
    TEST_CHECK(rig.diff->focused()); // the keyboard stays with the text
    rig.click(rig.row().blanksButton());
    rig.frames([&] { return rig.state().changes == 0; });
    TEST_CHECK(rig.state().ignoresBlanks && rig.state().note == i18n::tr("diff-view.note.only-blanks"));
    rig.click(rig.row().blanksButton());
    rig.frames([&] { return rig.state().changes == 1; });
    TEST_CHECK(rig.state().note.empty());
    // The next file opens the same way; the setting itself tells nobody.
    rig.openChanges("b.txt");
    TEST_CHECK(rig.view()->sideBySide());
    rig.diff->setSideBySide(false);
    rig.settle();
    TEST_CHECK(!rig.view()->sideBySide() && rig.chosen.size() == 1);
  }

  // Long enough for a read that was started to end.
  void waits() {
    for (int i = 0; i < 60; ++i) {
      luciole::test::edit::Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  DirectoryEntry listedAs(Rig& rig, std::string_view name) {
    const auto& model = rig.browser.model();
    const auto id = std::ranges::find_if(model.rows(), [&](auto row) { return model.entry(row)->name == name; });
    TEST_CHECK(id != model.rows().end());
    return *model.entry(*id);
  }

  void followsTheFile(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    const auto before = numbered(0, 400);
    auto after = before;
    for (int line = 20; line < 400; line += 20) {
      const auto old = std::format("line {}\n", line);
      after.replace(after.find(old), old.size(), std::format("line {} changed\n", line));
    }
    repository.write("a.txt", before);
    repository.commit();
    repository.write("a.txt", after);
    Rig rig(files, capture, repository.folder);
    rig.openChanges("a.txt");
    rig.view()->reveal(editing::DiffSide::Newer, 200);
    rig.settle();
    const auto* shown = rig.view();
    const auto place = rig.view()->cellRect(editing::DiffSide::Newer, 201, 0).value().y;
    repository.write("a.txt", "added\n" + after);
    rig.frames([&] { return rig.view()->newerLines() == 401; });
    rig.settle();
    TEST_CHECK(rig.view() == shown && rig.state().changes == 20 && rig.diff->focused());
    TEST_NEAR(rig.view()->cellRect(editing::DiffSide::Newer, 202, 0).value().y, place, 0.6F);
    // As editors save: another file in its place.
    repository.write("beside", before);
    std::filesystem::rename(repository.folder / "beside", repository.folder / "a.txt");
    rig.frames([&] { return rig.diff->isOpen() && rig.state().changes == 0; });
    TEST_CHECK(rig.view() == shown && rig.state().note == i18n::tr("diff-view.note.no-changes"));
    // After a commit the changes are those from the new one.
    repository.write("a.txt", "new\n" + before);
    repository.commit();
    repository.write("a.txt", "newer\nnew\n" + before);
    rig.frames([&] { return rig.state().added == 1 && rig.view()->newerLines() == 402; });
    TEST_CHECK(rig.state().changes == 1);
    // Out of sight nothing is read; in sight again it catches up.
    rig.preview->hide();
    repository.write("a.txt", "x\ny\nz\n");
    waits();
    TEST_CHECK(rig.view() != nullptr && rig.view()->newerLines() == 402 && rig.view()->textureBytes() == 0);
    rig.frames([&] { return rig.view() != nullptr && rig.view()->newerLines() == 3; });
    // The same for a listing that changes while the columns still aim at the file.
    const Location location = Location::fromPath((repository.folder / "a.txt").string());
    auto listed = listedAs(rig, "a.txt");
    listed.modifiedSeconds = listed.modifiedSeconds.value() + 1;
    repository.write("a.txt", "x\ny\n");
    TEST_CHECK(!rig.diff->follow(location, &listed, false));
    waits();
    TEST_CHECK(rig.view()->newerLines() == 3);
    TEST_CHECK(!rig.diff->follow(location, &listed, true));
    rig.until([&] { return rig.view()->newerLines() == 2; });
    // What is no text any more is not compared, and the preview says why.
    repository.write("a.txt", std::string("bin\0ary", 7));
    rig.frames([&] { return !rig.diff->isOpen(); });
    rig.frames([] { return engines() == 0; });
  }

  void closesWithTheFile(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("a.txt", "one\n");
    repository.commit();
    repository.write("a.txt", "two\n");
    Rig rig(files, capture, repository.folder);
    rig.openChanges("a.txt");
    std::filesystem::remove(repository.folder / "a.txt");
    rig.frames([&] { return !rig.diff->isOpen(); });
    rig.frames([] { return engines() == 0; });
    // The view goes with another view mode as well.
    repository.write("b.txt", "one\n");
    rig.frames([&] { return rig.browser.model().rows().size() == 1; });
    rig.openChanges("b.txt");
    rig.unmount();
    TEST_CHECK(!rig.diff->isOpen());
    rig.until([] { return engines() == 0; });
  }

  void saysWhyNot(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    const std::string mark = "\xEF\xBB\xBF";
    repository.write("binary.txt", std::string("a\0b", 3));
    repository.write("latin.txt", "one\n");
    repository.write(
        "key.txt", "-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXk=\n-----END OPENSSH PRIVATE KEY-----\n"
    );
    repository.write("mark.txt", "one\n");
    repository.write("breaks.txt", "one\ntwo\n");
    repository.write("old name.txt", numbered(0, 20));
    repository.commit();
    repository.write("binary.txt", "text now\n");
    repository.write("latin.txt", "caf\xE9 au lait\n");
    repository.write("key.txt", "the key is gone\n");
    std::filesystem::create_symlink("mark.txt", repository.folder / "link.txt");
    repository.write("mark.txt", mark + "one\n");
    repository.write("breaks.txt", "one\r\ntwo\r\n");
    repository.git({"mv", "old name.txt", "name.txt"});
    repository.write("name.txt", numbered(0, 20) + "more\n");
    Rig rig(files, capture, repository.folder);
    const auto refuses = [&](const char* name, const char* key) {
      rig.look(name);
      TEST_CHECK(rig.state().available);
      rig.click(rig.slot().showChangesButton());
      rig.frames([&] { return !rig.state().available; });
      TEST_CHECK(rig.state().note == i18n::tr(key) && rig.slot().changesNoteLabel().visible());
      TEST_CHECK(rig.state().reason == i18n::tr(key) && !rig.diff->isOpen() && rig.tiles() != nullptr);
    };
    refuses("binary.txt", "diff-view.refused.committed-not-text");
    refuses("latin.txt", "diff-view.refused.not-text");
    refuses("key.txt", "diff-view.refused.committed-private-key");
    // A link shows the text of its target, which is not what the commit has for the link.
    rig.visit("link.txt");
    rig.frames([&] { return rig.tiles() != nullptr; });
    for (int i = 0; i < 40; ++i) {
      rig.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    TEST_CHECK(!rig.state().offered);
    // The same for one listed with the type of its target.
    DirectoryEntry linked = listedAs(rig, "mark.txt");
    rig.diff->offer(&linked);
    rig.until([&] { return rig.state().offered; });
    linked.symlink = true;
    rig.diff->offer(&linked);
    waits();
    TEST_CHECK(!rig.state().offered);
    TEST_CHECK(engines() == 0);
    rig.openChanges("mark.txt");
    TEST_CHECK(rig.state().changes == 0 && rig.state().note == i18n::tr("diff-view.note.start-mark-added"));
    rig.openChanges("breaks.txt");
    TEST_CHECK(rig.state().note == i18n::tr("diff-view.note.only-line-breaks"));
    rig.openChanges("name.txt");
    TEST_CHECK(rig.state().note == i18n::tr("diff-view.note.renamed", "path", "old name.txt"));
    TEST_CHECK(rig.state().added == 1 && rig.state().removed == 0);
  }

  // A git that takes its time while `holds` is true.
  struct SlowGit {
    luciole::test::TempFolder folder{"luciole-slow-git"};
    std::string path = g_getenv("PATH");
    SlowGit() {
      const luciole::GString real(g_find_program_in_path("git"));
      const auto slow = folder.path() / "slow";
      writeFile(
          folder.path() / "git",
          std::format("#!/bin/sh\n[ -e '{}' ] && sleep 0.3\nexec '{}' \"$@\"\n", slow.native(), real.get())
      );
      std::filesystem::permissions(folder.path() / "git", std::filesystem::perms::owner_all);
      g_setenv("PATH", (folder.path().native() + ":" + path).c_str(), TRUE);
    }
    ~SlowGit() { g_setenv("PATH", path.c_str(), TRUE); }
    SlowGit(const SlowGit&) = delete;
    SlowGit& operator=(const SlowGit&) = delete;
    void hold(bool holds) const {
      if (holds) {
        writeFile(folder.path() / "slow", "");
      } else {
        std::filesystem::remove(folder.path() / "slow");
      }
    }
  };

  // The listing can say more about the file while git is asked for it: what was pressed goes on.
  void keepsAPress(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("a.txt", "one\n");
    repository.commit();
    repository.write("a.txt", "two\n");
    repository.write("z.bin", std::string("\0\1\0", 3));
    const SlowGit git;
    Rig rig(files, capture, repository.folder);
    rig.look("a.txt");
    auto listed = listedAs(rig, "a.txt");
    git.hold(true);
    rig.click(rig.slot().showChangesButton());
    for (int i = 1; i <= 3; ++i) {
      listed.modifiedSeconds = listed.modifiedSeconds.value() + 1;
      rig.diff->offer(&listed);
      TEST_CHECK(rig.state().offered && rig.state().available); // and the button stays
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    rig.until([&] { return rig.diff->isOpen(); });
    git.hold(false);
    rig.settle();
    TEST_CHECK(rig.state().changes == 1 && rig.state().note.empty());
    // The same when the file is written, for which the preview loads the text anew and offers none meanwhile.
    rig.click(rig.row().closeButton());
    rig.frames([&] { return rig.offered() && rig.state().available; });
    const auto press = [&] {
      git.hold(true);
      rig.click(rig.slot().showChangesButton());
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    };
    press();
    repository.write("a.txt", "two\nand three\n");
    bool gone = false;
    rig.frames([&] {
      gone = gone || (!rig.diff->isOpen() && !rig.state().offered);
      return rig.diff->isOpen();
    });
    TEST_CHECK(gone);
    git.hold(false);
    rig.frames([&] { return rig.view() != nullptr && rig.view()->settled() && rig.view()->newerLines() == 2; });
    // Out of sight, for another file, or once the text is edited, it does not come.
    const auto stays = [&] {
      bool opens = false;
      for (int i = 0; i < 100; ++i) {
        Rig::pump();
        opens = opens || rig.diff->isOpen();
        rig.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      return !opens;
    };
    rig.click(rig.row().closeButton());
    rig.frames([&] { return rig.offered() && rig.state().available && rig.bar().enableAvailable; });
    press();
    rig.click(rig.slot().enableEditingButton());
    rig.frames([&] { return rig.editor->textFocused(); });
    TEST_CHECK(stays() && rig.bar().editing);
    git.hold(false);
    rig.click(rig.slot().stopEditingButton());
    rig.frames([&] { return rig.offered() && rig.state().available; });
    press();
    rig.diff->setOn(false);
    TEST_CHECK(stays());
    git.hold(false);
    rig.diff->setOn(true);
    rig.frames([&] { return rig.state().available; });
    press();
    TEST_CHECK(rig.diff->follow(Location::fromPath((repository.folder / "a.txt").native()), nullptr, false));
    TEST_CHECK(stays());
    git.hold(false);
    rig.frames([&] { return rig.state().available; });
    press();
    rig.select("z.bin"); // which has no text to offer
    TEST_CHECK(stays());
  }

  // Answers for a file that is not looked at any more say nothing about the one that is.
  void dropsLateAnswers(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("a.txt", "one\n");
    repository.write("b.txt", "one\n");
    repository.commit();
    repository.write("a.txt", "two\n");
    repository.write("b.txt", "three\n");
    const SlowGit git;
    Rig rig(files, capture, repository.folder);
    rig.look("a.txt");
    const auto a = listedAs(rig, "a.txt");
    const auto b = listedAs(rig, "b.txt");
    const auto standsFor = [&](const DirectoryEntry& entry) {
      git.hold(false);
      rig.diff->offer(&entry);
      rig.until([&] { return rig.state().offered; });
      TEST_CHECK(rig.state().available);
      waits();
      TEST_CHECK(rig.state().offered && rig.state().available && rig.state().note.empty() && !rig.diff->isOpen());
    };
    for (int i = 0; i < 6; ++i) {
      // What is offered.
      rig.diff->offer(&b);
      git.hold(true);
      rig.diff->offer(&a);
      std::this_thread::sleep_for(std::chrono::milliseconds(5 + (10 * (i % 3)))); // git has started
      standsFor(b);
    }
    // What was pressed.
    rig.look("a.txt");
    git.hold(true);
    rig.click(rig.slot().showChangesButton());
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    standsFor(b);
    // What was pressed before the last press. The first ends as the preview goes out of sight, and that it was ended is
    // heard after the second has begun.
    git.hold(true);
    rig.look("a.txt");
    rig.frames([&] { return rig.state().available; });
    rig.click(rig.slot().showChangesButton());
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    TEST_CHECK(rig.diff->follow(Location::fromPath((repository.folder / "a.txt").native()), nullptr, false));
    rig.click(rig.slot().showChangesButton());
    rig.frames([&] { return rig.diff->isOpen(); });
    TEST_CHECK(rig.state().note.empty());
  }

  // The engine needs the name for the language only, so any name will do.
  void showsAnyName(::test::SceneCapture& capture) {
    const luciole::test::edit::NamesOfAnyBytes names;
    const Files files;
    const Repository repository(files.folder / "repo");
    const std::string name = "caf\xE9.py";
    repository.write(name, "one = 1\n");
    repository.commit();
    repository.write(name, "one = 2\n");
    Rig rig(files, capture, repository.folder);
    rig.select(name);
    rig.frame();
    rig.skew += WorkbenchPreview::kDwell;
    rig.frames([&] { return rig.state().offered; });
    rig.click(rig.slot().showChangesButton());
    rig.settle();
    TEST_CHECK(rig.state().changes == 1 && rig.state().note.empty());
  }

  // Beyond the most changes the engine tells apart, the rest is one, and that is said.
  void saysWhenThereAreMore(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    const auto text = [](std::size_t changes, std::string_view word) {
      std::string out;
      for (std::size_t i = 0; i < changes; ++i) {
        out += std::format("{} {}\nline {}\n", word, i, i);
      }
      return out;
    };
    repository.write("few.txt", text(30, "one"));
    repository.write("many.txt", text(incant::kMostChanges + 50, "one"));
    repository.commit();
    repository.write("few.txt", text(30, "two"));
    repository.write("many.txt", text(incant::kMostChanges + 50, "two"));
    Rig rig(files, capture, repository.folder);
    rig.openChanges("few.txt");
    TEST_CHECK(rig.state().changes == 30 && rig.state().note.empty());
    rig.openChanges("many.txt");
    TEST_CHECK(rig.state().changes == incant::kMostChanges);
    TEST_CHECK(rig.state().note == i18n::tr("diff-view.note.most-changes", "count", incant::kMostChanges));
  }

  // An engine that is not there offers nothing; one that does not work, or ends, says so and leaves the text.
  void managesWithoutTheEngine(::test::SceneCapture& capture) {
    const std::string real = engineProgram();
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("a.txt", "one\n");
    repository.commit();
    repository.write("a.txt", "two\n");
    repository.write("b.txt", "another\n");
    g_setenv("INCANT_ENGINE", "/nowhere/incant-engine", TRUE);
    {
      Rig rig(files, capture, repository.folder);
      rig.visit("a.txt");
      for (int i = 0; i < 40; ++i) {
        rig.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      TEST_CHECK(!rig.state().offered);
    }
    g_setenv("INCANT_ENGINE", "/bin/false", TRUE);
    {
      Rig rig(files, capture, repository.folder);
      rig.look("a.txt");
      rig.click(rig.slot().showChangesButton());
      rig.frames([&] { return rig.state().note == i18n::tr("diff-view.refused.engine"); });
      TEST_CHECK(!rig.diff->isOpen() && !rig.state().available && rig.tiles() != nullptr);
    }
    g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
    Rig rig(files, capture, repository.folder);
    rig.openChanges("a.txt");
    TEST_CHECK(::kill(incant::Engine::shared(real).value()->pid(), SIGKILL) == 0);
    // The engine says so at the next question at the latest.
    rig.diff->view()->setIgnoreBlanks(true);
    rig.frames([&] { return !rig.diff->isOpen(); });
    rig.frames([&] { return rig.offered() && rig.state().offered; });
    TEST_CHECK(rig.state().note == i18n::tr("diff-view.refused.engine") && !rig.state().available);
    // After a look at another file it gets another try, with a new engine.
    rig.look("b.txt");
    rig.openChanges("a.txt");
    TEST_CHECK(rig.state().changes == 1 && rig.state().note.empty() && engines() == 1);
  }

  // The view and the editor take turns in the slot, whichever editor the setting chooses.
  void leavesRoomForTheEditor(::test::SceneCapture& capture, bool usesEngine) {
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("a.txt", "one\n");
    repository.commit();
    repository.write("a.txt", "two\n");
    Rig rig(files, capture, repository.folder);
    rig.editor->setUsesEngine(usesEngine);
    rig.openChanges("a.txt");
    TEST_CHECK(!rig.slot().enableEditingButton().visible() || !rig.bar().shown);
    rig.click(rig.row().closeButton());
    rig.frames([&] { return rig.offered() && rig.state().available; });
    rig.click(rig.slot().enableEditingButton());
    rig.frames([&] { return rig.editor->textFocused(); });
    TEST_CHECK(rig.bar().editing && !rig.state().offered && !rig.slot().showChangesButton().visible());
    TEST_CHECK(!rig.press(XKB_KEY_F7));
    rig.click(rig.slot().stopEditingButton());
    rig.frames([&] { return rig.offered() && rig.state().available; });
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture || !luciole::test::haveGit() || !incant::findEngine(incant::EnginePlaces::fromProcess())) {
    std::println("skipped: {}", capture ? "no git or no engine" : reason);
    return 77;
  }
  luciole::test::isolateGit();
  setPalette(luciole::test::tiles::testPalette());
  offersWhatDiffers(*capture);
  opensAndCloses(*capture);
  remembersTheLayout(*capture);
  followsTheFile(*capture);
  closesWithTheFile(*capture);
  saysWhyNot(*capture);
  keepsAPress(*capture);
  dropsLateAnswers(*capture);
  showsAnyName(*capture);
  saysWhenThereAreMore(*capture);
  managesWithoutTheEngine(*capture);
  leavesRoomForTheEditor(*capture, false);
  leavesRoomForTheEditor(*capture, true);
  return 0;
}
