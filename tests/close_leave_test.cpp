#include "app/close_gate.h"
#include "preview_edit_rig.h"
#include "test_check.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <print>
#include <string>
#include <unistd.h>
#include <vector>

// Closing a tab, a pane or a window asks about unsaved edits first: real editors over a real folder, and the gate that
// asks them. Escape or the close button chooses nothing, so the close is given up and the edits stay.
namespace {
  using namespace luciole::test::edit;
  struct Folder {
    Files files;
    Folder() {
      files.write("a.txt", "alpha\n");
      files.write("b.txt", "beta\n");
    }
  };

  // What the application does for a close: the pages are the editors of the tab, pane or window, asked through
  // closePagesThen as WorkspaceApplication::leaveThen asks them.
  struct Close {
    luciole::CloseGate gate;
    int closed = 0;
    int resumed = 0; // pages that were answered, whatever the answer

    void ask(std::vector<Rig*> rigs) {
      std::vector<std::uint64_t> ids;
      ids.reserve(rigs.size());
      for (std::uint64_t id = 0; id < rigs.size(); ++id) {
        ids.push_back(id);
      }
      luciole::closePagesThen(
          gate, ids, [rigs](auto id) { return rigs[id]->editor->unsaved(); },
          [this, rigs](auto id, std::function<void()> resume, bool dismissCancels) {
            return rigs[id]->editor->leave(
                [this, resume = std::move(resume)] {
                  ++resumed;
                  resume();
                },
                dismissCancels
            );
          },
          [this] { ++closed; }
      );
    }
  };

  // A tab with an edit: dismissing keeps the tab and the edit, the close does not run, and the next close asks again.
  void aDismissedQuestionKeepsTheTabAndItsEdit(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    rig.edit("a.txt");
    rig.type("1");
    Close close;
    close.ask({&rig});
    rig.frames([&] { return rig.question.has_value(); });
    rig.dismiss();
    rig.frames([&] { return close.resumed == 1; });
    TEST_CHECK(close.closed == 0);
    TEST_CHECK(rig.editor->gate().editing() && rig.editor->unsaved() && !rig.question);
    TEST_CHECK(folder.files.read("a.txt") == "alpha\n");
    close.ask({&rig});
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.asks == 2 && close.closed == 0);
    rig.chooseNo();
    rig.frames([&] { return close.closed == 1; });
    TEST_CHECK(close.closed == 1 && !rig.editor->unsaved());
  }

  // A pane with two edited tabs: the first is answered Save, the second dismissed. The pane stays; the first tab keeps
  // its answer and the second its edit.
  void aDismissalOnTheSecondTabAbandonsThePaneClose(::test::SceneCapture& capture) {
    const Folder folder;
    Rig first(folder.files, capture, folder.files.folder);
    Rig second(folder.files, capture, folder.files.folder);
    first.edit("a.txt");
    first.type("1");
    second.edit("b.txt");
    second.type("2");
    Close close;
    close.ask({&first, &second});
    first.frames([&] { return first.question.has_value(); });
    first.answerSave();
    second.frames([&] { return second.question.has_value(); });
    second.dismiss();
    second.frames([&] { return close.resumed == 2; });
    TEST_CHECK(close.closed == 0);
    TEST_CHECK(!first.editor->unsaved() && folder.files.read("a.txt") == "1alpha\n");
    TEST_CHECK(second.editor->gate().editing() && second.editor->unsaved() && folder.files.read("b.txt") == "beta\n");
  }

  // Closing the window with an edited page: dismissing keeps the window, and a second dismissal does the same.
  void aDismissedQuestionKeepsTheWindow(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    rig.edit("a.txt");
    rig.type("1");
    Close close;
    for (int round = 1; round <= 2; ++round) {
      close.ask({&rig});
      rig.frames([&] { return rig.question.has_value(); });
      rig.dismiss();
      rig.frames([&] { return close.resumed == round; });
      TEST_CHECK(close.closed == 0 && rig.editor->unsaved());
    }
  }

  // A close that joins the page's own question cancels on a dismissal: the close is given up, the page's own leave
  // too, and the edit stays.
  void aCloseJoiningThePagesOwnQuestionCancels(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    rig.edit("a.txt");
    rig.type("1");
    rig.select("b.txt");
    rig.frames([&] { return rig.question.has_value(); });
    Close close;
    close.ask({&rig});
    rig.dismiss();
    rig.frames([&] { return close.resumed == 1; });
    TEST_CHECK(close.closed == 0 && rig.editor->gate().editing() && rig.editor->unsaved());
    TEST_CHECK(folder.files.read("a.txt") == "alpha\n");
    // The list and the editor agree again, so nothing reopens the question: a second Escape has nothing to discard.
    const int asked = rig.asks;
    for (int frame = 0; frame < 30; ++frame) {
      rig.frame();
    }
    TEST_CHECK(rig.asks == asked && !rig.question);
    TEST_CHECK(rig.editor->gate().editing() && rig.editor->unsaved());
    TEST_CHECK(rig.editor->file() && rig.editor->file()->basename() == "a.txt");
    const auto& selection = rig.browser.model().selection();
    TEST_CHECK(selection.selected.size() == 1);
    TEST_CHECK(selection.focused && rig.browser.model().entry(*selection.focused)->name == "a.txt");
  }

  // A dismissal gives up Stop Editing as well: when the list leads away from the file later, the keys stay with nobody,
  // as after any leave that was not the user's own stop.
  void aDismissalForgetsTheStop(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    rig.edit("a.txt");
    rig.type("1");
    Close close;
    close.ask({&rig});
    rig.frames([&] { return rig.question.has_value(); });
    rig.slot().onStopEditing();
    rig.dismiss();
    rig.frames([&] { return close.resumed == 1; });
    TEST_CHECK(close.closed == 0 && rig.editor->gate().editing() && rig.editor->unsaved());
    rig.keys.update(rig.editor->textFocused(), {}, true, luciole::KeyOwner::Clock::now());
    TEST_CHECK(rig.keys.editor());
    rig.select("b.txt");
    rig.frames([&] { return rig.question.has_value(); });
    rig.chooseNo();
    TEST_CHECK(!rig.editor->gate().editing() && rig.keys.nobody());
  }

  // The dismissal cannot put the list back on the edited file when the listing lacks it (a filter hides it): the page
  // holds its leave while the aim stays, and asks again once the aim moves to another file.
  void aDismissalHoldsTheLeaveWhileTheListingLacksTheEditedFile(::test::SceneCapture& capture) {
    const Folder folder;
    folder.files.write(".a.txt", "hidden\n");
    folder.files.write("c.txt", "gamma\n");
    Rig rig(folder.files, capture, folder.files.folder);
    rig.browser.model().setFilter(luciole::FilterOptions{.showHidden = true, .text = {}, .showBackups = true});
    rig.edit(".a.txt");
    rig.type("1");
    rig.select("b.txt");
    rig.frames([&] { return rig.question.has_value(); });
    Close close;
    close.ask({&rig});
    rig.browser.model().setFilter(luciole::FilterOptions{}); // the edited file leaves the listing
    rig.dismiss();
    rig.frames([&] { return close.resumed == 1; });
    TEST_CHECK(close.closed == 0 && rig.editor->gate().editing() && rig.editor->unsaved());
    const int asked = rig.asks;
    for (int frame = 0; frame < 30; ++frame) {
      rig.frame();
    }
    TEST_CHECK(rig.asks == asked && !rig.question);
    TEST_CHECK(rig.editor->gate().editing() && rig.editor->unsaved());
    TEST_CHECK(rig.editor->file() && rig.editor->file()->basename() == ".a.txt");
    TEST_CHECK(folder.files.read(".a.txt") == "hidden\n");
    // Another aim clears the hold: the page's own question opens, once.
    rig.select("c.txt");
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.asks == asked + 1);
    for (int frame = 0; frame < 30; ++frame) {
      rig.frame();
    }
    TEST_CHECK(rig.asks == asked + 1 && rig.question.has_value());
  }

  // The hold ends with the edit it was for: after a dismissal the user saves and stops editing, and the next edit,
  // left for the file the old hold remembered, asks at once.
  void aHoldEndsWhenTheEditingEnds(::test::SceneCapture& capture) {
    const Folder folder;
    folder.files.write(".a.txt", "hidden\n");
    folder.files.write("c.txt", "gamma\n");
    Rig rig(folder.files, capture, folder.files.folder);
    rig.browser.model().setFilter(luciole::FilterOptions{.showHidden = true, .text = {}, .showBackups = true});
    rig.edit(".a.txt");
    rig.type("1");
    rig.select("b.txt");
    rig.frames([&] { return rig.question.has_value(); });
    Close close;
    close.ask({&rig});
    rig.browser.model().setFilter(luciole::FilterOptions{});
    rig.dismiss();
    rig.frames([&] { return close.resumed == 1; });
    for (int frame = 0; frame < 10; ++frame) {
      rig.frame();
    }
    rig.saveKeys();
    rig.click(rig.slot().stopEditingButton());
    rig.frames([&] { return !rig.editor->gate().editing(); });
    rig.edit("c.txt");
    rig.type("2");
    rig.select("b.txt");
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.question.has_value() && rig.editor->unsaved());
  }

  // The hold ends when the list aims at the edited file again: leaving it for the file aimed at before asks.
  void aHoldEndsWhenTheAimReturnsToTheEditedFile(::test::SceneCapture& capture) {
    const Folder folder;
    folder.files.write(".a.txt", "hidden\n");
    Rig rig(folder.files, capture, folder.files.folder);
    rig.browser.model().setFilter(luciole::FilterOptions{.showHidden = true, .text = {}, .showBackups = true});
    rig.edit(".a.txt");
    rig.type("1");
    rig.select("b.txt");
    rig.frames([&] { return rig.question.has_value(); });
    Close close;
    close.ask({&rig});
    rig.browser.model().setFilter(luciole::FilterOptions{});
    rig.dismiss();
    rig.frames([&] { return close.resumed == 1; });
    for (int frame = 0; frame < 10; ++frame) {
      rig.frame();
    }
    rig.browser.model().setFilter(luciole::FilterOptions{.showHidden = true, .text = {}, .showBackups = true});
    rig.select(".a.txt");
    for (int frame = 0; frame < 10; ++frame) {
      rig.frame();
    }
    TEST_CHECK(!rig.question && rig.editor->gate().editing());
    rig.select("b.txt");
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.question.has_value() && rig.editor->unsaved());
  }

  // The window's close button: the window asks first and closes on the action, which the gate lets through without
  // asking again; a dismissal keeps the window and the edit, and the next press asks again.
  void aWindowCloseAsksOnceAndADismissalKeepsTheWindow(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    rig.edit("a.txt");
    rig.type("1");
    Close close;
    const auto press = [&] { // WindowSurface::close with the guard WorkspaceApplication::mayClose installs
      if (close.gate.allowsClose(false, rig.editor->unsaved())) {
        return true;
      }
      close.ask({&rig});
      return false;
    };
    TEST_CHECK(!press());
    rig.frames([&] { return rig.question.has_value(); });
    rig.dismiss();
    rig.frames([&] { return close.resumed == 1; });
    TEST_CHECK(close.closed == 0 && rig.editor->unsaved() && rig.editor->gate().editing());
    TEST_CHECK(!press());
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.asks == 2);
    rig.chooseNo();
    rig.frames([&] { return close.closed == 1; });
    TEST_CHECK(!rig.editor->unsaved() && press());
  }

  // Quit asks every window's pages: a dismissal on the second window's page keeps the application running.
  void aDismissedQuestionCancelsTheQuit(::test::SceneCapture& capture) {
    const Folder folder;
    Rig first(folder.files, capture, folder.files.folder);
    Rig second(folder.files, capture, folder.files.folder);
    first.edit("a.txt");
    first.type("1");
    second.edit("b.txt");
    second.type("2");
    Close close; // closed counts g_stopRequested = 1
    close.ask({&first, &second});
    first.frames([&] { return first.question.has_value(); });
    first.chooseNo();
    second.frames([&] { return second.question.has_value(); });
    second.dismiss();
    second.frames([&] { return close.resumed == 2; });
    TEST_CHECK(close.closed == 0 && second.editor->unsaved());
  }

  // Nothing unsaved: the action runs at once.
  void aCloseWithoutEditsRunsAtOnce(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    Close close;
    close.ask({&rig});
    TEST_CHECK(close.closed == 1 && close.resumed == 0);
  }
} // namespace

int main() {
  if (::geteuid() == 0) {
    return 77;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  aDismissedQuestionKeepsTheTabAndItsEdit(*capture);
  aDismissalOnTheSecondTabAbandonsThePaneClose(*capture);
  aDismissedQuestionKeepsTheWindow(*capture);
  aCloseJoiningThePagesOwnQuestionCancels(*capture);
  aDismissalForgetsTheStop(*capture);
  aDismissalHoldsTheLeaveWhileTheListingLacksTheEditedFile(*capture);
  aHoldEndsWhenTheEditingEnds(*capture);
  aHoldEndsWhenTheAimReturnsToTheEditedFile(*capture);
  aWindowCloseAsksOnceAndADismissalKeepsTheWindow(*capture);
  aDismissedQuestionCancelsTheQuit(*capture);
  aCloseWithoutEditsRunsAtOnce(*capture);
  std::println("close-leave: all checks passed");
  return 0;
}
