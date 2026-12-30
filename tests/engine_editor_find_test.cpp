#include "engine_editor_rig.h"
#include "i18n/i18n.h"
#include "render/animation/animation_manager.h"
#include "temp_folder.h"
#include "ui/controls/button.h"
#include "ui/controls/find_bar.h"
#include "ui/controls/input.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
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
    later.write("z"); // over the match that F3 goes to, which is not known yet
    later.says("No matches");
    TEST_CHECK(later.content() == "z bx y\n");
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

  // Engines this process started that still run, the scripts in place of one as well.
  std::size_t children() {
    std::size_t count = 0;
    for (const auto& thread : std::filesystem::directory_iterator("/proc/self/task")) {
      std::ifstream list(thread.path() / "children");
      count += static_cast<std::size_t>(std::distance(std::istream_iterator<int>(list), std::istream_iterator<int>()));
    }
    return count;
  }

  // A pattern is looked for beside the text's engine, which goes on answering, for a few seconds at most, and by one
  // engine whatever is typed meanwhile. The first engine of this script works; while `slow` is there, others hang.
  // Where the field was opened goes along with its text when the file is taken over again.
  void keepsTheOrigin(::test::SceneCapture& capture) {
    FindRig rig(capture, "one a\none b\none c\n");
    rig.select({caret(6)});
    rig.press('f', kCtrl);
    rig.write("one");
    rig.says("2 of 3");
    rig.text->reload("one z\none a\none b\none c\n");
    rig.says("3 of 4");
    rig.press(XKB_KEY_BackSpace);
    rig.says("3 of 4");
    TEST_CHECK(rig.selections() == Selections{range(12, 14)});
  }

  // So does what was in view: what is not found any more leads back to the same picture of it.
  void keepsTheViewOfTheOrigin(::test::SceneCapture& capture) {
    const auto lines = [](int from, int to) {
      std::string out;
      for (int i = from; i < to; ++i) {
        out += std::format("line {}\n", i);
      }
      return out;
    };
    const auto text = lines(100, 400) + "zebra\n" + lines(400, 700);
    FindRig rig(capture, text);
    rig.height = 600;
    rig.select({caret(static_cast<std::uint32_t>(text.find("line 200")))});
    rig.settle();
    rig.view->scrollTo(0, rig.view->scrollY() + 200); // the bar does not cover the caret
    rig.settle();
    const auto y = rig.view->caretRect()->y;
    const auto wrapped = rig.view->wrapped();
    // The last time long lines, of which there are none, are whole again before it goes back.
    const std::array now{lines(10, 40) + text, text.substr(text.find("line 130")), lines(20, 60) + text};
    for (std::size_t i = 0; i < now.size(); ++i) {
      const bool turns = i + 1 == now.size();
      if (turns) {
        rig.view->setWrapped(true);
        rig.settle();
      }
      rig.press('f', kCtrl);
      rig.write("zebra");
      rig.says("1 of 1");
      TEST_CHECK(rig.selections().front().start() == rig.content().find("zebra"));
      rig.text->reload(now[i]);
      rig.says("1 of 1");
      rig.view->setWrapped(wrapped && !turns);
      rig.settle();
      rig.write("q");
      rig.says("No matches");
      TEST_CHECK(rig.selections() == Selections{caret(static_cast<std::uint32_t>(now[i].find("line 200")))});
      const auto at = rig.view->caretRect();
      TEST_CHECK(at && std::abs(at->y - y) < 1);
      rig.press(XKB_KEY_Escape);
      rig.settle();
    }
  }

  // The caret's line is not under the bar, also when it is a new one that is not here yet.
  void keepsTheCaretInView(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; i < 16; ++i) {
      text += "one\n";
    }
    FindRig rig(capture, text);
    // Room for the line that comes, only just: the bar takes it.
    rig.height = rig.heightOf(18.6F);
    rig.select({caret(static_cast<std::uint32_t>(text.size()))});
    (void)rig.settle();
    TEST_CHECK(rig.view->scrollY() == 0);
    rig.text->reload("one\n" + text);
    Rig::until([&] { return rig.text->settled(); });
    rig.press('f', kCtrl);
    (void)rig.settle();
    const auto at = rig.view->caretRect();
    TEST_CHECK(at && at->y >= 0 && at->y + at->height <= rig.bar().y());
    TEST_CHECK(rig.view->scrollY() > 0); // it was not free of the bar by itself
  }

  // Read as a pattern right after it was typed: the answer for the plain text is not for this question.
  void changesTheQuestion(::test::SceneCapture& capture) {
    FindRig rig(capture, "none\none one. one\n");
    rig.select({caret(5)});
    rig.press('f', kCtrl);
    (void)rig.settle();
    const auto& pattern = *rig.bar().children()[2]->children()[2];
    float x = 0;
    float y = 0;
    Node::absolutePosition(&pattern, x, y);
    rig.dispatcher.pointerEnter(x + (pattern.width() / 2), y + (pattern.height() / 2), ++rig.serial);
    rig.write("."); // one letter, so that the only answer on its way is the one for the text
    rig.click(x + (pattern.width() / 2), y + (pattern.height() / 2));
    rig.says("5 of 16");
    TEST_CHECK(rig.selections() == Selections{range(5, 6)});
  }

  void waitsForNoPattern(::test::SceneCapture& capture) {
    const std::string real = program().value();
    const luciole::test::TempFolder folder("luciole-find-test");
    const auto script = folder.path() / "engine";
    const auto slow = folder.path() / "slow";
    std::ofstream(script) << std::format("#!/bin/sh\n[ -e '{}' ] && exec sleep 60\nexec '{}'\n", slow.native(), real);
    std::filesystem::permissions(script, std::filesystem::perms::owner_all);
    g_setenv("INCANT_ENGINE", script.c_str(), TRUE);
    {
      FindRig rig(capture, "a1 a2\n");
      // Well before a search would give up by itself.
      const auto runs = [](std::size_t engines, std::source_location caller = std::source_location::current()) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
        Rig::until([&] { return children() == engines || std::chrono::steady_clock::now() > end; });
        luciole::test::check(children() == engines, "as many engines run", caller);
      };
      const auto hold = [&](bool holds) {
        if (holds) {
          std::ofstream(slow) << "";
        } else {
          std::filesystem::remove(slow);
        }
      };
      const auto gaveUp = i18n::tr("editing.find.gave-up");
      rig.press('h', kCtrl);
      const auto& pattern = *rig.bar().children()[2]->children()[2];
      const auto& all = *rig.bar().children()[3]->children()[2];
      rig.clickNode(pattern);
      rig.write("a(.)");
      rig.says("1 of 2");
      runs(1); // the text's only
      hold(true);
      rig.write("|b");
      runs(2);
      rig.write("c"); // another question ends the search for the one before
      runs(1);
      runs(2);
      rig.clickNode(pattern); // so does one for a plain text
      runs(1);
      rig.says("No matches");
      rig.clickNode(pattern);
      for (int i = 0; i < 3; ++i) {
        rig.press(XKB_KEY_BackSpace);
      }
      runs(2);
      const auto start = std::chrono::steady_clock::now();
      rig.focus();
      rig.select({caret(5)});
      rig.write("x");
      (void)rig.settle();
      TEST_CHECK(rig.content() == "a1 a2x\n");
      TEST_CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(2));
      rig.says(gaveUp);
      TEST_CHECK(!rig.input(rig.bar().queryArea()).invalid() && !rig.text->stopped());
      runs(1);
      // While someone types, none looks for matches of the text as it was.
      rig.dispatcher.setFocus(&rig.bar().queryArea());
      rig.write("|b");
      runs(2);
      rig.focus();
      std::size_t least = 2;
      for (int i = 0; i < 20; ++i) {
        rig.write(i % 2 == 0 ? "y" : "z");
        const auto next = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        Rig::until([&] { return std::chrono::steady_clock::now() > next; });
        least = std::min(least, children());
      }
      TEST_CHECK(least == 1);
      for (int i = 0; i < 20; ++i) {
        rig.press(XKB_KEY_BackSpace);
      }
      rig.dispatcher.setFocus(&rig.bar().queryArea());
      rig.press(XKB_KEY_BackSpace);
      rig.press(XKB_KEY_BackSpace);
      rig.says(gaveUp);
      // All are replaced only with a pattern that was found in time, and only when that was just asked for.
      rig.dispatcher.setFocus(&rig.bar().replacementArea());
      rig.write("b");
      rig.clickNode(all);
      runs(2); // it is looked for again
      rig.view->setShown(false);
      hold(false);
      rig.view->setShown(true);
      rig.says("1 of 2");
      TEST_CHECK(rig.content() == "a1 a2x\n");
      hold(true);
      rig.dispatcher.setFocus(&rig.bar().queryArea());
      rig.write(")");
      rig.press(XKB_KEY_BackSpace);
      runs(2);
      rig.clickNode(all);
      Rig::until([] { return children() == 1; });
      rig.says(gaveUp);
      hold(false);
      rig.focus();
      rig.select({caret(6)});
      rig.press('h', kCtrl);
      rig.says("Found: 2");
      TEST_CHECK(rig.content() == "a1 a2x\n");
      hold(true);
      rig.dispatcher.setFocus(&rig.bar().queryArea());
      rig.write("a(.)|c"); // over the query, which is selected
      runs(2);
      rig.says(gaveUp);
      hold(false);
      rig.clickNode(all);
      rig.says("No matches");
      TEST_CHECK(rig.content() == "b bx\n");
      // Hidden, or closed, it is not looked for.
      hold(true);
      rig.dispatcher.setFocus(&rig.bar().queryArea());
      rig.write("|d");
      runs(2);
      rig.view->setShown(false);
      runs(1);
      rig.view->setShown(true); // asks for the text to look in
      rig.view->setShown(false);
      std::size_t most = 0;
      const auto rested = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
      Rig::until([&] {
        most = std::max(most, children());
        return std::chrono::steady_clock::now() > rested;
      });
      TEST_CHECK(most == 1);
      rig.view->setShown(true);
      runs(2);
      rig.press(XKB_KEY_Escape);
      runs(1);
    }
    g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
  }

  // The places of a pattern are those in the text, whatever its line breaks are and with a byte order mark before it.
  void findsPatternsInAnyFile(::test::SceneCapture& capture) {
    FindRig rig(capture, "\xEF\xBB\xBFone\r\nt2\r\n");
    rig.press('f', kCtrl);
    rig.clickNode(*rig.bar().children()[2]->children()[2]);
    rig.write("\\d");
    rig.says("1 of 1");
    TEST_CHECK(rig.selections() == Selections{range(6, 7)});
  }

  // Beyond the matches the search stopped at nothing is known of the pattern's time, so it cannot replace them all. A
  // plain text can.
  void replacesAllOfAPatternOnlyWhenAllAreFound(::test::SceneCapture& capture) {
    const std::string text = std::string(10'000, 'a') + "\n";
    FindRig rig(capture, text);
    rig.press('h', kCtrl);
    const auto& pattern = *rig.bar().children()[2]->children()[2];
    const auto& all = *rig.bar().children()[3]->children()[2];
    rig.clickNode(pattern);
    rig.write("a");
    rig.dispatcher.setFocus(&rig.bar().replacementArea());
    rig.write("b");
    rig.clickNode(all); // before the matches are known
    rig.says(i18n::tr("editing.find.too-many"));
    rig.press(XKB_KEY_F3);
    rig.says("1 of 10000+");
    rig.clickNode(all);
    rig.says(i18n::tr("editing.find.too-many"));
    TEST_CHECK(!rig.input(rig.bar().queryArea()).invalid() && rig.content() == text);
    rig.press(XKB_KEY_Return); // one is still replaced
    rig.says("1 of 9999");
    rig.clickNode(all);
    rig.says("No matches");
    rig.focus();
    rig.press('z', kCtrl);
    rig.press('z', kCtrl);
    rig.says("1 of 10000+"); // the pattern still
    rig.press(XKB_KEY_F3);
    rig.says("2 of 10000+");
    rig.clickNode(pattern);
    rig.says("1 of 10000+");
    rig.clickNode(all);
    rig.says("No matches");
    TEST_CHECK(rig.content() == std::string(10'000, 'b') + "\n");
  }

  // Questions for a plain text go to the text's engine one at a time, not letter by letter.
  void asksOneAtATime(::test::SceneCapture& capture) {
    FindRig rig(capture, std::string(1'000'000, 'a') + "\n");
    rig.press('f', kCtrl);
    rig.write("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    rig.says("1 of 10000+");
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

  void buttonsIn(const Node& node, std::vector<const Button*>& found) {
    if (const auto* button = dynamic_cast<const Button*>(&node)) {
      found.push_back(button);
    }
    for (const auto& child : node.children()) {
      buttonsIn(*child, found);
    }
  }

  // A clicked button has its colors on their way, and the bar goes with them: by the X itself, else by Escape right
  // after. Nothing of the bar is animated any more then, and the text keeps what was typed.
  void goesWithColorsOnTheWay(::test::SceneCapture& capture) {
    constexpr std::size_t kButtons = 9;
    constexpr std::size_t kClose = 2; // the X, which goes first
    for (std::size_t i = 0; i < kButtons; ++i) {
      const std::size_t at = (kClose + i) % kButtons;
      AnimationManager animations; // outlives the view
      FindRig rig(capture, "one two One\n");
      rig.view->setAnimationManager(&animations);
      rig.type("x");
      rig.press('h', kCtrl);
      rig.write("one");
      rig.says("1 of 2");
      std::vector<const Button*> buttons;
      buttonsIn(rig.bar(), buttons);
      TEST_CHECK(buttons.size() == kButtons);

      rig.clickNode(*buttons[at]);
      TEST_CHECK((rig.view->findBar() == nullptr) == (at == kClose));
      if (at != kClose) {
        TEST_CHECK(animations.hasActive());
        rig.press(XKB_KEY_Escape); // it waits its turn behind what the button asked for
        Rig::until([&] { return rig.view->findBar() == nullptr; });
      }
      TEST_CHECK(rig.view->findBar() == nullptr);
      TEST_CHECK(!animations.hasActive());

      Rig::pump(); // the bar is destroyed
      std::this_thread::sleep_for(std::chrono::milliseconds(Style::animFast + 20));
      animations.tick(0);
      rig.dispatcher.syncPointerHover(); // the pointer is where the button was
      rig.settle();
      TEST_CHECK(rig.content().starts_with('x'));
    }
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
  waitsForNoPattern(*capture);
  changesTheQuestion(*capture);
  keepsTheOrigin(*capture);
  keepsTheViewOfTheOrigin(*capture);
  keepsTheCaretInView(*capture);
  replacesAllOfAPatternOnlyWhenAllAreFound(*capture);
  findsPatternsInAnyFile(*capture);
  restsWhileHidden(*capture);
  staysOutWithoutKeyboard(*capture);
  goesWithColorsOnTheWay(*capture);
  return 0;
}
