#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "desktop_palette_fixtures.h"
#include "engine_editor_wrap_rig.h"

#include <csignal>
#include <memory>
#include <print>
#include <random>

// What broken lines ask of the engine, and that nothing they wait for outlives them.
using namespace luciole::test::engine;
namespace incant = luciole::incant;

namespace {
  constexpr int kLayOut = request::kLayOut;
  constexpr int kLook = request::kLook;
  constexpr int kView = 3;

  int all(const std::map<int, int>& asked) {
    int out = 0;
    for (const auto& [operation, count] : asked) {
      out += count;
    }
    return out;
  }

  // Lines that are whole ask for what they did before there were others.
  void asksNothingNewForWholeLines(::test::SceneCapture& capture, Listener& listener) {
    Rig rig(capture, prose(100'000));
    (void)listener.asked();
    rig.focus();
    rig.settle();
    rig.key(XKB_KEY_End, KeyMod::Ctrl);
    rig.settle();
    rig.width = 300;
    rig.settle();
    auto asked = listener.asked();
    TEST_CHECK(!asked.contains(kLayOut) && !asked.contains(kLook) && asked.contains(kView));
    rig.view->setTabWidth(8); // the engine counts no cells for them
    rig.settle();
    TEST_CHECK(all(listener.asked()) == 0);
  }

  void asksSparingly(::test::SceneCapture& capture, Listener& listener) {
    WrapRig rig(capture, prose(100'000));
    rig.focus();
    rig.settle();
    auto asked = listener.asked();
    TEST_CHECK(asked[kLayOut] >= 1 && asked[kLayOut] <= 2); // the second when the numbers need more room
    for (const std::uint32_t width : {8U, 8U, 4U, 0U}) {    // the last is the same as 4
      rig.view->setTabWidth(width);
      rig.settle();
    }
    asked = listener.asked();
    TEST_CHECK(asked[kLayOut] == 2 && all(asked) == 2);
    // At rest there is no frame and no request.
    const auto frames = rig.framesAsked;
    const auto rests = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
    while (std::chrono::steady_clock::now() < rests) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(rig.framesAsked <= frames + 1 && all(listener.asked()) == 0); // a blink of the caret
    // A frame or a caret that moves in view asks for no rows, and a key for no layout.
    rig.settle();
    rig.key(XKB_KEY_Down);
    rig.settle();
    asked = listener.asked();
    TEST_CHECK(!asked.contains(kLayOut) && !asked.contains(kLook));
    for (int i = 0; i < 20; ++i) {
      rig.type("word ");
      rig.settle();
    }
    asked = listener.asked();
    TEST_CHECK(!asked.contains(kLayOut) && !asked.contains(kLook));
    // A height asks for none either, nor does a width of as many cells.
    rig.height = 260;
    rig.settle();
    rig.width += 1;
    rig.settle();
    rig.width -= 1;
    rig.settle();
    asked = listener.asked();
    TEST_CHECK(asked[kLayOut] <= 2);
    // Of the widths a pane goes through only one is asked for at a time, and the last one comes.
    int frames2 = 0;
    for (int width = 400; width >= 200; width -= 2, ++frames2) {
      rig.width = width;
      (void)rig.frame();
    }
    rig.settle();
    asked = listener.asked();
    TEST_CHECK(asked[kLayOut] >= 1 && asked[kLayOut] <= frames2);
    // Hidden, it asks for nothing, whatever happens to its size and its text.
    rig.view->setShown(false);
    (void)listener.asked();
    rig.width = 500;
    (void)rig.frame();
    rig.view->setTextSize(20);
    (void)rig.frame();
    rig.view->setWrapped(false);
    (void)rig.frame();
    rig.view->setWrapped(true);
    (void)rig.frame();
    TEST_CHECK(all(listener.asked()) == 0);
    rig.view->setShown(true);
    rig.settle();
    asked = listener.asked();
    // One for the size it had, which is asked for before the new one is known.
    TEST_CHECK(asked[kLayOut] >= 1 && asked[kLayOut] <= 2 && rig.rows().layout != 0);
    // Another view of the text has it as that one wants it, whatever the one before left it in.
    for (const bool counts : {false, true, false}) {
      if (counts) {
        rig.width -= 60;
        (void)rig.frame();
      }
      rig.dispatcher.setSceneRoot(nullptr);
      rig.view.reset();
      rig.makeView();
      rig.view->setWrapped(counts);
      rig.settle();
      TEST_CHECK((rig.rows().layout != 0) == counts && (rig.view->maxScrollX() == 0) == counts);
    }
  }

  // What somebody else does to the text of a hidden view, such as a line that needs a wider column of numbers, waits
  // until it is shown.
  void asksNothingWhileHidden(::test::SceneCapture& capture, Listener& listener) {
    std::string text;
    for (int i = 0; i < 998; ++i) {
      text += "a line\n";
    }
    WrapRig rig(capture, text);
    rig.settle();
    rig.view->setShown(false);
    (void)listener.asked();
    rig.text->edit(request::changePlaces("a line", "a\nb\nc", {0}));
    Rig::until([&] { return rig.text->settled(); });
    TEST_CHECK(rig.rows().lineCount == 1001);
    auto asked = listener.asked();
    TEST_CHECK(!asked.contains(kLayOut) && !asked.contains(kLook) && all(asked) == 1);
    rig.view->setShown(true);
    rig.settle();
    asked = listener.asked();
    TEST_CHECK(asked[kLayOut] == 1);
  }

  // Of a text that takes long to count, no layout is asked for before the one before it is there.
  void oneAtATime(::test::SceneCapture& capture, Listener& listener) {
    WrapRig rig(capture, prose(12'000'000));
    (void)rig.frame();
    (void)listener.asked();
    int least = 0;
    bool counting = false;
    // Until some widths were asked for while the engine was at one.
    for (int i = 0; i < 400; ++i) {
      rig.width = 300 + ((i * 37) % 300);
      const auto shown = rig.rows().layout;
      (void)rig.frame();
      counting = counting || rig.text->laysOut();
      least += rig.rows().layout != shown ? 1 : 0;
    }
    rig.settle();
    auto asked = listener.asked();
    TEST_CHECK(counting && asked[kLayOut] <= least + 2);
    // Keys are answered meanwhile, in the layout before.
    rig.focus();
    rig.settle();
    const auto lines = rig.rows().lineCount;
    rig.width = 333;
    (void)rig.frame();
    TEST_CHECK(rig.text->laysOut());
    rig.type("\r");
    rig.key(XKB_KEY_Return);
    Rig::until([&] { return rig.rows().lineCount > lines; });
    rig.settle();
    TEST_CHECK(rig.content().starts_with('\n'));
  }

  // Nothing calls into a view, a text or an engine that has gone, whenever it goes.
  void goesAtAnyMoment(::test::SceneCapture& capture) {
    const auto content = prose(3'000'000);
    std::mt19937 random(7);
    for (int round = 0; round < 24; ++round) {
      auto rig = std::make_unique<WrapRig>(capture, content);
      const int frames = static_cast<int>(random() % 5);
      for (int i = 0; i < frames; ++i) {
        rig->width = 200 + static_cast<int>(random() % 300);
        (void)rig->frame();
      }
      if (round % 3 == 0) {
        rig->view->scrollToLine(20'000);
      }
      rig->dispatcher.setSceneRoot(nullptr);
      if (round % 4 == 1) {
        ::kill(incant::Engine::shared(program().value()).value()->pid(), SIGKILL);
        Rig::until([&] { return rig->text->stopped(); });
        (void)rig->frame();
        (void)rig->frame();
        const auto frames = rig->framesAsked;
        Rig::pump();
        TEST_CHECK(rig->framesAsked == frames); // nothing is waited for
      }
      if (round % 2 == 0) {
        rig->view.reset(); // before its text, which goes on
        rig->text->edit(request::insert("x"));
        Rig::pump();
      } else if (rig->text->stopped()) {
        rig->view.reset();
      }
      rig.reset();
      for (int i = 0; i < 20; ++i) {
        Rig::pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
  }

  // A text that grows too large for it has whole lines from then on.
  void growsTooLarge(::test::SceneCapture& capture) {
    const auto line = prose(1'000'000);
    std::string large;
    constexpr std::size_t kMost = 32UL * 1024 * 1024;
    large.reserve(kMost);
    while (large.size() + line.size() <= kMost) {
      large += line;
    }
    WrapRig rig(capture, large);
    rig.settle();
    TEST_CHECK(rig.rows().layout != 0);
    rig.text->edit(request::insert(line));
    rig.settle();
    TEST_CHECK(rig.rows().layout == 0 && rig.view->wrapped() && rig.view->maxScrollX() > 0);
    // It is said again when someone wants it again, and refused.
    rig.view->setWrapped(false);
    rig.settle();
    rig.view->setWrapped(true);
    rig.settle();
    TEST_CHECK(rig.rows().layout == 0);
  }
} // namespace

int main() {
  if (!program()) {
    return 77;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  if (const Rig rig(*capture, "a"); !rig.view->mayWrap()) {
    // Such an engine breaks no lines, and wrapping changes nothing.
    WrapRig whole(*capture, prose(5000));
    whole.settle();
    TEST_CHECK(whole.view->maxScrollX() > 0 && whole.rows().layout == 0);
    return 0;
  }
  goesAtAnyMoment(*capture);
  growsTooLarge(*capture);
  Listener listener;
  asksNothingNewForWholeLines(*capture, listener);
  asksSparingly(*capture, listener);
  asksNothingWhileHidden(*capture, listener);
  oneAtATime(*capture, listener);
  return 0;
}
