#include "engine_editor_rig.h"
#include "ui/controls/find_bar.h"
#include "ui/controls/input.h"

#include <algorithm>
#include <string>

// Finding and replacing in the text through the bar: what is found and shown, going through it, patterns that are
// wrong, edits that come between, and a bar that is closed.
namespace {
  using namespace luciole::test::engine;
  using luciole::FindBar;

  constexpr std::uint32_t kCtrl = KeyMod::Ctrl;
  constexpr std::uint32_t kShift = KeyMod::Shift;
  using Selections = std::vector<Selection>;

  Selection range(std::uint32_t from, std::uint32_t to) { return {.anchor = from, .head = to}; }

  struct FindRig : Rig {
    FindRig(::test::SceneCapture& capture, std::string_view content, std::string_view name = "a.txt")
        : Rig(capture, content, name) {
      view->hooks.focusWanted = [this](InputArea& area) { dispatcher.setFocus(&area); };
      focus();
      settle();
    }
    FindBar& bar() { return *view->findBar(); }
    // A key as the page offers it: the editor first.
    void press(std::uint32_t sym, std::uint32_t modifiers = 0, std::uint32_t utf32 = 0) {
      TEST_CHECK(view->key({.sym = sym, .utf32 = utf32, .modifiers = modifiers, .pressed = true, .preedit = false}));
    }
    void write(std::string_view ascii) {
      for (const char c : ascii) {
        const auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(c));
        press(code, 0, code);
      }
    }
    // Until the bar says this.
    void says(std::string_view outcome, std::source_location caller = std::source_location::current()) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
      const auto said = [&] { return text->settled() && view->findBar() != nullptr && bar().outcome() == outcome; };
      while (!said() && std::chrono::steady_clock::now() < deadline) {
        pump();
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
      if (!said()) {
        std::println(
            "line {}: '{}' instead of '{}'", caller.line(), view->findBar() ? bar().outcome() : "no bar", outcome
        );
        luciole::test::check(false, "the bar said what it finds", caller);
      }
      settle(caller);
    }
    void clickNode(const Node& node) {
      settle();
      float x = 0;
      float y = 0;
      Node::absolutePosition(&node, x, y);
      dispatcher.pointerEnter(x + (node.width() / 2), y + (node.height() / 2), ++serial);
      click(x + (node.width() / 2), y + (node.height() / 2));
    }
    Input& input(InputArea& area) { return *dynamic_cast<Input*>(area.parent()); }
  };

  void goesThroughMatches(::test::SceneCapture& capture) {
    FindRig rig(capture, "one two One\nnone\n");
    TEST_CHECK(rig.view->findBar() == nullptr);
    const auto plain = rig.settle();
    rig.press('f', kCtrl);
    TEST_CHECK(&rig.view->keyArea() == &rig.bar().queryArea() && rig.bar().focused() != nullptr);
    rig.write("one");
    rig.says("1 of 3");
    TEST_CHECK(rig.selections() == Selections{range(0, 3)} && rig.content() == "one two One\nnone\n");
    keep(rig.settle(), "engine-editor-find", 1);
    rig.press(XKB_KEY_Return);
    rig.says("2 of 3");
    TEST_CHECK(rig.selections() == Selections{range(8, 11)});
    rig.press(XKB_KEY_F3);
    rig.press(XKB_KEY_F3); // over the end, before the first has arrived
    rig.says("1 of 3");
    rig.press(XKB_KEY_F3, kShift);
    rig.says("3 of 3");
    TEST_CHECK(rig.selections() == Selections{range(13, 16)});
    // Back in the text, Escape closes the bar before it leaves the editor.
    rig.focus();
    TEST_CHECK(&rig.view->keyArea() == &rig.view->inputArea());
    rig.press(XKB_KEY_Escape);
    TEST_CHECK(rig.view->findBar() == nullptr && rig.escapes == 0);
    rig.press(XKB_KEY_Escape);
    TEST_CHECK(rig.escapes == 1);
    rig.select({caret(0)});
    rig.key(XKB_KEY_Left);                       // the caret as it was, not yet blinked
    TEST_CHECK(rig.settle().rgba == plain.rgba); // nothing of it is left
  }

  void matchesAsAsked(::test::SceneCapture& capture) {
    FindRig rig(capture, "one two One\nnone a.b axb\n");
    rig.select({range(0, 3)});
    rig.press('f', kCtrl); // what is selected is looked for
    rig.says("1 of 3");
    const auto toggle = [&](std::size_t index) {
      const auto& row = *rig.bar().children()[2];
      rig.clickNode(*row.children()[index]);
      TEST_CHECK(rig.bar().focused() != nullptr); // the keyboard stays in the field
    };
    toggle(0);
    rig.says("1 of 2"); // match case
    toggle(1);
    rig.says("1 of 1"); // whole words
    toggle(1);
    toggle(0);
    rig.press('a', kCtrl);
    rig.write("a.b");
    rig.says("1 of 1");
    toggle(2);
    rig.says("1 of 2"); // a pattern
    rig.write("(");
    const auto isWrong = [&] {
      Rig::until([&] { return rig.bar().outcome().starts_with("the pattern is wrong at byte"); });
    };
    isWrong();
    TEST_CHECK(rig.input(rig.bar().queryArea()).invalid());
    rig.press(XKB_KEY_F3); // nothing to go to
    rig.press(XKB_KEY_BackSpace);
    rig.says("1 of 2");
    TEST_CHECK(!rig.input(rig.bar().queryArea()).invalid());
    rig.write("(");
    isWrong();
    rig.press(XKB_KEY_F3); // nor once something else is looked for
    rig.focus();
    rig.select({range(8, 11)});
    rig.press('f', kCtrl);
    rig.says("2 of 3");
    rig.write("zzz");
    rig.says("No matches");
    rig.press(XKB_KEY_Return);
    rig.press('a', kCtrl);
    rig.press(XKB_KEY_BackSpace);
    rig.says("");
  }

  void replaces(::test::SceneCapture& capture) {
    FindRig rig(capture, "a1 b2 a3 a4\n");
    rig.press('h', kCtrl);
    TEST_CHECK(rig.bar().replaces());
    rig.write("a(.)");
    const auto& row = *rig.bar().children()[2];
    rig.clickNode(*row.children()[2]);
    rig.says("1 of 3");
    // Asked for again, it goes on with the pattern: from its field, and from the text with a match selected.
    rig.press('h', kCtrl);
    TEST_CHECK(rig.bar().query() == "a(.)" && rig.bar().outcome() == "1 of 3");
    rig.focus();
    rig.press('h', kCtrl);
    TEST_CHECK(rig.bar().query() == "a(.)" && rig.bar().focused() == &rig.bar().queryArea());
    rig.press(XKB_KEY_Tab);
    TEST_CHECK(rig.bar().focused() == &rig.bar().replacementArea());
    rig.write("a$1a9");
    keep(rig.settle(), "engine-editor-replace", 1);
    rig.press(XKB_KEY_Return);
    // The new text holds two matches itself, and the next one is past it.
    rig.says("3 of 4");
    TEST_CHECK(rig.content() == "a1a9 b2 a3 a4\n" && rig.selections() == Selections{range(8, 10)});
    rig.press('z', kCtrl); // the field's own undo, not the text's
    TEST_CHECK(rig.content() == "a1a9 b2 a3 a4\n");
    rig.press('a', kCtrl);
    rig.write("x");
    const auto& last = *rig.bar().children()[3];
    rig.clickNode(*last.children()[2]);
    rig.says("No matches");
    TEST_CHECK(rig.content() == "xx b2 x x\n");
    rig.press(XKB_KEY_Return); // nothing is left
    rig.press(XKB_KEY_Escape);
    rig.press('z', kCtrl); // all of them in one step
    rig.settle();
    TEST_CHECK(rig.content() == "a1a9 b2 a3 a4\n");
    // One that is not selected is shown first, and replaced with the next key.
    rig.select({caret(6)});
    rig.press('h', kCtrl);
    rig.write("a3");
    rig.says("1 of 1");
    rig.focus();
    rig.select({range(0, 11)}); // a match inside a longer selection is not one that was shown
    rig.dispatcher.setFocus(&rig.bar().replacementArea());
    rig.write("y");
    rig.press(XKB_KEY_Return);
    rig.says("1 of 1");
    TEST_CHECK(rig.content() == "a1a9 b2 a3 a4\n");
    rig.press(XKB_KEY_Return);
    rig.says("No matches");
    TEST_CHECK(rig.content() == "a1a9 b2 y a4\n");
  }

  // Edits while the bar is open: old places are not shown, and the new ones come once the typing rests.
  void followsTheText(::test::SceneCapture& capture) {
    FindRig rig(capture, "aa aa\n");
    rig.press('f', kCtrl);
    rig.write("aa");
    rig.says("1 of 2");
    const auto framed = rig.view->quads();
    rig.focus();
    rig.select({caret(5)});
    rig.says("Found: 2");
    const auto start = std::chrono::steady_clock::now();
    rig.write(" ");
    rig.write("a");
    (void)rig.settle();
    const auto quads = rig.view->quads();
    if (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(150)) {
      TEST_CHECK(quads < framed); // the frames of both are gone: eight lines less, two characters and a caret more
    }
    rig.write("a");
    rig.press(XKB_KEY_F3); // which does not wait for the rest
    rig.says("1 of 3");
    rig.write("b");
    rig.says("Found: 2");
    // Many matches are counted as far as the engine looks.
    FindRig many(capture, std::string(20'000, 'x') + "\n");
    many.press('f', kCtrl);
    many.write("x");
    many.says("1 of 10000+");
    // An edit while the question is on its way: the places in the answer are not those of the text.
    FindRig edited(capture, "b aa\n");
    edited.press('f', kCtrl);
    edited.write("aa");
    edited.focus();
    edited.write("x");
    edited.says("Found: 1");
    TEST_CHECK(edited.content() == "xb aa\n" && edited.selections() == Selections{caret(1)});
    // Typed and asked for again before the first letter was answered: the match of that letter is not the query.
    FindRig fast(capture, "one two\n");
    fast.press('f', kCtrl);
    fast.write("t");
    fast.says("1 of 1");
    fast.write("wo");
    fast.press('h', kCtrl);
    Rig::until([&] { return fast.selections() == Selections{range(4, 7)}; });
    TEST_CHECK(fast.bar().query() == "two");
    // A step asked for before an edit was answered is taken once the new matches are known.
    FindRig later(capture, "aa b aa\n");
    later.press('f', kCtrl);
    later.write("aa");
    later.says("1 of 2");
    later.focus();
    later.select({caret(4)});
    later.says("Found: 2");
    later.write("x");
    later.press(XKB_KEY_F3);
    later.says("2 of 2");
    TEST_CHECK(later.selections() == Selections{range(6, 8)});
    later.focus();
    later.write("y");
    later.press(XKB_KEY_F3);
    later.write("z"); // typed on: the caret stays with it
    later.says("Found: 1");
    TEST_CHECK(later.content() == "aa bx yz\n");
    // Closed and opened again with a question on its way: its answer is not for the new query.
    FindRig again(capture, "ab\n");
    again.press('f', kCtrl);
    again.write("a");
    again.press(XKB_KEY_Escape);
    again.press('f', kCtrl);
    again.write("b");
    again.says("1 of 1");
    TEST_CHECK(again.selections() == Selections{range(1, 2)});
    // Closed with a question on its way.
    many.write("x");
    many.press(XKB_KEY_Escape);
    (void)many.settle();
    TEST_CHECK(many.view->findBar() == nullptr && many.dispatcher.focusedArea() == &many.view->inputArea());
    many.write("y");
    (void)many.settle();
  }

  // A slow pattern holds up every text of the engine, so what is typed meanwhile is asked for once, not letter by
  // letter.
  void asksOneAtATime(::test::SceneCapture& capture) {
    FindRig rig(capture, std::string(1'000'000, 'a') + "\n");
    rig.press('f', kCtrl);
    const auto& row = *rig.bar().children()[2];
    rig.clickNode(*row.children()[2]);
    rig.write("(.*)(.*)(.*)(.*)");
    rig.says("1 of 2");
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto start = now();
    rig.write("x");
    rig.says("No matches");
    const auto one = now() - start;
    rig.write("xxxxxxxxxxxxxxxxxxxxxxxx");
    const auto typed = now();
    rig.focus();
    rig.write("b"); // which the engine takes after the questions before it
    (void)rig.settle();
    TEST_CHECK(now() - typed < 6 * one);
  }

  // Hidden, the view looks for nothing; shown again, it has the matches of the text as it is.
  void restsWhileHidden(::test::SceneCapture& capture) {
    FindRig rig(capture, "aa\n");
    rig.press('f', kCtrl);
    rig.write("aa");
    rig.says("1 of 1");
    rig.focus();
    rig.select({caret(2)});
    rig.says("Found: 1");
    rig.write("aa");
    rig.view->setShown(false);
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
    Rig::until([&] { return std::chrono::steady_clock::now() > until; });
    TEST_CHECK(rig.bar().outcome() == "Found: 1");
    rig.view->setShown(true);
    rig.says("Found: 2");
  }

  void staysOutWithoutKeyboard(::test::SceneCapture& capture) {
    Rig rig(capture, "one\n");
    rig.focus();
    rig.settle();
    rig.key('f', kCtrl);
    TEST_CHECK(rig.view->findBar() == nullptr);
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
  goesThroughMatches(*capture);
  matchesAsAsked(*capture);
  replaces(*capture);
  followsTheText(*capture);
  asksOneAtATime(*capture);
  restsWhileHidden(*capture);
  staysOutWithoutKeyboard(*capture);
  return 0;
}
