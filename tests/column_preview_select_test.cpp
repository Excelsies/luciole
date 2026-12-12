#include "app/page/preview_focus.h"
#include "code_editor_rig.h"
#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "core/input/key_modifiers.h"
#include "scene_capture.h"
#include "seat_input.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "ui/controls/button.h"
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

    // A key to whatever has the keyboard now, as the seat delivers it.
    void keyToFocus(std::uint32_t sym, std::uint32_t modifiers) {
      InputDispatcher::noteKeyPress(sym);
      dispatcher.keyEvent(sym, 0, modifiers, true);
      dispatcher.keyEvent(sym, 0, modifiers, false);
      settle();
    }

    // A left click at the middle of `node`.
    void click(const Node& node) {
      float x = 0;
      float y = 0;
      Node::absolutePosition(&node, x, y);
      x += node.width() / 2;
      y += node.height() / 2;
      dispatcher.pointerEnter(x, y, ++serial);
      InputDispatcher::notePointerPress();
      dispatcher.pointerButton(x, y, BTN_LEFT, true, ++serial, ++time, false);
      dispatcher.pointerButton(x, y, BTN_LEFT, false, ++serial, ++time, false);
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

  // A click on a control of the card that is no text field leaves the keyboard with the selected text, so Ctrl+C
  // after it copies the text and not the file the list would copy.
  void aClickOnAControlKeepsTheKeyboardWithTheText(
      ::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files
  ) {
    Rig rig(capture, files);
    rig.show("style.css");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    rig.view->setEditBar({.shown = true, .enableAvailable = true});
    Seat seat(rig);
    TEST_CHECK(rig.view->largerButton().inputArea()->focusable()); // the text has no keyboard yet
    seat.drag(10, 12, 200, 80);
    auto& area = tilesOf(rig).inputArea();
    TEST_CHECK(seat.dispatcher.focusedArea() == &area);
    seat.keyToFocus(XKB_KEY_c, KeyMod::Ctrl);
    const auto selection = seat.clipboard.text.value_or("");
    TEST_CHECK(selection.size() > 30);
    for (Button* button :
         {&rig.view->largerButton(), &rig.view->smallerButton(), &rig.view->sizeButton(), &rig.view->openButton(),
          &rig.view->enableEditingButton()}) {
      seat.clipboard.text.reset();
      seat.click(*button);
      TEST_CHECK(seat.dispatcher.focusedArea() == &area);
      seat.keyToFocus(XKB_KEY_c, KeyMod::Ctrl);
      TEST_CHECK(seat.clipboard.text == selection);
    }
    // The size control still acts, and the text keeps its selection through it.
    const int size = rig.view->previewSize();
    seat.click(rig.view->largerButton());
    TEST_CHECK(rig.view->previewSize() > size);
    TEST_CHECK(selected(rig) > 200);
    // The controls take the keyboard again once the text has lost it.
    seat.dispatcher.setFocus(nullptr);
    TEST_CHECK(rig.view->largerButton().inputArea()->focusable());
  }

  // The list and a text field of the page, to see where the keyboard goes when the preview's content goes away.
  struct Page {
    Rig& rig;
    Seat& seat;
    InputArea* list;
    InputArea* field;
    int returned = 0;

    Page(Rig& host, Seat& at) : rig(host), seat(at) {
      for (auto** area : {&list, &field}) {
        auto standIn = std::make_unique<InputArea>();
        standIn->setFocusable(true);
        *area = static_cast<InputArea*>(rig.view->addChild(std::move(standIn)));
      }
    }
    void frames(luciole::PreviewFocus* focus, int count) {
      for (int i = 0; i < count; ++i) {
        (void)rig.frame(kWidth, kHeight, 1.0F);
        if (focus != nullptr) {
          focus->update();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
  };

  // Something else has the keyboard when the preview's content is replaced: it keeps it, and the list is not asked.
  void anotherAreaKeepsTheKeyboardWhenTheContentGoes(
      ::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files
  ) {
    Rig rig(capture, files);
    rig.show("style.css");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    Seat seat(rig);
    Page page(rig, seat);
    luciole::PreviewFocus focus(seat.dispatcher, *rig.view, *rig.preview, [&] { ++page.returned; });
    seat.drag(10, 12, 60, 12);
    page.frames(&focus, 5);
    seat.dispatcher.setFocus(page.field);
    page.frames(&focus, 5);
    rig.show("data.json");
    page.frames(&focus, 150);
    TEST_CHECK(seat.dispatcher.focusedArea() == page.field);
    TEST_CHECK(page.returned == 0);
  }

  // At rest, with the keyboard in the list, in the preview's text or nowhere, nothing is asked of the list.
  void nothingIsAskedAtRest(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    Rig rig(capture, files);
    rig.show("style.css");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    Seat seat(rig);
    Page page(rig, seat);
    luciole::PreviewFocus focus(seat.dispatcher, *rig.view, *rig.preview, [&] { ++page.returned; });
    page.frames(&focus, 60);
    seat.dispatcher.setFocus(page.list);
    page.frames(&focus, 60);
    seat.drag(10, 12, 60, 12);
    page.frames(&focus, 60);
    TEST_CHECK(seat.dispatcher.focusedArea() == &tilesOf(rig).inputArea());
    TEST_CHECK(page.returned == 0);
  }

  // While the Workbench is not mounted there is no rule: the content goes away with the keyboard and nothing is asked.
  void nothingHappensWhileTheWorkbenchIsNotMounted(
      ::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files
  ) {
    Rig rig(capture, files);
    rig.show("style.css");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    Seat seat(rig);
    Page page(rig, seat);
    auto focus =
        std::make_unique<luciole::PreviewFocus>(seat.dispatcher, *rig.view, *rig.preview, [&] { ++page.returned; });
    seat.drag(10, 12, 60, 12);
    page.frames(focus.get(), 5);
    focus.reset();
    rig.show("data.json");
    page.frames(nullptr, 150);
    TEST_CHECK(seat.dispatcher.focusedArea() == nullptr);
    TEST_CHECK(page.returned == 0);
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
  aClickOnAControlKeepsTheKeyboardWithTheText(*capture, files);
  anotherAreaKeepsTheKeyboardWhenTheContentGoes(*capture, files);
  nothingIsAskedAtRest(*capture, files);
  nothingHappensWhileTheWorkbenchIsNotMounted(*capture, files);
  std::println("column-preview-select: all checks passed");
  return 0;
}
