#include "app/close_gate.h"
#include "app/leaving_pages.h"
#include "browser/tab_workspace.h"
#include "preview_edit_rig.h"
#include "test_check.h"

#include <algorithm>
#include <memory>
#include <print>
#include <string>
#include <unistd.h>
#include <vector>

// Closing a tab, a pane or a window asks about unsaved edits first: real editors over a real folder, and the gate that
// asks them. Escape or the close button chooses nothing, so the close is given up and the edits stay.
namespace {
  using namespace luciole::test::edit;
  using luciole::TabId;
  using Pages = std::vector<TabId>;

  Pages sorted(Pages pages) {
    std::ranges::sort(pages);
    return pages;
  }

  // Pane tabs: closing a pane or leaving split closes every tab on that side; a tab close closes one tab.
  void paneTabs() {
    luciole::TabWorkspace workspace;
    const auto window = workspace.addWindow();
    const auto a = workspace.addTab(window);
    const auto b = workspace.addTab(window);
    const auto c = workspace.addPane(window);
    const auto d = workspace.addTab(window);
    TEST_CHECK(workspace.select(window, a));
    TEST_CHECK(luciole::leavingPages(workspace, window, a, WorkspaceCommand::Close) == Pages({a}));
    TEST_CHECK(luciole::leavingPages(workspace, window, a, WorkspaceCommand::ClosePane) == Pages({a, b}));
    TEST_CHECK(luciole::leavingPages(workspace, window, b, WorkspaceCommand::ClosePane).empty());
    TEST_CHECK(luciole::leavingPages(workspace, window, a, WorkspaceCommand::Split) == Pages({c, d}));
    TEST_CHECK(luciole::leavingPages(workspace, window, d, WorkspaceCommand::Split) == Pages({a, b}));
    TEST_CHECK(luciole::leavingPages(workspace, window, a, WorkspaceCommand::Detach).empty());
    TEST_CHECK(sorted(luciole::windowPages(workspace, window)) == Pages({a, b, c, d}));
  }

  // Shared tabs: a tab owns two pages; closing a pane drops that page only, and a tab close drops both.
  void sharedTabs() {
    luciole::TabWorkspace workspace;
    workspace.setTabsPerPane(false);
    const auto window = workspace.addWindow();
    const auto a = workspace.addTab(window);
    const auto b = workspace.addTab(window);
    const auto s = workspace.addPane(window);
    TEST_CHECK(workspace.layout(b).secondary == s && workspace.windows().at(window).active == s);
    // A tab close, asked on either page, closes both pages; the other tab stays.
    TEST_CHECK(luciole::leavingPages(workspace, window, s, WorkspaceCommand::Close) == Pages({b, s}));
    TEST_CHECK(luciole::leavingPages(workspace, window, b, WorkspaceCommand::Close) == Pages({b, s}));
    TEST_CHECK(luciole::leavingPages(workspace, window, a, WorkspaceCommand::Close) == Pages({a}));
    // Closing a pane drops only that pane's page, and only for a page that is shown.
    TEST_CHECK(luciole::leavingPages(workspace, window, s, WorkspaceCommand::ClosePane) == Pages({s}));
    TEST_CHECK(luciole::leavingPages(workspace, window, b, WorkspaceCommand::ClosePane) == Pages({b}));
    TEST_CHECK(luciole::leavingPages(workspace, window, a, WorkspaceCommand::ClosePane).empty());
    // Leaving split keeps the active page of the pair and drops the other, as the command does.
    TEST_CHECK(luciole::leavingPages(workspace, window, b, WorkspaceCommand::Split) == Pages({b}));
    TEST_CHECK(luciole::leavingPages(workspace, window, s, WorkspaceCommand::Split) == Pages({b}));
    TEST_CHECK(workspace.focus(window, b));
    TEST_CHECK(luciole::leavingPages(workspace, window, s, WorkspaceCommand::Split) == Pages({s}));
    // A tab without a pair has nothing to leave: the command opens a pane instead.
    TEST_CHECK(luciole::leavingPages(workspace, window, a, WorkspaceCommand::Split).empty());
    TEST_CHECK(luciole::leavingPages(workspace, window, b, WorkspaceCommand::Detach).empty());
    // Every page of the window is asked at a window close, the pages of a pair included, the active page first.
    const auto all = luciole::windowPages(workspace, window);
    TEST_CHECK(all.size() == 3 && all.front() == b && sorted(all) == Pages({a, b, s}));
  }

  // What the command then does, so the sets above are the pages that really go.
  void matchesModel() {
    luciole::TabWorkspace workspace;
    workspace.setTabsPerPane(false);
    const auto window = workspace.addWindow();
    const auto a = workspace.addTab(window);
    const auto s = workspace.addPane(window);
    const auto asked = luciole::leavingPages(workspace, window, s, WorkspaceCommand::ClosePane);
    TEST_CHECK(workspace.closePane(window, s));
    TEST_CHECK(asked == Pages({s}) && !workspace.owner(s) && workspace.owner(a) == window);
    TEST_CHECK(workspace.closed().empty() && workspace.windows().at(window).tabCount() == 1);
  }

  struct Folder {
    Files files;
    Folder() {
      files.write("a.txt", "alpha\n");
      files.write("b.txt", "beta\n");
    }
  };

  luciole::CloseGate::Page pageOf(Rig& rig) {
    return luciole::closingPage(
        [&rig] { return rig.editor->unsaved(); },
        [&rig](std::function<void()> resume, bool dismissCancels) {
          return rig.editor->leave(std::move(resume), dismissCancels);
        }
    );
  }

  struct Close {
    luciole::CloseGate gate;
    int closed = 0;
    std::vector<luciole::CloseGate::Abandon> abandoned;

    void ask(std::vector<luciole::CloseGate::Page> pages) {
      gate.request(
          std::move(pages), [this] { ++closed; },
          [this](luciole::CloseGate::Abandon reason) { abandoned.push_back(reason); }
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
    close.ask({pageOf(rig)});
    rig.frames([&] { return rig.question.has_value(); });
    rig.dismiss();
    rig.frames([&] { return !close.abandoned.empty(); });
    TEST_CHECK(close.closed == 0 && close.abandoned.size() == 1);
    TEST_CHECK(close.abandoned.front() == luciole::CloseGate::Abandon::Kept);
    TEST_CHECK(rig.editor->gate().editing() && rig.editor->unsaved() && !rig.question);
    TEST_CHECK(folder.files.read("a.txt") == "alpha\n");
    close.ask({pageOf(rig)});
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.asks == 2 && close.closed == 0);
    rig.chooseNo();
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
    close.ask({pageOf(first), pageOf(second)});
    first.frames([&] { return first.question.has_value(); });
    first.answerSave();
    second.frames([&] { return second.question.has_value(); });
    second.dismiss();
    second.frames([&] { return !close.abandoned.empty(); });
    TEST_CHECK(close.closed == 0 && close.abandoned.size() == 1);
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
      close.ask({pageOf(rig)});
      rig.frames([&] { return rig.question.has_value(); });
      rig.dismiss();
      rig.frames([&] { return static_cast<int>(close.abandoned.size()) == round; });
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
    close.ask({pageOf(rig)});
    rig.dismiss();
    rig.frames([&] { return !close.abandoned.empty(); });
    TEST_CHECK(close.closed == 0 && rig.editor->gate().editing() && rig.editor->unsaved());
    TEST_CHECK(folder.files.read("a.txt") == "alpha\n");
  }
} // namespace

int main() {
  paneTabs();
  sharedTabs();
  matchesModel();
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
  std::println("close-leave: all checks passed");
  return 0;
}
