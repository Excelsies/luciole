#include "app/page/preview_focus.h"
#include "code_editor_rig.h"
#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "core/input/key_modifiers.h"
#include "core/input/keybind_matcher.h"
#include "scene_capture.h"
#include "seat_input.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "ui/controls/button.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/select.h"
#include "ui/controls/select_popup_context.h"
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
    TEST_CHECK(text.ends_with('}'));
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

  // The selects of the encoding row, not only the buttons, leave the keyboard with the selected text: a click on the
  // dropdown that is shown, which opens it and, clicked again, closes it, and the choice of an encoding after it. The
  // rig has no popup surface, so the click is the whole of the open and close here.
  void anEncodingDropdownLeavesTheKeyboardWithTheText(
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
    seat.drag(10, 12, 200, 80);
    auto* text = &tilesOf(rig);
    auto& area = text->inputArea();
    TEST_CHECK(seat.dispatcher.focusedArea() == &area);
    seat.keyToFocus(XKB_KEY_c, KeyMod::Ctrl);
    const auto selection = seat.clipboard.text.value_or("");
    TEST_CHECK(selection.size() > 30);
    auto& select = rig.view->encodingRow().otherShown() ? rig.view->encodingRow().otherSelect()
                                                        : rig.view->encodingRow().candidateSelect();
    TEST_CHECK(select.visible() && select.width() > 0);
    for (int click = 0; click < 2; ++click) { // open, then close
      seat.clipboard.text.reset();
      seat.click(select);
      TEST_CHECK(seat.dispatcher.focusedArea() == &area);
      seat.keyToFocus(XKB_KEY_c, KeyMod::Ctrl);
      TEST_CHECK(seat.clipboard.text == selection); // the selected text, not the file
    }
    TEST_CHECK(selected(rig) > 200);
    // A choice reads the same file as another encoding: the text is the same view, selected no more, with the keyboard.
    rig.view->encodingRow().onChosen("KOI8-R");
    frames(150);
    TEST_CHECK(&tilesOf(rig) == text);
    TEST_CHECK(seat.dispatcher.focusedArea() == &area);
    TEST_CHECK(selected(rig) == 0);
    seat.clipboard.text.reset();
    seat.keyToFocus(XKB_KEY_a, KeyMod::Ctrl);
    seat.keyToFocus(XKB_KEY_c, KeyMod::Ctrl);
    TEST_CHECK(seat.clipboard.text.value_or("").size() > 30); // the keys are the text's: its own select all and copy
    // The dropdown takes the keyboard again once the text has lost it.
    seat.dispatcher.setFocus(nullptr);
    auto& shown = rig.view->encodingRow().otherShown() ? rig.view->encodingRow().otherSelect()
                                                       : rig.view->encodingRow().candidateSelect();
    TEST_CHECK(shown.visible() && shown.width() > 0); // the choice may have put the other list in its place
    seat.click(shown);
    TEST_CHECK(seat.dispatcher.focusedArea() == nullptr); // a click on a control leaves no keyboard behind
  }

  // A popup surface for the dropdowns: it opens, is chosen from or is dismissed, as the seat's popup tells its
  // dropdown.
  class PopupHost final : public SelectPopupContext {
  public:
    void openSelectDropdown(const DropdownRequest& /*request*/, DropdownCallbacks callbacks) override {
      m_callbacks = std::move(callbacks);
      m_open = true;
      ++opened;
    }
    void closeSelectDropdown() override {
      m_open = false;
      if (m_callbacks.onDismiss) {
        m_callbacks.onDismiss();
      }
    }
    bool isSelectDropdownOpen() const override { return m_open; }
    void choose(std::size_t index) {
      m_open = false;
      m_callbacks.onSelect(index);
    }
    int opened = 0;

  private:
    DropdownCallbacks m_callbacks;
    bool m_open = false;
  };

  // A keyboard-only user reaches the encoding dropdown with Tab, opens it with Enter and then either picks an
  // encoding or dismisses it: the keyboard goes back to the text, so Ctrl+A and Ctrl+C act on the text and not on the
  // dropdown.
  void theKeyboardReturnsToTheTextWhenTheDropdownCloses(
      ::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files, bool chooseOne
  ) {
    PopupHost host; // outlives the view, whose dropdowns ask it when they go
    Rig rig(capture, files);
    rig.view->setPopupContext(&host);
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
    seat.drag(10, 12, 200, 80);
    auto& area = tilesOf(rig).inputArea();
    TEST_CHECK(seat.dispatcher.focusedArea() == &area);
    const auto inTheRow = [&] {
      for (const Node* node = seat.dispatcher.focusedArea(); node != nullptr; node = node->parent()) {
        if (node == &rig.view->encodingRow()) {
          return true;
        }
      }
      return false;
    };
    for (int step = 0; step < 16 && !inTheRow(); ++step) {
      seat.keyToFocus(XKB_KEY_ISO_Left_Tab, KeyMod::Shift);
    }
    TEST_CHECK(inTheRow());
    seat.keyToFocus(XKB_KEY_Return, 0);
    TEST_CHECK(host.opened == 1);
    frames(3);
    TEST_CHECK(inTheRow()); // open, the dropdown has the keys
    if (chooseOne) {
      host.choose(1);
    } else {
      host.closeSelectDropdown(); // Escape in the popup
    }
    for (int step = 0; step < 300 && seat.dispatcher.focusedArea() != &tilesOf(rig).inputArea(); ++step) {
      frames(1);
    }
    TEST_CHECK(seat.dispatcher.focusedArea() == &tilesOf(rig).inputArea());
    seat.clipboard.text.reset();
    seat.keyToFocus(XKB_KEY_a, KeyMod::Ctrl);
    seat.keyToFocus(XKB_KEY_c, KeyMod::Ctrl);
    TEST_CHECK(seat.clipboard.text.value_or("").size() > 30);
  }

  // From the focused text, Shift+Tab reaches a control of the card and Tab leads back to the text, though a click on a
  // control leaves the text its keyboard.
  void tabReachesTheCardFromTheText(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    Rig rig(capture, files);
    rig.show("style.css");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    rig.view->setEditBar({.shown = true, .enableAvailable = true});
    Seat seat(rig);
    seat.drag(10, 12, 200, 80);
    auto& area = tilesOf(rig).inputArea();
    TEST_CHECK(seat.dispatcher.focusedArea() == &area);
    TEST_CHECK(!rig.view->largerButton().inputArea()->focusable()); // after a click, the controls leave the keys alone
    seat.keyToFocus(XKB_KEY_ISO_Left_Tab, KeyMod::Shift);
    const auto* reached = seat.dispatcher.focusedArea();
    TEST_CHECK(reached != nullptr && reached != &area);
    // The area is one of the card's: a button or the encoding dropdown, not the text.
    bool ofTheCard = false;
    for (Button* button :
         {&rig.view->largerButton(), &rig.view->smallerButton(), &rig.view->sizeButton(), &rig.view->openButton(),
          &rig.view->enableEditingButton()}) {
      ofTheCard = ofTheCard || reached == button->inputArea();
    }
    for (const Node* node = reached; node != nullptr && !ofTheCard; node = node->parent()) {
      ofTheCard = node == &rig.view->encodingRow();
    }
    TEST_CHECK(ofTheCard);
    // Tab walks forward to the text, in no more steps than the scene has controls.
    for (int step = 0; step < 16 && seat.dispatcher.focusedArea() != &area; ++step) {
      seat.keyToFocus(XKB_KEY_Tab, 0);
    }
    TEST_CHECK(seat.dispatcher.focusedArea() == &area);
    // A click is the pointer again: the controls leave the keys with the text.
    seat.click(rig.view->largerButton());
    TEST_CHECK(seat.dispatcher.focusedArea() == &area);
  }

  // Shift+Tab from the text goes round the card once: every stop is a control the eye can find and a key can work, a
  // button of the card that is shown and enabled, or the encoding dropdown, and nothing else takes a stop.
  void
  everyTabStopOfTheCardIsAControl(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    Rig rig(capture, files);
    rig.show("style.css");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    rig.view->setEditBar({.shown = true, .enableAvailable = true});
    Seat seat(rig);
    seat.drag(10, 12, 200, 80);
    auto& area = tilesOf(rig).inputArea();
    TEST_CHECK(seat.dispatcher.focusedArea() == &area);
    std::size_t stops = 0;
    bool full = false;
    for (int step = 0; step < 16 && !full; ++step) {
      seat.keyToFocus(XKB_KEY_ISO_Left_Tab, KeyMod::Shift);
      const auto* reached = seat.dispatcher.focusedArea();
      if (reached == &area) {
        full = true;
        break;
      }
      ++stops;
      const Button* button = nullptr;
      for (Button* candidate :
           {&rig.view->largerButton(), &rig.view->smallerButton(), &rig.view->sizeButton(), &rig.view->openButton(),
            &rig.view->enableEditingButton()}) {
        if (reached == candidate->inputArea()) {
          button = candidate;
        }
      }
      bool inEncoding = false;
      for (const Node* node = reached; node != nullptr && !inEncoding; node = node->parent()) {
        inEncoding = node == &rig.view->encodingRow();
      }
      std::println(
          "tab stop {}: {}", stops,
          button != nullptr ? "a button"
              : inEncoding  ? "the encoding row"
                            : "OTHER"
      );
      // The dropdown's selected-text label sits inside its row but is only text: it is not a stop.
      TEST_CHECK(dynamic_cast<const Label*>(reached) == nullptr);
      TEST_CHECK(button != nullptr || inEncoding);
      if (button != nullptr) {
        TEST_CHECK(button->enabled());
        TEST_CHECK(button->visible());
      }
    }
    TEST_CHECK(full);
    TEST_CHECK(stops >= 3);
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
    // The content was replaced by the other file's: its own select all and copy give that file's text.
    luciole::test::focusByKeyboard(seat.dispatcher, tilesOf(rig).inputArea());
    seat.keyToFocus(XKB_KEY_a, KeyMod::Ctrl);
    seat.keyToFocus(XKB_KEY_c, KeyMod::Ctrl);
    TEST_CHECK(seat.clipboard.text.value_or("").starts_with("{\n"));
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
    // The text view with the keyboard was removed, and nobody gave the keyboard to anything else.
    TEST_CHECK(seat.dispatcher.focusedArea() == nullptr);
    luciole::test::focusByKeyboard(seat.dispatcher, tilesOf(rig).inputArea());
    seat.keyToFocus(XKB_KEY_a, KeyMod::Ctrl);
    seat.keyToFocus(XKB_KEY_c, KeyMod::Ctrl);
    TEST_CHECK(seat.clipboard.text.value_or("").starts_with("{\n")); // the content shown is the other file's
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
  // The keys the application binds at startup.
  KeybindMatcher::setMatcher(KeybindAction::Validate, [](std::uint32_t key, std::uint32_t modifiers) {
    return key == XKB_KEY_Return && modifiers == 0;
  });
  KeybindMatcher::setMatcher(KeybindAction::TabNext, [](std::uint32_t key, std::uint32_t modifiers) {
    return key == XKB_KEY_Tab && modifiers == 0;
  });
  KeybindMatcher::setMatcher(KeybindAction::TabPrevious, [](std::uint32_t key, std::uint32_t modifiers) {
    return key == XKB_KEY_ISO_Left_Tab && modifiers == KeyMod::Shift;
  });
  static const luciole::test::preview::PreviewFiles files;
  aDragCopiesAStretchOfTheFile(*capture, files);
  controlAThenCopyGivesTheWholeText(*capture, files);
  nothingIsSelectedInTheNextFile(*capture, files);
  aShiftClickExtendsThroughTheCard(*capture, files);
  theKeyboardGoesBackToTheListWithTheFile(*capture, files);
  aClickOnAControlKeepsTheKeyboardWithTheText(*capture, files);
  anEncodingDropdownLeavesTheKeyboardWithTheText(*capture, files);
  theKeyboardReturnsToTheTextWhenTheDropdownCloses(*capture, files, true);
  theKeyboardReturnsToTheTextWhenTheDropdownCloses(*capture, files, false);
  tabReachesTheCardFromTheText(*capture, files);
  everyTabStopOfTheCardIsAControl(*capture, files);
  anotherAreaKeepsTheKeyboardWhenTheContentGoes(*capture, files);
  nothingIsAskedAtRest(*capture, files);
  nothingHappensWhileTheWorkbenchIsNotMounted(*capture, files);
  std::println("column-preview-select: all checks passed");
  return 0;
}
