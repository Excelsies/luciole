#pragma once

#include "app/page/preview_diff_controller.h"
#include "git_repository.h"
#include "incant/engine_path.h"
#include "preview_edit_rig.h"
#include "ui/controls/diff_view.h"
#include "ui/controls/segmented.h"
#include "ui/workbench/column_preview_changes.h"

#include <fstream>
#include <iterator>

// A mounted Workbench session over a real git repository, whose column preview shows the changes of its text files as a
// page does.
namespace luciole::test::changes {
  using edit::Files;
  using edit::keepForViewing;

  inline std::string numbered(int first, int last) {
    std::string out;
    for (int i = first; i < last; ++i) {
      out += std::format("line {}\n", i);
    }
    return out;
  }

  // Engines this process started that still run.
  inline int engines() {
    int count = 0;
    for (const auto& thread : std::filesystem::directory_iterator("/proc/self/task")) {
      std::ifstream children(thread.path() / "children");
      for (std::istream_iterator<int> pid(children), end; pid != end; ++pid) {
        std::ifstream stat("/proc/" + std::to_string(*pid) + "/stat");
        const std::string line((std::istreambuf_iterator<char>(stat)), {});
        count += line.contains("(incant-engine)") && !line.contains(") Z ") ? 1 : 0;
      }
    }
    return count;
  }

  struct Rig : edit::Rig {
    std::unique_ptr<PreviewDiffController> diff;
    std::vector<bool> chosen; // layouts to save
    bool typing = false;

    Rig(const Files& fixture, ::test::SceneCapture& capture, const std::filesystem::path& folder)
        : edit::Rig(fixture, capture, folder),
          diff(
              std::make_unique<PreviewDiffController>(PreviewDiffController::Hooks{
                  .frameNeeded = [this] { ++frameRequests; },
                  .modifiers = [] { return 0U; },
                  .clipboard = &clipboard,
                  .focused = [this](const InputArea& area) { return dispatcher.focusedArea() == &area; },
                  .focus = [this](InputArea& area) { dispatcher.setFocus(&area); },
                  .focusList = [this] { dispatcher.setFocus(listFocus); },
                  .layoutChosen = [this](bool sideBySide) { chosen.push_back(sideBySide); },
              })
          ) {
      preview->setChanges(*diff);
    }
    ~Rig() { unmount(); } // before the controller of this rig goes

    const ColumnPreviewChanges& state() const { return slot().changes(); }
    ColumnPreviewChangesRow& row() const { return slot().changesRow(); }
    DiffView* view() const { return dynamic_cast<DiffView*>(slot().content()); }

    // Selects `name` and frames until its text shows and git has answered for it.
    void look(std::string_view name) {
      visit(name);
      frames([this] { return state().offered; });
    }
    void settle() {
      frames([this] { return view() != nullptr && view()->settled(); });
      frame();
    }
    void openChanges(std::string_view name) {
      look(name);
      TEST_CHECK(state().available && !state().open);
      click(slot().showChangesButton());
      settle();
      TEST_CHECK(state().open && diff->isOpen());
    }
    bool press(std::uint32_t sym, std::uint32_t modifiers = 0) {
      const bool taken = diff->key({.sym = sym, .utf32 = 0, .modifiers = modifiers, .pressed = true}, typing);
      frame();
      return taken;
    }
    bool within(const Node& node) const {
      float x = 0;
      float y = 0;
      float left = 0;
      float top = 0;
      Node::absolutePosition(&node, x, y);
      Node::absolutePosition(&slot(), left, top);
      return node.width() > 0
          && x >= left - 0.5F
          && x + node.width() <= left + slot().width() + 0.5F
          && y >= top
          && y + node.height() <= top + slot().height();
    }
  };
} // namespace luciole::test::changes
