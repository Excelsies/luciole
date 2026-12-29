#pragma once

#include "app/workspace_command.h"
#include "browser/tab_workspace.h"

#include <vector>

namespace luciole {
  // The pages a command removes, which the workspace asks about first. `page` is the page the command comes from.
  // Pane tabs: closing a pane or leaving split removes every tab on that side. Shared tabs: it removes one page and no
  // tab.
  std::vector<TabId> leavingPages(const TabWorkspace& workspace, WindowId window, TabId page, WorkspaceCommand command);
  // After the question: puts the selection and the active tab back to `before` when `restore` is set (asking moved
  // them), then reads the leaving set again. True when every page now leaving was asked, so the command may run; a tab
  // that joined the set meanwhile was not asked and the command is dropped. A page closed meanwhile only shrinks it.
  bool proceedAfterAsking(
      TabWorkspace& workspace, WindowId window, TabId page, WorkspaceCommand command, const TabWindow& before,
      bool restore, const std::vector<TabId>& asked
  );
  // Selects the tabs and focuses the page that `before` had, as far as they are still in the window.
  void restoreSelection(TabWorkspace& workspace, WindowId window, const TabWindow& before);
  // Brings a page of the window to the front for its question: its tab is selected and, as a question opens only on the
  // active page, the page is focused. Shared tabs: a page of a pair that is not focused would otherwise never ask.
  bool revealPage(TabWorkspace& workspace, WindowId window, TabId page);
  // Every page of the window, the active one first.
  std::vector<TabId> windowPages(const TabWorkspace& workspace, WindowId window);
} // namespace luciole
