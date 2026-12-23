#include "app/drive_leaving.h"
#include "app/workspace_application.h"
#include "core/deferred_call.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

bool WorkspaceApplication::unsaved(luciole::TabId page) const {
  const auto found = m_pages.find(page);
  return found != m_pages.end() && found->second->unsaved();
}

void WorkspaceApplication::leaveThen(std::vector<luciole::TabId> pages, std::function<void()> action) {
  // Nothing to ask: the action runs now, also while another request waits.
  if (std::ranges::none_of(pages, [this](auto page) { return unsaved(page); })) {
    action();
    return;
  }
  std::vector<luciole::CloseGate::Page> asked;
  asked.reserve(pages.size());
  for (const auto page : pages) {
    asked.push_back(
        {.unsaved = [this, page] { return unsaved(page); },
         .ask = [this, page](std::function<void()> resume) { return askPage(page, std::move(resume), false); }}
    );
  }
  m_leaving.request(std::move(asked), std::move(action));
}

bool WorkspaceApplication::askPage(luciole::TabId page, std::function<void()> resume, bool dismissCancels) {
  const auto found = m_pages.find(page);
  if (found == m_pages.end()) {
    return true;
  }
  reveal(page);
  return found->second->leave(std::move(resume), dismissCancels);
}

void WorkspaceApplication::askBeforeDriveLeave(
    const luciole::Location& root, std::function<void()> action, OperationHub::DriveLeaveAbandoned abandoned
) {
  // The focused window's pages first, then those of the other windows.
  auto windows = std::vector<luciole::WindowId>{};
  for (const auto& [id, record] : m_model.windows()) {
    (void)record;
    windows.push_back(id);
  }
  std::ranges::stable_partition(windows, [this](auto id) { return id == m_focused; });
  std::vector<luciole::DriveEditor> editors;
  for (const auto window : windows) {
    for (const auto page : windowPages(window)) {
      editors.push_back(
          {.unsavedIn =
               [this, page](const luciole::Location& drive) {
                 const auto found = m_pages.find(page);
                 return found != m_pages.end() && found->second->workbench().unsavedIn(drive);
               },
           .ask = [this, page](std::function<void()> resume) { return askPage(page, std::move(resume), true); }}
      );
    }
  }
  luciole::leaveDriveThen(m_leaving, root, std::move(editors), std::move(action), std::move(abandoned));
}

void WorkspaceApplication::executeAsked(
    luciole::WindowId window, luciole::TabId tab, WorkspaceCommand command, std::optional<luciole::Location> location
) {
  // Asking selects each page's tab in its pane; the command acts on the panes as they were, so the selected tab of
  // both panes and the active tab come back before it runs.
  const auto before = m_model.windows().at(window);
  auto pages = leavingPages(window, tab, command);
  const bool asks = std::ranges::any_of(pages, [this](auto page) { return unsaved(page); });
  auto asked = pages;
  leaveThen(std::move(pages), [this, window, tab, command, location = std::move(location), before, asks, asked] {
    if (m_model.owner(tab) != window) {
      return;
    }
    // A tab that joined the set while the question was open was not asked: the command is dropped, not run.
    const auto now = leavingPages(window, tab, command);
    if (!std::ranges::all_of(now, [&asked](auto page) { return std::ranges::contains(asked, page); })) {
      return;
    }
    if (asks) {
      for (const auto& pane : before.panes) {
        if (pane.selected && m_model.owner(pane.selected) == window) {
          select(window, pane.selected);
        }
      }
      // The old active tab may be gone; then the focus goes to the selected tab of its pane, else of the other
      // pane, the order the model itself uses after a close.
      if (!m_model.focus(window, before.active)) {
        for (const auto index : {before.activeIndex(), 1 - before.activeIndex()}) {
          const auto selected = index < before.panes.size() ? before.panes[index].selected : luciole::TabId{0};
          if (selected && m_model.owner(selected) == window && m_model.focus(window, selected)) {
            break;
          }
        }
      }
    }
    execute(window, tab, command, location);
  });
}

std::vector<luciole::TabId>
WorkspaceApplication::leavingPages(luciole::WindowId window, luciole::TabId tab, WorkspaceCommand command) const {
  const auto& record = m_model.windows().at(window);
  const auto index = record.paneFor(tab);
  if (!index) {
    return {};
  }
  switch (command) {
  case WorkspaceCommand::Close:
    return {tab};
  case WorkspaceCommand::ClosePane:
    // closePane acts only on the selected tab of a pane of a split window, and closes every tab of that pane.
    if (record.split() && record.panes[*index].selected == tab) {
      return record.panes[*index].tabs;
    }
    return {};
  case WorkspaceCommand::Split:
    // Leaving split view keeps the pane of `tab` and closes every tab of the other.
    if (record.split()) {
      return record.panes[1 - *index].tabs;
    }
    return {};
  default:
    // Detach and MoveWindow carry the pages, with their Workbench session and editor, to the other window.
    return {};
  }
}

std::vector<luciole::TabId> WorkspaceApplication::windowPages(luciole::WindowId window) const {
  const auto found = m_model.windows().find(window);
  if (found == m_model.windows().end()) {
    return {};
  }
  std::vector<luciole::TabId> pages;
  for (const auto& pane : found->second.panes) {
    pages.insert(pages.end(), pane.tabs.begin(), pane.tabs.end());
  }
  std::ranges::stable_partition(pages, [active = found->second.active](auto page) { return page == active; });
  return pages;
}

void WorkspaceApplication::reveal(luciole::TabId page) {
  const auto window = m_model.owner(page);
  if (!window || !m_hosts.contains(*window)) {
    return;
  }
  auto& host = *m_hosts.at(*window);
  const bool elsewhere = *window != m_focused;
  select(*window, page);
  host.surface.requestLayout();
  prepare(host);
  if (elsewhere) {
    m_connection.activateSurface(host.surface.wlSurface());
  }
}

bool WorkspaceApplication::mayClose(luciole::WindowId window) {
  // A close the gate's action starts was agreed to by every page of the window.
  if (g_stopRequested || m_leaving.acting() || std::ranges::none_of(windowPages(window), [this](auto page) {
        return unsaved(page);
      })) {
    return true;
  }
  // close() is running: the questions open on the next main loop iteration.
  const std::weak_ptr<int> lifetime = m_lifetime;
  DeferredCall::callLater([this, lifetime, window] {
    if (lifetime.expired() || !m_hosts.contains(window)) {
      return;
    }
    leaveThen(windowPages(window), [this, window] {
      if (const auto host = m_hosts.find(window); host != m_hosts.end()) {
        host->second->surface.close();
      }
    });
  });
  return false;
}

void WorkspaceApplication::quit() {
  auto pages = windowPages(m_focused);
  for (const auto& [id, host] : m_hosts) {
    (void)host;
    if (id != m_focused) {
      const auto more = windowPages(id);
      pages.insert(pages.end(), more.begin(), more.end());
    }
  }
  leaveThen(std::move(pages), [] { g_stopRequested = 1; });
}
