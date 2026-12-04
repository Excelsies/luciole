#include "code_editor_rig.h"
#include "i18n/i18n.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "ui/controls/code_editor_view.h"
#include "ui/palette.h"
#include "ui/workbench/column_preview_view.h"
#include "ui/workbench/list_rows.h"

#include <chrono>
#include <glib.h>
#include <memory>
#include <print>
#include <string>
#include <utility>

// The text editor inside the column preview, in a pane as short as a 1000x700 window gives: when a notice under the
// edit bar's buttons takes room from the editor, the line with the caret stays fully in the editor's view.
namespace {
  using namespace luciole;
  using namespace luciole::test::editor;

  constexpr int kPaneWidth = 302;
  constexpr int kPaneHeight = 203;
  constexpr float kListText = 13;

  struct Pane {
    ::test::SceneCapture& capture;
    ColumnPreviewView view;
    editing::TextBuffer buffer;
    editing::SourceStyles styles;
    MemoryClipboard clipboard;
    InputDispatcher dispatcher;
    CodeEditorView* editor = nullptr;

    Pane(::test::SceneCapture& scene, std::string_view text)
        : capture(scene), buffer(bufferOf(text)),
          styles(formats::fileKind("notes.txt"), buffer.lineCount(), [this](std::size_t i) { return buffer.line(i); }) {
      view.setTextSize(luciole::quietTextSize(kListText, 0));
      view.setFile("notes.txt", "Plain text document");
      view.setFacts("1.0 KiB · 2026-11-18 09:30 · Windows-1252");
      view.setEditBar({.shown = true, .editing = true, .saveAvailable = true, .unsaved = true});
      auto made = std::make_unique<CodeEditorView>(buffer, styles, clipboard, editing::IndentUnit{});
      editor = made.get();
      editor->setTextSize(kListText);
      view.setContent(std::move(made));
      dispatcher.setSceneRoot(&view);
      dispatcher.setFocus(&editor->inputArea());
    }

    void frame() {
      while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
      }
      TimerManager::instance().tick();
      editor->update();
      (void)capture.capture(view, kPaneWidth, kPaneHeight, 1);
    }

    // Frames until the editor has drawn what is in its view.
    void settle() {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
      do {
        frame();
      } while (!editor->settled() && std::chrono::steady_clock::now() < deadline);
      frame();
    }

    void key(std::uint32_t sym, std::uint32_t modifiers = 0) {
      dispatcher.keyEvent(sym, 0, modifiers, true);
      dispatcher.keyEvent(sym, 0, modifiers, false);
    }
  };

  // The caret's line lies inside the editor's own area.
  bool caretInView(const Pane& pane) {
    const auto caret = pane.editor->caretRect();
    return caret.y >= 0 && caret.y + caret.height <= pane.editor->height() + 0.01F;
  }

  void testCaretLineStaysWhenANoticeTakesRoom(::test::SceneCapture& capture) {
    Pane pane(capture, numberedLines(12));
    pane.settle();
    pane.key(XKB_KEY_End, KeyMod::Ctrl);
    pane.settle();
    const float roomBefore = pane.editor->height();
    TEST_CHECK(pane.editor->scrollY() > 0);
    TEST_CHECK(caretInView(pane));
    const auto sentence = i18n::tr(
        "app.preview-edit-text.character-on-line-is-not-in-charset", "character", "\xF0\x9F\x98\x80", "code", "U+1F600",
        "line", "99999", "charset", "Windows-1252"
    );
    pane.view.setEditBar({.shown = true, .editing = true, .saveAvailable = true, .unsaved = true, .notice = sentence});
    pane.settle();
    const auto caret = pane.editor->caretRect();
    std::println(
        "editor {} -> {} high, scrolled {}, caret line {} to {}", roomBefore, pane.editor->height(),
        pane.editor->scrollY(), caret.y, caret.y + caret.height
    );
    TEST_CHECK(pane.editor->height() < roomBefore);
    TEST_CHECK(caretInView(pane));
    // The notice goes away and the editor grows again: the caret's line is still in view.
    pane.view.setEditBar({.shown = true, .editing = true, .saveAvailable = true, .unsaved = true});
    pane.settle();
    TEST_CHECK(pane.editor->height() == roomBefore);
    TEST_CHECK(caretInView(pane));
  }

  // A caret the user scrolled away from stays where the wheel left the view.
  void testScrolledAwayCaretIsLeftAlone(::test::SceneCapture& capture) {
    Pane pane(capture, numberedLines(40));
    pane.settle();
    pane.key(XKB_KEY_End, KeyMod::Ctrl);
    pane.settle();
    pane.editor->scrollTo(0, 0);
    pane.settle();
    TEST_CHECK(!caretInView(pane));
    pane.view.setEditBar(
        {.shown = true, .editing = true, .saveAvailable = true, .unsaved = true, .notice = "The file was not saved."}
    );
    pane.settle();
    TEST_CHECK(pane.editor->scrollY() == 0);
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  testCaretLineStaysWhenANoticeTakesRoom(*capture);
  testScrolledAwayCaretIsLeftAlone(*capture);
  std::println("column-preview-edit-caret: all checks passed");
  return 0;
}
