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
} // namespace

int main() {
  paneTabs();
  sharedTabs();
  matchesModel();
  std::println("close-leave-model: all checks passed");
  return 0;
}
