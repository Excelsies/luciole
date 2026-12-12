#include "text_tile_view_select_rig.h"
#include "ui/style.h"

#include <chrono>
#include <print>
#include <string>
#include <thread>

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
  std::println("text-tile-view-select-scroll: all checks passed");
  return 0;
}
