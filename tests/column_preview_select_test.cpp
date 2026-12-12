#include "code_editor_rig.h"
#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "core/input/key_modifiers.h"
#include "scene_capture.h"
#include "seat_input.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "ui/controls/input.h"
#include "ui/controls/text_tile_view.h"

#include <linux/input-event-codes.h>
#include <print>
#include <string>
#include <xkbcommon/xkbcommon-keysyms.h>

// Select and copy in the Workbench's text preview: a real file, the real load and card, the keys and the pointer as the
// seat delivers them, the clipboard read back.
namespace {
  using luciole::test::preview::Rig;
  namespace tiles = luciole::test::tiles;
  using luciole::test::editor::MemoryClipboard;

  constexpr int kWidth = 480;
  constexpr int kHeight = 360;

  TextTileView& tilesOf(Rig& rig) {
    auto* view = dynamic_cast<TextTileView*>(rig.view->content());
    TEST_CHECK(view != nullptr);
    return *view;
  }

  // Pixels in the selection's color, which the tiles draw behind the selected text.
  std::size_t selected(Rig& rig) {
    return tiles::inkOfColor(rig.settle(kWidth, kHeight, 1.0F), palette.primaryContainer);
  }

  struct Seat {
    luciole::test::PointerLast pointerLast;
    MemoryClipboard clipboard;
    InputDispatcher dispatcher;
    Rig& rig;
    std::uint32_t serial = 0;
    std::uint32_t time = 0;

    explicit Seat(Rig& host) : rig(host) {
      Input::setTextClipboard(&clipboard);
      dispatcher.setSceneRoot(rig.view.get());
    }
    ~Seat() { Input::setTextClipboard(nullptr); }
    Seat(const Seat&) = delete;
    Seat& operator=(const Seat&) = delete;

    void settle() { (void)rig.settle(kWidth, kHeight, 1.0F); }

    // A drag over the text view from one point of it to another, in its own coordinates.
    void drag(float fromX, float fromY, float toX, float toY) {
      float x0 = 0;
      float y0 = 0;
      float x1 = 0;
      float y1 = 0;
      Node::mapToScene(&tilesOf(rig), fromX, fromY, x0, y0);
      Node::mapToScene(&tilesOf(rig), toX, toY, x1, y1);
      dispatcher.pointerEnter(x0, y0, ++serial);
      InputDispatcher::notePointerPress();
      dispatcher.pointerButton(x0, y0, BTN_LEFT, true, ++serial, ++time, false);
      settle();
      dispatcher.pointerMotion(x1, y1, ++serial);
      settle();
      dispatcher.pointerButton(x1, y1, BTN_LEFT, false, ++serial, ++time, false);
      settle();
    }

    void chord(std::uint32_t sym, std::uint32_t modifiers) {
      luciole::test::pressKey(dispatcher, tilesOf(rig).inputArea(), sym, 0, modifiers);
      settle();
    }
  };

  // A drag across the file's text copies a stretch of it, as the file has it.
  void aDragCopiesAStretchOfTheFile(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    Rig rig(capture, files);
    rig.show("style.css");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    Seat seat(rig);
    seat.drag(10, 12, 200, 60);
    TEST_CHECK(selected(rig) > 200); // the selection color behind three rows of text
    seat.chord(XKB_KEY_c, KeyMod::Ctrl);
    const auto text = seat.clipboard.text.value_or("");
    TEST_CHECK(text.size() > 30);
    TEST_CHECK(luciole::test::preview::cssText().contains(text));
  }

  void
  controlAThenCopyGivesTheWholeText(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    Rig rig(capture, files);
    rig.show("data.json");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    Seat seat(rig);
    luciole::test::focusByKeyboard(seat.dispatcher, tilesOf(rig).inputArea());
    seat.chord(XKB_KEY_a, KeyMod::Ctrl);
    seat.chord(XKB_KEY_c, KeyMod::Ctrl);
    // The printed JSON, as shown.
    const auto text = seat.clipboard.text.value_or("");
    TEST_CHECK(text.starts_with("{\n"));
    TEST_CHECK(text.contains("\"name\": \"luciole\""));
    TEST_CHECK(text.ends_with("}"));
  }

  // Another file shows another view, which starts with nothing selected.
  void
  nothingIsSelectedInTheNextFile(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    Rig rig(capture, files);
    rig.show("style.css");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    Seat seat(rig);
    luciole::test::focusByKeyboard(seat.dispatcher, tilesOf(rig).inputArea());
    seat.chord(XKB_KEY_a, KeyMod::Ctrl);
    TEST_CHECK(selected(rig) > 200);
    rig.show("setup.ini");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    TEST_CHECK(selected(rig) == 0);
    seat.clipboard.text = "kept";
    luciole::test::focusByKeyboard(seat.dispatcher, tilesOf(rig).inputArea());
    seat.chord(XKB_KEY_c, KeyMod::Ctrl);
    TEST_CHECK(seat.clipboard.text == "kept");
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(tiles::testPalette());
  static const luciole::test::preview::PreviewFiles files;
  aDragCopiesAStretchOfTheFile(*capture, files);
  controlAThenCopyGivesTheWholeText(*capture, files);
  nothingIsSelectedInTheNextFile(*capture, files);
  std::println("column-preview-select: all checks passed");
  return 0;
}
