#include "app/page/preview_focus.h"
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

#include <chrono>
#include <linux/input-event-codes.h>
#include <print>
#include <string>
#include <thread>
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
  // Shift with a press reaches the view through the card: a click and a Shift+click select what a drag over them does.
  void
  aShiftClickExtendsThroughTheCard(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    Rig rig(capture, files);
    rig.show("style.css");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    Seat seat(rig);
    seat.drag(10, 12, 200, 60);
    seat.chord(XKB_KEY_c, KeyMod::Ctrl);
    const auto dragged = seat.clipboard.text.value_or("");
    TEST_CHECK(dragged.size() > 30);
    seat.drag(300, 100, 300, 100); // a click elsewhere starts over
    seat.clipboard.text.reset();
    seat.drag(10, 12, 10, 12);
    rig.held = KeyMod::Shift;
    seat.drag(200, 60, 200, 60);
    rig.held = 0;
    seat.chord(XKB_KEY_c, KeyMod::Ctrl);
    TEST_CHECK(seat.clipboard.text == dragged);
  }

  // The keyboard goes back to the list when the preview follows another file, and stays with the same file's text
  // through another encoding and another size. The list here is an area of the scene; the page's own list, and the keys
  // it takes, are the window's to show.
  void theKeyboardGoesBackToTheListWithTheFile(
      ::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files
  ) {
    Rig rig(capture, files);
    rig.show("style.css");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    Seat seat(rig);
    auto standIn = std::make_unique<InputArea>();
    standIn->setFocusable(true);
    auto* list = static_cast<InputArea*>(rig.view->addChild(std::move(standIn)));
    luciole::PreviewFocus focus(seat.dispatcher, *rig.view, *rig.preview, [&] { seat.dispatcher.setFocus(list); });
    const auto frames = [&](int count) {
      for (int i = 0; i < count; ++i) {
        (void)rig.frame(kWidth, kHeight, 1.0F);
        focus.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    };
    seat.dispatcher.setFocus(list);
    seat.drag(10, 12, 60, 12);
    auto* text = &tilesOf(rig);
    TEST_CHECK(seat.dispatcher.focusedArea() == &text->inputArea());
    focus.update();
    // The same file's text, read as another encoding and laid out at another size, is the same view and keeps the keys.
    TEST_CHECK(static_cast<bool>(rig.view->encodingRow().onChosen));
    rig.view->encodingRow().onChosen("KOI8-R");
    frames(150);
    rig.preview->setPreviewSize(150);
    frames(150);
    TEST_CHECK(&tilesOf(rig) == text);
    TEST_CHECK(seat.dispatcher.focusedArea() == &text->inputArea());
    // Another file is another view: its keys are the list's.
    rig.show("data.json");
    frames(150);
    TEST_CHECK(seat.dispatcher.focusedArea() == list);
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
  aShiftClickExtendsThroughTheCard(*capture, files);
  theKeyboardGoesBackToTheListWithTheFile(*capture, files);
  std::println("column-preview-select: all checks passed");
  return 0;
}
