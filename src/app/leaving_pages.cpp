#include "app/leaving_pages.h"

#include <algorithm>

namespace {
  std::vector<luciole::TabId> pagesOf(const luciole::TabWorkspace& workspace, const std::vector<luciole::TabId>& tabs) {
    std::vector<luciole::TabId> pages;
    for (const auto tab : tabs) {
      const auto pair = workspace.layout(tab).pages();
      pages.insert(pages.end(), pair.begin(), pair.end());
    }
    return pages;
  }
} // namespace

std::vector<luciole::TabId>
luciole::leavingPages(const TabWorkspace& workspace, WindowId window, TabId page, WorkspaceCommand command) {
  const auto found = workspace.windows().find(window);
  if (found == workspace.windows().end() || workspace.owner(page) != window) {
    return {};
  }
  const auto& record = found->second;
  const auto index = record.paneFor(workspace.tabFor(page));
  switch (command) {
  case WorkspaceCommand::Close:
    return workspace.layout(page).pages();
  case WorkspaceCommand::ClosePane: {
    if (record.hasPaneTabs()) {
      // closePane acts only on the selected tab of a pane, and closes every tab of that pane.
      return record.panes[*index].selected == page ? pagesOf(workspace, record.panes[*index].tabs)
                                                   : std::vector<TabId>{};
    }
    // Shared tabs: the pane's page goes, its tab stays with the other page.
    const auto shown = workspace.visible(record);
    return shown.secondary && (page == shown.primary || page == shown.secondary) ? std::vector<TabId>{page}
                                                                                 : std::vector<TabId>{};
  }
  case WorkspaceCommand::Split: {
    if (record.hasPaneTabs()) {
      return pagesOf(workspace, record.panes[1 - *index].tabs);
    }
    // The command selects the tab, which focuses the pair's active page, and drops the other page.
    const auto pair = workspace.layout(page);
    if (pair.secondary) {
      return {pair.active == pair.primary ? pair.secondary : pair.primary};
    }
    return {};
  }
  default:
    // Detach and MoveWindow carry the pages, with their Workbench session and editor, to the other window.
    return {};
  }
}

void luciole::restoreSelection(TabWorkspace& workspace, WindowId window, const TabWindow& before) {
  for (const auto& pane : before.panes) {
    if (pane.selected && workspace.owner(pane.selected) == window) {
      workspace.select(window, pane.selected);
    }
  }
  // The old active tab may be gone; then the focus goes to the selected tab of its pane, else of the other pane, the
  // order the model itself uses after a close.
  if (!workspace.focus(window, before.active)) {
    for (const auto index : {before.activeIndex(), 1 - before.activeIndex()}) {
      const auto selected = index < before.panes.size() ? before.panes[index].selected : TabId{0};
      if (selected && workspace.owner(selected) == window && workspace.focus(window, selected)) {
        break;
      }
    }
  }
}

bool luciole::proceedAfterAsking(
    TabWorkspace& workspace, WindowId window, TabId page, WorkspaceCommand command, const TabWindow& before,
    bool restore, const std::vector<TabId>& asked
) {
  if (restore) {
    restoreSelection(workspace, window, before);
  }
  // Read after the selection is back, as asking moved it.
  const auto now = leavingPages(workspace, window, page, command);
  return std::ranges::all_of(now, [&asked](auto leaving) { return std::ranges::contains(asked, leaving); });
}

bool luciole::revealPage(TabWorkspace& workspace, WindowId window, TabId page) {
  return workspace.select(window, page) && workspace.focus(window, page);
}

std::vector<luciole::TabId> luciole::windowPages(const TabWorkspace& workspace, WindowId window) {
  const auto found = workspace.windows().find(window);
  if (found == workspace.windows().end()) {
    return {};
  }
  std::vector<TabId> pages;
  for (const auto& pane : found->second.panes) {
    const auto more = pagesOf(workspace, pane.tabs);
    pages.insert(pages.end(), more.begin(), more.end());
  }
  std::ranges::stable_partition(pages, [active = found->second.active](auto page) { return page == active; });
  return pages;
}
