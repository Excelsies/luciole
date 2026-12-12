#include "text_tile_view_select_rig.h"
#include "ui/style.h"

#include <chrono>
#include <glib.h>
#include <print>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// Scrolling a text tile view's preview while it is selected: a drag held past its top or bottom edge, and the keys that
// scroll it.
namespace {
  using namespace luciole;
  using namespace luciole::test;
  using namespace luciole::test::tiles;
  using Clock = std::chrono::steady_clock;

  constexpr TextPosition at(std::size_t line, std::size_t column) {
    return {.block = 0, .line = line, .column = column};
  }

  std::string lines(int count) {
    std::string out;
    for (int i = 0; i < count; ++i) {
      out += "int line" + std::to_string(i) + " = 1;\n";
    }
    return out;
  }

  // Frames until `done`, which looks at what the view did; fails after ten seconds.
  void framesUntil(SelectRig& rig, auto done) {
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (!done()) {
      rig.rig.frame();
      TEST_CHECK(Clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  // The number after "line" on the last line of the copied text.
  int lastLineCopied(const std::string& copied) {
    const auto start = copied.rfind("int line");
    TEST_CHECK(start != std::string::npos);
    return std::stoi(copied.substr(start + 8));
  }

  // The button held below the view scrolls it a bounded step at a time and the selection follows the pointer; coming
  // back, or letting go, stops it, and nothing runs afterwards.
  void aDragBelowTheViewScrollsAndExtends(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(lines(200), "a.cpp"));
    const auto from = rig.point(at(2, 0));
    rig.press(from);
    rig.rig.settle();
    const std::pair below{from.first + 20.0F, static_cast<float>(rig.rig.height) + 40.0F};
    rig.moveTo(below);
    float last = rig.rig.view->scrollY();
    float biggest = 0;
    framesUntil(rig, [&] {
      const float now = rig.rig.view->scrollY();
      biggest = std::max(biggest, now - last);
      TEST_CHECK(now >= last);
      last = now;
      return now > 3.0F * static_cast<float>(rig.rig.height);
    });
    TEST_CHECK(biggest > 0.0F && biggest < static_cast<float>(rig.rig.height)); // a step, never a jump
    // Back over the text: the scrolling stops while the button is still down.
    const std::pair inside{from.first + 20.0F, static_cast<float>(rig.rig.height) / 2.0F};
    rig.moveTo(inside);
    rig.rig.settle();
    const float stopped = rig.rig.view->scrollY();
    const auto asked = rig.rig.framesAsked;
    rig.rig.idle(std::chrono::milliseconds(150));
    TEST_CHECK(rig.rig.view->scrollY() == stopped);
    TEST_CHECK(rig.rig.framesAsked == asked); // nothing repeats at rest
    rig.release(inside);
    rig.rig.settle();
    rig.copy();
    const auto copied = rig.copied();
    TEST_CHECK(copied.starts_with("int line2 = 1;\nint line3"));
    // The selection reaches the row under the pointer, which is well past the first screen.
    const int last_line = lastLineCopied(copied);
    TEST_CHECK(last_line > 40);
    const auto box = rig.layout()->characterBox(at(static_cast<std::size_t>(last_line), 0));
    TEST_CHECK(box.has_value());
    TEST_CHECK(box->y / rig.rig.scale >= stopped);
    TEST_CHECK(box->y / rig.rig.scale <= stopped + static_cast<float>(rig.rig.height));
  }

  // Past the top the view scrolls up, to its start, where the repeat ends although the button is down.
  void aDragAboveTheViewScrollsUpToTheStart(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(lines(200), "a.cpp"));
    const auto top = rig.layout()->characterBox(at(40, 0));
    TEST_CHECK(top.has_value());
    rig.rig.view->scrollTo(0, static_cast<float>(top->y / rig.rig.scale));
    rig.rig.settle();
    auto from = rig.point(at(45, 0)); // the document's point, moved up by what is scrolled away
    from.second -= rig.rig.view->scrollY();
    rig.press(from);
    rig.rig.settle();
    const std::pair above{from.first + 20.0F, -30.0F};
    rig.moveTo(above);
    framesUntil(rig, [&] { return rig.rig.view->scrollY() == 0.0F; });
    rig.rig.idle(std::chrono::milliseconds(80)); // the step that finds nothing more to scroll ends the repeat
    rig.rig.settle();
    const auto asked = rig.rig.framesAsked;
    rig.rig.idle(std::chrono::milliseconds(150));
    TEST_CHECK(rig.rig.framesAsked == asked); // at the start the repeat has ended
    rig.release(above);
    rig.rig.settle();
    rig.copy();
    const auto copied = rig.copied();
    // The first row is under the pointer, a few columns in.
    const auto firstRow = copied.substr(0, copied.find('\n'));
    TEST_CHECK(!firstRow.empty() && std::string("int line0 = 1;").ends_with(firstRow));
    TEST_CHECK(copied.contains("int line44 = 1;\n"));
    TEST_CHECK(!copied.contains("int line46"));
  }

  // At the end of the text, a drag held below stops scrolling and keeps what it selected.
  void aDragBelowTheEndStopsAtTheEnd(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(lines(40), "a.cpp"));
    const auto from = rig.point(at(2, 0));
    rig.press(from);
    rig.rig.settle();
    const std::pair below{300.0F, static_cast<float>(rig.rig.height) + 80.0F}; // right of the text: the line's end
    rig.moveTo(below);
    framesUntil(rig, [&] { return rig.rig.view->scrollY() == rig.rig.view->maxScrollY(); });
    rig.rig.idle(std::chrono::milliseconds(80));
    rig.rig.settle();
    const auto asked = rig.rig.framesAsked;
    rig.rig.idle(std::chrono::milliseconds(150));
    TEST_CHECK(rig.rig.framesAsked == asked);
    rig.release(below);
    rig.rig.settle();
    rig.copy();
    TEST_CHECK(lastLineCopied(rig.copied()) == 39);
  }
  // The arrows, the page keys, Home and End scroll the focused view by what the wheel moves, a page, the start and the
  // end; with another modifier they are not its keys.
  void theScrollingKeysMoveTheFocusedView(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(lines(200), "a.cpp"));
    rig.click(rig.point(at(0, 0)));
    auto& view = *rig.rig.view;
    TEST_CHECK(view.scrollY() == 0.0F);
    rig.key(XKB_KEY_Down);
    TEST_CHECK(view.scrollY() == Style::scrollWheelStep);
    rig.key(XKB_KEY_Down);
    TEST_CHECK(view.scrollY() == 2.0F * Style::scrollWheelStep);
    rig.key(XKB_KEY_Up);
    TEST_CHECK(view.scrollY() == Style::scrollWheelStep);
    const float height = view.height();
    rig.key(XKB_KEY_Page_Down);
    TEST_CHECK(view.scrollY() == Style::scrollWheelStep + (height - Style::scrollWheelStep));
    rig.key(XKB_KEY_Page_Up);
    TEST_CHECK(view.scrollY() == Style::scrollWheelStep);
    rig.key(XKB_KEY_End);
    TEST_CHECK(view.scrollY() == view.maxScrollY() && view.maxScrollY() > 0.0F);
    rig.key(XKB_KEY_Home);
    TEST_CHECK(view.scrollY() == 0.0F);
    // The keys are the focused view's alone, and a held modifier other than Shift is not for them.
    TEST_CHECK(!view.takeKey(XKB_KEY_Down, KeyMod::Ctrl));
    TEST_CHECK(!view.takeKey(XKB_KEY_Down, KeyMod::Alt));
    rig.rig.dispatcher.setFocus(nullptr);
    TEST_CHECK(!view.takeKey(XKB_KEY_Down, 0));
  }
  // A stand-in for the file list: a real area of the scene that has the keyboard.
  InputArea* addList(SelectRig& rig) {
    auto list = std::make_unique<InputArea>();
    list->setFocusable(true);
    auto* area = static_cast<InputArea*>(rig.rig.view->addChild(std::move(list)));
    rig.rig.dispatcher.setFocus(area);
    return area;
  }

  // A hex dump, a refusal, a loading view and an empty file cannot be selected, so a click on them takes no focus.
  void aViewThatCannotBeSelectedTakesNoFocus(::test::SceneCapture& capture) {
    const std::string key =
        "-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXktdjEAAAAA\n-----END OPENSSH PRIVATE KEY-----\n";
    const std::vector<std::pair<std::string, TextDocumentState>> kinds{
        {std::string(
             "\x7F"
             "ELF\x02\x01\x01\x00",
             8
         ),
         TextDocumentState::NotText},
        {key, TextDocumentState::PrivateKey},
        {"", TextDocumentState::Shown},
    };
    for (const auto& [bytes, state] : kinds) {
      SelectRig rig(capture);
      auto* list = addList(rig);
      rig.show(textOf(bytes, bytes.starts_with("-----") ? "id.pem" : "program"));
      TEST_CHECK(rig.shown->state == state);
      rig.click({60.0F, 40.0F});
      TEST_CHECK(rig.rig.dispatcher.focusedArea() == list);
    }
    SelectRig loading(capture);
    auto* list = addList(loading);
    loading.rig.view->showLoading();
    loading.rig.settle();
    loading.click({60.0F, 40.0F});
    TEST_CHECK(loading.rig.dispatcher.focusedArea() == list);
    // Text that can be selected takes it.
    SelectRig text(capture);
    list = addList(text);
    text.show(textOf(kCode, "a.cpp"));
    text.click(text.point(at(1, 3)));
    TEST_CHECK(text.rig.dispatcher.focusedArea() == &text.rig.view->inputArea());
  }

  // The same view shown again, drawn at another size and given its colors keeps the keyboard it has.
  void theKeyboardStaysWithTheSameView(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.click(rig.point(at(1, 3)));
    auto* area = &rig.rig.view->inputArea();
    TEST_CHECK(rig.rig.dispatcher.focusedArea() == area);
    rig.rig.view->setTextSize(16);
    rig.rig.settle();
    TEST_CHECK(rig.rig.dispatcher.focusedArea() == area);
    TEST_CHECK(rig.rig.view->recolor(*rig.shown));
    rig.rig.settle();
    TEST_CHECK(rig.rig.dispatcher.focusedArea() == area);
    rig.show(textOf("other one\nother two\n", "b.cpp")); // another encoding is the same view with its text read again
    TEST_CHECK(rig.rig.dispatcher.focusedArea() == area);
  }

  // A view closed, or given another document, while a question to the worker is on its way: the answer is dropped.
  void closingWhileAQueryIsInFlightIsSafe(::test::SceneCapture& capture) {
    const auto pump = [](SelectRig& rig) {
      for (int i = 0; i < 100; ++i) {
        while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      (void)rig;
    };
    {
      SelectRig rig(capture);
      rig.show(textOf(lines(2000), "a.cpp"));
      rig.press(rig.point(at(5, 2)));
      rig.rig.frame(); // the press is asked of the worker
      rig.rig.dispatcher.setSceneRoot(nullptr);
      rig.rig.view.reset();
      pump(rig);
    }
    SelectRig rig(capture);
    rig.show(textOf(lines(2000), "a.cpp"));
    rig.press(rig.point(at(5, 2)));
    rig.rig.frame();
    rig.show(textOf(kCode, "b.cpp")); // another document while the press is asked
    rig.release({10.0F, 10.0F});
    pump(rig);
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    rig.copy();
    TEST_CHECK(rig.copied() == "int alpha = 1;\nint beta = 2;\nint gamma = 3;\nint delta = 4;");
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(testPalette());
  aDragBelowTheViewScrollsAndExtends(*capture);
  aDragAboveTheViewScrollsUpToTheStart(*capture);
  aDragBelowTheEndStopsAtTheEnd(*capture);
  theScrollingKeysMoveTheFocusedView(*capture);
  aViewThatCannotBeSelectedTakesNoFocus(*capture);
  theKeyboardStaysWithTheSameView(*capture);
  closingWhileAQueryIsInFlightIsSafe(*capture);
  std::println("text-tile-view-select-scroll: all checks passed");
  return 0;
}
