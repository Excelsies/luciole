#include "incant/engine_path.h"
#include "preview_edit_rig.h"
#include "scene_capture.h"
#include "test_check.h"
#include "ui/controls/code_editor_view.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/markdown_view.h"
#include "ui/controls/text_tile_view.h"
#include "ui/style.h"
#include "ui/workbench/column_preview_card.h"

#include <print>
#include <string>

// The text engine's editor looks like the editor of Luciole's own: the same page card at the same place, the same
// first line, and a menu of the same kind as the app's.
namespace {
  using namespace luciole;
  using namespace luciole::test::edit;

  struct Folder {
    Files files;
    Folder() {
      std::string many;
      for (int line = 0; line < 200; ++line) {
        many += "a line of the text\n";
      }
      files.write("note.txt", many);
      files.write("note.md", "# Notes\n\nA paragraph.\n");
    }
  };

  struct Box {
    float x = 0;
    float y = 0;
    float width = 0;
    float height = 0;
  };

  Box boxOf(const Node& node) {
    Box out{.x = 0, .y = 0, .width = node.width(), .height = node.height()};
    Node::absolutePosition(&node, out.x, out.y);
    return out;
  }

  bool same(const Box& a, const Box& b) {
    return std::abs(a.x - b.x) < 0.5F
        && std::abs(a.y - b.y) < 0.5F
        && std::abs(a.width - b.width) < 0.5F
        && std::abs(a.height - b.height) < 0.5F;
  }

  const PageCard* cardAround(const Node* node) {
    for (; node != nullptr; node = node->parent()) {
      if (const auto* const card = dynamic_cast<const PageCard*>(node)) {
        return card;
      }
    }
    return nullptr;
  }

  EngineEditorView* engine(const Rig& rig) { return viewIn<EngineEditorView>(rig.slot().content()); }

  void enable(Rig& rig, std::string_view name, bool withEngine) {
    rig.editor->setUsesEngine(withEngine);
    rig.visit(name);
    TEST_CHECK(rig.bar().enableAvailable);
    rig.click(rig.slot().enableEditingButton());
    rig.frames([&] {
      return withEngine ? engine(rig) != nullptr && engine(rig)->settled()
                        : rig.codeEditor() != nullptr && rig.codeEditor()->settled();
    });
  }

  void stop(Rig& rig) {
    rig.click(rig.slot().stopEditingButton());
    rig.frames([&] { return rig.offered(); });
  }

  void standsWhereTheOwnEditorStands(Rig& rig) {
    enable(rig, "note.txt", false);
    const auto own = boxOf(*rig.codeEditor());
    const auto* const ownCard = cardAround(rig.codeEditor());
    TEST_CHECK(ownCard != nullptr);
    const auto card = boxOf(*ownCard);
    const float ownTop = own.y + rig.codeEditor()->caretRect().y;
    stop(rig);

    enable(rig, "note.txt", true);
    keepForViewing(rig.pixels, "preview-edit-look-engine.png");
    const auto* const view = engine(rig);
    const auto* const around = cardAround(view);
    TEST_CHECK(around != nullptr);
    TEST_CHECK(same(boxOf(*around), card));
    TEST_CHECK(same(boxOf(*view), own));
    const auto cell = view->cellRect(0, 0);
    TEST_CHECK(cell.has_value());
    std::println("first line: own editor {}, engine {}", ownTop, boxOf(*view).y + cell->y);
    TEST_NEAR(boxOf(*view).y + cell->y, ownTop, 0.5F);
    stop(rig);
  }

  void formattedMarkdownHasTheCard(Rig& rig) {
    enable(rig, "note.md", true);
    const auto* const source = cardAround(engine(rig));
    TEST_CHECK(source != nullptr);
    const auto card = boxOf(*source);
    rig.click(rig.slot().formattedButton());
    rig.frames([&] {
      const auto* const formatted = viewIn<MarkdownView>(rig.slot().content());
      return formatted != nullptr && formatted->settled();
    });
    const auto* const around = cardAround(viewIn<MarkdownView>(rig.slot().content()));
    TEST_CHECK(around != nullptr);
    // The buttons above it may take another number of lines, so its top may differ, not its sides or its end.
    const auto now = boxOf(*around);
    TEST_NEAR(now.x, card.x, 0.5F);
    TEST_NEAR(now.width, card.width, 0.5F);
    TEST_NEAR(now.y + now.height, card.y + card.height, 0.5F);
    stop(rig);
  }

  void menuIsLikeTheApps(Rig& rig) {
    enable(rig, "note.txt", true);
    const auto* const view = engine(rig);
    const auto at = boxOf(*view);
    const auto cell = view->cellRect(0, 0);
    TEST_CHECK(cell.has_value());
    const float x = at.x + cell->x + 1;
    const float y = at.y + cell->y + (cell->height / 2);
    rig.menu.clear();
    rig.dispatcher.pointerEnter(x, y, ++rig.serial);
    (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, true, ++rig.serial, 0, false);
    (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, false, ++rig.serial, 0, false);
    rig.frames([&] { return !rig.menu.empty(); });
    std::size_t submenus = 0;
    for (const auto& group : rig.menu) {
      for (const auto& command : group) {
        if (command.glyph.empty()) {
          std::println("no glyph: {}", command.label);
        }
        TEST_CHECK(!command.glyph.empty());
        if (command.submenu) {
          ++submenus;
          TEST_CHECK(command.label == i18n::tr("actions.scripts.label") && command.glyph == "script");
          command.submenu(0, 0);
        }
      }
    }
    TEST_CHECK(submenus == 1 && rig.scripts.size() == 1);
    stop(rig);
  }
} // namespace

int main() {
  if (const auto found = incant::findEngine(incant::EnginePlaces::fromProcess()); !found) {
    std::println("skipped, as there is no text engine: {}", found.error());
    return 77;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  const Folder folder;
  Rig rig(folder.files, *capture, folder.files.folder);
  standsWhereTheOwnEditorStands(rig);
  formattedMarkdownHasTheCard(rig);
  menuIsLikeTheApps(rig);
  std::println("preview-edit-look: all checks passed");
  return 0;
}
