#include "app/drive_leaving.h"
#include "app/leaving_pages.h"
#include "app/workspace_application.h"
#include "core/deferred_call.h"
#include "platform/desktop_integration.h"
#include "wayland/wayland_connection.h"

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
  luciole::closePagesThen(
      m_leaving, std::move(pages), [this](auto page) { return unsaved(page); },
      [this](auto page, std::function<void()> resume) { return askPage(page, std::move(resume)); }, std::move(action)
  );
}

bool WorkspaceApplication::askPage(luciole::TabId page, std::function<void()> resume) {
  const auto found = m_pages.find(page);
  if (found == m_pages.end()) {
    return true;
  }
  reveal(page);
  return found->second->leave(std::move(resume));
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
           .ask = [this, page](std::function<void()> resume) { return askPage(page, std::move(resume)); }}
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
    const bool goes = luciole::proceedAfterAsking(m_model, window, tab, command, before, asks, asked);
    if (asks) {
      m_hosts.at(window)->surface.requestLayout();
      m_focused = window;
    }
    if (!goes) {
      return;
    }
    execute(window, tab, command, location);
  });
}

std::vector<luciole::TabId>
WorkspaceApplication::leavingPages(luciole::WindowId window, luciole::TabId tab, WorkspaceCommand command) const {
  return luciole::leavingPages(m_model, window, tab, command);
}

std::vector<luciole::TabId> WorkspaceApplication::windowPages(luciole::WindowId window) const {
  return luciole::windowPages(m_model, window);
}

void WorkspaceApplication::reveal(luciole::TabId page) {
  const auto window = m_model.owner(page);
  if (!window || !m_hosts.contains(*window)) {
    return;
  }
  auto& host = *m_hosts.at(*window);
  const auto from = m_focused;
  const bool elsewhere = *window != from;
  if (luciole::revealPage(m_model, *window, page)) {
    m_focused = *window;
  }
  host.surface.requestLayout();
  prepare(host);
  if (elsewhere) {
    activateFrom(from, *window);
  }
}

void WorkspaceApplication::activateFrom(luciole::WindowId from, luciole::WindowId target) {
  const auto source = m_hosts.find(from);
  if (source == m_hosts.end() || source->second->closed || !m_hosts.contains(target)) {
    return;
  }
  m_connection.extension<luciole::DesktopIntegration>().requestActivation(
      source->second->surface.wlSurface(), m_connection.lastInputSerial(), {},
      [this, target](const std::string& token) {
        if (token.empty()) {
          return;
        }
        if (const auto host = m_hosts.find(target); host != m_hosts.end() && !host->second->closed) {
          m_connection.extension<luciole::DesktopIntegration>().activate(token, host->second->surface.wlSurface());
        }
      }
  );
}

bool WorkspaceApplication::mayClose(luciole::WindowId window) {
  // A close the gate's action starts was agreed to by every page of the window.
  if (m_leaving.allowsClose(g_stopRequested != 0, std::ranges::any_of(windowPages(window), [this](auto page) {
                              return unsaved(page);
                            }))) {
    return true;
  }
  // close() is running: the questions open on the next main loop iteration.
  const std::weak_ptr<int> lifetime = m_lifetime;
  DeferredCall::callLater([this, lifetime, window] {
    if (lifetime.expired() || !m_hosts.contains(window)) {
      return;
    }
    // Asking shows the asked tab: the session keeps the one that was in front.
    const auto before = m_model.windows().at(window);
    leaveThen(windowPages(window), [this, window, before] {
      luciole::restoreSelection(m_model, window, before);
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
  // Asking shows the asked tab: the session keeps the ones that were in front.
  leaveThen(std::move(pages), [this, before = m_model.windows(), focused = m_focused] {
    for (const auto& [id, window] : before) {
      if (m_model.windows().contains(id)) {
        luciole::restoreSelection(m_model, id, window);
      }
    }
    m_focused = focused;
    g_stopRequested = 1;
  });
}
