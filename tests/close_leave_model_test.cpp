#include "app/leaving_pages.h"
#include "app/workspace_command.h"
#include "browser/tab_workspace.h"
#include "test_check.h"

#include <algorithm>
#include <print>
#include <vector>

// Which pages a close or a leave asks about, from the model alone: no window, so it runs as the superuser too.
namespace {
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

  // What the command then does, so the sets above are the pages that really go: asked first, then run on a copy.
  void matchesModel() {
    for (const bool perPane : {false, true}) {
      for (const auto command : {WorkspaceCommand::ClosePane, WorkspaceCommand::Split}) {
        luciole::TabWorkspace workspace;
        workspace.setTabsPerPane(perPane);
        const auto window = workspace.addWindow();
        const auto a = workspace.addTab(window);
        const auto b = workspace.addTab(window);
        const auto s = workspace.addPane(window);
        const auto t = perPane ? workspace.addTab(window) : s;
        const Pages all = perPane ? Pages{a, b, s, t} : Pages{a, b, s};
        const auto asked = sorted(luciole::leavingPages(workspace, window, t, command));
        TEST_CHECK(command == WorkspaceCommand::ClosePane ? workspace.closePane(window, t) : workspace.unsplit(window));
        Pages gone;
        for (const auto page : all) {
          if (!workspace.owner(page)) {
            gone.push_back(page);
          }
        }
        TEST_CHECK(!asked.empty() && asked == sorted(gone));
      }
    }
  }

  // The question selects the pages it asks about; the command is judged on the set as it stands after the answer, with
  // the selection back. `asked` is what the question covered.
  bool goesAhead(
      luciole::TabWorkspace& workspace, luciole::WindowId window, TabId page, WorkspaceCommand command,
      const luciole::TabWindow& before, const Pages& asked
  ) {
    return luciole::proceedAfterAsking(workspace, window, page, command, before, true, asked);
  }

  void answeredPaneTabs() {
    luciole::TabWorkspace workspace;
    const auto window = workspace.addWindow();
    const auto a = workspace.addTab(window);
    const auto b = workspace.addTab(window);
    workspace.addPane(window);
    TEST_CHECK(workspace.select(window, a));
    const auto before = workspace.windows().at(window);
    const auto asked = luciole::leavingPages(workspace, window, a, WorkspaceCommand::ClosePane);
    TEST_CHECK(asked == Pages({a, b}));
    // Asking about b selects it, so read before the restore the set is empty.
    TEST_CHECK(workspace.select(window, b));
    TEST_CHECK(goesAhead(workspace, window, a, WorkspaceCommand::ClosePane, before, asked));
    TEST_CHECK(workspace.windows().at(window).panes[0].selected == a);
    // A tab opened in the leaving pane meanwhile was not asked: dropped.
    const auto e = workspace.addTab(window, false, a);
    TEST_CHECK(workspace.select(window, b));
    TEST_CHECK(!goesAhead(workspace, window, a, WorkspaceCommand::ClosePane, before, asked));
    // The set shrinks when a page closes meanwhile: it still goes ahead.
    TEST_CHECK(workspace.close(e));
    TEST_CHECK(workspace.close(b));
    TEST_CHECK(goesAhead(workspace, window, a, WorkspaceCommand::ClosePane, before, asked));
  }

  void answeredSharedTabs() {
    luciole::TabWorkspace workspace;
    workspace.setTabsPerPane(false);
    const auto window = workspace.addWindow();
    workspace.addTab(window);
    const auto b = workspace.addTab(window);
    const auto s = workspace.addPane(window);
    // Leave split from b with s active drops b only; the question focuses b.
    auto before = workspace.windows().at(window);
    auto asked = luciole::leavingPages(workspace, window, b, WorkspaceCommand::Split);
    TEST_CHECK(asked == Pages({b}));
    TEST_CHECK(workspace.focus(window, b));
    TEST_CHECK(luciole::leavingPages(workspace, window, b, WorkspaceCommand::Split) == Pages({s}));
    TEST_CHECK(goesAhead(workspace, window, b, WorkspaceCommand::Split, before, asked));
    // A pair that forms around the tab being closed brings a page that was not asked: dropped.
    luciole::TabWorkspace other;
    other.setTabsPerPane(false);
    const auto w2 = other.addWindow();
    const auto only = other.addTab(w2);
    before = other.windows().at(w2);
    asked = luciole::leavingPages(other, w2, only, WorkspaceCommand::Close);
    TEST_CHECK(asked == Pages({only}));
    const auto paired = other.addPane(w2);
    TEST_CHECK(!goesAhead(other, w2, only, WorkspaceCommand::Close, before, asked));
    // The set shrinks when the pair's page closes meanwhile: it still goes ahead.
    asked = luciole::leavingPages(other, w2, only, WorkspaceCommand::Close);
    TEST_CHECK(asked == Pages({only, paired}));
    TEST_CHECK(other.closePane(w2, paired));
    TEST_CHECK(goesAhead(other, w2, only, WorkspaceCommand::Close, before, asked));
  }

  // Leave Split with the edit on the pair's page that is not focused: the question opens on the active page only, so
  // asking reveals the page first. No answers and the split goes, the question dismissed leaves it split.
  void editedInactivePageOfAPair() {
    for (const bool perPane : {false, true}) {
      luciole::TabWorkspace workspace;
      workspace.setTabsPerPane(perPane);
      const auto window = workspace.addWindow();
      workspace.addTab(window);
      const auto b = workspace.addTab(window);
      const auto s = workspace.addPane(window);
      TEST_CHECK(workspace.focus(window, b));
      TEST_CHECK(workspace.select(window, b));
      const auto before = workspace.windows().at(window);
      const auto asked = luciole::leavingPages(workspace, window, b, WorkspaceCommand::Split);
      TEST_CHECK(!asked.empty() && std::ranges::contains(asked, s));
      TEST_CHECK(luciole::revealPage(workspace, window, s));
      TEST_CHECK(workspace.windows().at(window).active == s);
      // Dismissed: cancel calls nothing, so the revealed state stays: the pair is intact and the asked page is
      // active and selected.
      const auto& cancelled = workspace.windows().at(window);
      TEST_CHECK(workspace.owner(b) == window && workspace.owner(s) == window);
      TEST_CHECK(cancelled.active == s && cancelled.active != before.active);
      // Shared tabs select the tab that owns the pair, per-pane tabs select the page itself.
      TEST_CHECK(cancelled.activePane().selected == (perPane ? s : b));
      const auto shown = workspace.visible(cancelled);
      TEST_CHECK(shown.primary == b && shown.secondary == s && shown.active == s);
      TEST_CHECK(cancelled.hasPaneTabs() == perPane);
      // Answered No: the selection is back, the command runs and removes the asked page.
      TEST_CHECK(goesAhead(workspace, window, b, WorkspaceCommand::Split, before, asked));
      TEST_CHECK(workspace.unsplit(window) && !workspace.owner(s));
    }
  }
} // namespace

int main() {
  paneTabs();
  sharedTabs();
  matchesModel();
  answeredPaneTabs();
  answeredSharedTabs();
  editedInactivePageOfAPair();
  std::println("close-leave-model: all checks passed");
  return 0;
}
