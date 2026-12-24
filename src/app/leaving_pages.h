#pragma once

#include "app/workspace_command.h"
#include "browser/tab_workspace.h"

#include <vector>

namespace luciole {
  // The pages a command removes, which the workspace asks about first. `page` is the page the command comes from.
  // Pane tabs: closing a pane or leaving split removes every tab on that side. Shared tabs: it removes one page and no
  // tab.
  std::vector<TabId> leavingPages(const TabWorkspace& workspace, WindowId window, TabId page, WorkspaceCommand command);
  // Every page of the window, the active one first.
  std::vector<TabId> windowPages(const TabWorkspace& workspace, WindowId window);
} // namespace luciole
