#pragma once

#include "browser/action_registry.h"
#include "fs/cancel_token.h"
#include "platform/program_launcher.h"
#include "render/scene/node.h"
#include "ui/controls/context_menu.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

class PageContext;
class SubmenuController;
class WaylandConnection;

class ProgramController {
public:
  ProgramController(PageContext& page, SubmenuController& submenus, WaylandConnection& connection);
  ~ProgramController();
  void open(const luciole::ActionRequest& request, std::function<void()> openDocument);
  void run(const luciole::ActionRequest& request, bool terminal);
  void scripts(const luciole::ActionRequest& request);
  // Makes row `row` of the shown context menu, whose id is `id`, open the scripts as a submenu, to run one on this
  // file, which the page lists.
  void attachScripts(const luciole::Location& file, std::size_t row, int id);
  void closeScripts();
  void cancel();
  bool busy() const { return m_pending != 0; }

private:
  void confirm(const luciole::ActionRequest& request, luciole::PreparedProgram program);
  void launch(const luciole::ActionRequest& request, luciole::PreparedProgram program, bool terminal, bool script);
  using Menu = std::function<void(std::vector<ContextMenuControlEntry> entries, std::function<void(int id)> action)>;
  void
  showScripts(const luciole::ActionRequest& request, luciole::ScriptListing listing, bool loading, const Menu& menu);
  void openScriptsFolder(const luciole::ActionRequest& request);
  bool current(const luciole::ActionRequest& request) const;
  // The file a target names: a Recent item's own file, so it runs as from that file's folder.
  luciole::Location fileOf(const luciole::ActionTarget& target) const;
  PageContext& m_page;
  SubmenuController& m_submenus;
  WaylandConnection& m_connection;
  luciole::CancelToken m_listing, m_launch;
  std::size_t m_pending = 0;
  std::shared_ptr<int> m_lifetime = std::make_shared<int>(0);
};
