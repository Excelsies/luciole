#include "engine_editor_rig.h"

#include <csignal>
#include <format>

using namespace luciole::test::engine;
namespace incant = luciole::incant;

namespace {
  using Selections = std::vector<Selection>;
  constexpr auto kCtrl = KeyMod::Ctrl;
  constexpr auto kShift = KeyMod::Shift;

  void typesAndUndoes(::test::SceneCapture& capture) {
    Rig rig(capture, "one\ntwo\n");
    rig.focus();
    rig.type("ab");
    rig.key(XKB_KEY_Return);
    rig.key(XKB_KEY_eacute, 0, 0xE9);
    TEST_CHECK(rig.content() == "ab\n\xC3\xA9one\ntwo\n" && rig.text->modified());
    rig.key(XKB_KEY_BackSpace);
    rig.key(XKB_KEY_Delete);
    TEST_CHECK(rig.content() == "ab\nne\ntwo\n");
    for (int i = 0; i < 6; ++i) {
      rig.key('z', kCtrl);
    }
    TEST_CHECK(rig.content() == "one\ntwo\n");
    rig.settle();
    TEST_CHECK(!rig.text->modified());
    for (int i = 0; i < 3; ++i) {
      rig.key('y', kCtrl);
      rig.key('Z', kCtrl | kShift);
    }
    TEST_CHECK(rig.content() == "ab\nne\ntwo\n");
    rig.key(XKB_KEY_End, kCtrl);
    rig.type("last word");
    rig.key(XKB_KEY_BackSpace, kCtrl);
    TEST_CHECK(rig.content() == "ab\nne\ntwo\nlast ");
    TEST_CHECK(rig.refusals.empty());
  }

  // A keystroke is typed, with its pair and its indentation; what is pasted goes in as it is.
  void closesPairs(::test::SceneCapture& capture) {
    Rig rig(capture, "\n", "a.rs");
    rig.focus();
    rig.type("fn a()");
    TEST_CHECK(rig.content() == "fn a()\n");
    rig.type(" {");
    rig.key(XKB_KEY_Return);
    rig.type("x");
    TEST_CHECK(rig.content() == "fn a() {\n    x\n}\n");
    rig.key('a', kCtrl);
    rig.clipboard.text = "([{";
    rig.key('v', kCtrl);
    TEST_CHECK(rig.content() == "([{");
    TextInputEdit commit;
    commit.commitText = "(";
    commit.hasCommitText = true;
    rig.view->textInputApplyEdit(commit); // an input method that passes keys on
    TEST_CHECK(rig.content() == "([{()");
  }

  void movesAndSelects(::test::SceneCapture& capture) {
    Rig rig(capture, "first line\nsecond\n\nfourth\n");
    rig.focus();
    rig.key(XKB_KEY_Right);
    rig.key(XKB_KEY_Right, kCtrl);
    TEST_CHECK(rig.selections() == Selections{caret(5)} || rig.selections() == Selections{caret(6)});
    rig.key(XKB_KEY_End);
    TEST_CHECK(rig.selections() == Selections{caret(10)});
    rig.key(XKB_KEY_Down);
    TEST_CHECK(rig.selections() == Selections{caret(17)}); // the shorter line's end
    rig.key(XKB_KEY_Down);
    rig.key(XKB_KEY_Up);
    TEST_CHECK(rig.selections() == Selections{caret(17)});
    rig.key(XKB_KEY_Home, kShift);
    TEST_CHECK((rig.selections() == Selections{{.anchor = 17, .head = 11}}));
    rig.key(XKB_KEY_Left);
    TEST_CHECK(rig.selections() == Selections{caret(11)});
    rig.key('a', kCtrl);
    TEST_CHECK(rig.selections().front().start() == 0 && rig.selections().front().end() == 26);
    rig.key(XKB_KEY_Home, kCtrl);
    TEST_CHECK(rig.selections() == Selections{caret(0)});
  }

  void picksWithThePointer(::test::SceneCapture& capture) {
    Rig rig(capture, "let some_name = 1;\nsecond row\nthird row\n", "a.rs");
    rig.clickAt(0, 6);
    TEST_CHECK(rig.selections() == Selections{caret(6)} && rig.view->inputArea().focused());
    rig.clickAt(0, 6); // a second click at the same place
    TEST_CHECK((rig.selections() == Selections{{.anchor = 4, .head = 13}}));
    rig.clickAt(0, 6);
    TEST_CHECK(rig.selections().front().start() == 0 && rig.selections().front().end() == 19);
    // Alt adds a caret, and what is typed goes in at both.
    rig.clickAt(1, 0);
    rig.held = KeyMod::Alt;
    rig.clickAt(2, 0);
    rig.held = 0;
    TEST_CHECK((rig.selections() == Selections{caret(19), caret(30)}));
    rig.type("+");
    TEST_CHECK(rig.content() == "let some_name = 1;\n+second row\n+third row\n");
    // Escape leaves one caret first, and then is the page's.
    rig.key(XKB_KEY_Escape);
    TEST_CHECK(rig.selections().size() == 1 && rig.selections().front().empty() && rig.escapes == 0);
    rig.key(XKB_KEY_Escape);
    TEST_CHECK(rig.escapes == 1);
    // Pressed before a motion was answered, it keeps the caret where that led, and what is typed next goes there only.
    Rig quick(capture, "abc\ndef\n");
    quick.focus();
    quick.select({caret(0), caret(4)});
    const auto kept = quick.view->caretPosition().value() + 1;
    quick.key(XKB_KEY_Right);
    quick.key(XKB_KEY_Escape);
    quick.type("+");
    quick.settle();
    TEST_CHECK(quick.content() == std::string("abc\ndef\n").insert(kept, "+") && quick.escapes == 0);
    // Cut right after a motion takes what the motion selects, and nothing where it leaves none.
    Rig cut(capture, "one two\n");
    cut.focus();
    cut.key(XKB_KEY_End, kShift);
    cut.key('x', kCtrl);
    cut.settle();
    TEST_CHECK(cut.content() == "\n" && cut.clipboard.text == "one two");
    cut.key('z', kCtrl);
    cut.settle();
    cut.clipboard.text.reset();
    cut.key(XKB_KEY_Left);
    cut.key('x', kCtrl);
    cut.settle();
    TEST_CHECK(cut.content() == "one two\n" && !cut.clipboard.text);
  }

  // Keys that wait go before those pressed later, also when the first of them made the next wait again.
  void keepsTheOrderOfHeldKeys(::test::SceneCapture& capture) {
    Rig rig(capture, "one\ntwo\n");
    rig.settle();
    rig.focus();
    rig.select({caret(0), caret(4)});
    rig.key(XKB_KEY_Right);
    rig.key(XKB_KEY_Escape);
    rig.type("a");
    rig.text->whenSettled([&] {
      rig.text->move(request::move(incant::Direction::Forward, incant::MoveUnit::Character, 0, false));
      rig.type("c");
    });
    rig.type("b");
    rig.settle();
    TEST_CHECK(rig.content().contains("abc"));
  }

  void drags(::test::SceneCapture& capture) {
    Rig rig(capture, "alpha beta gamma\nsecond\n");
    const auto from = rig.placeOf(0, 8);
    const auto to = rig.placeOf(1, 3);
    const auto back = rig.placeOf(0, 2);
    rig.press(from.first, from.second);
    rig.dispatcher.pointerMotion(to.first, to.second, ++rig.serial);
    TEST_CHECK((rig.selections() == Selections{{.anchor = 8, .head = 20}}));
    rig.dispatcher.pointerMotion(back.first, back.second, ++rig.serial);
    TEST_CHECK((rig.selections() == Selections{{.anchor = 8, .head = 2}}));
    rig.release(back.first, back.second);
    rig.dispatcher.pointerMotion(to.first, to.second, ++rig.serial);
    TEST_CHECK((rig.selections() == Selections{{.anchor = 8, .head = 2}})); // not after the button is up
    // A drag from a double click takes whole words.
    rig.key(XKB_KEY_Home, kCtrl);
    std::this_thread::sleep_for(std::chrono::milliseconds(420));
    rig.click(from.first, from.second);
    rig.settle();
    rig.press(from.first, from.second);
    rig.settle();
    rig.dispatcher.pointerMotion(back.first, back.second, ++rig.serial);
    TEST_CHECK((rig.selections() == Selections{{.anchor = 10, .head = 0}}));
    rig.release(back.first, back.second);
  }

  // A drag held past an edge scrolls on by itself.
  void scrollsWhileADragIsPastTheEdge(::test::SceneCapture& capture) {
    std::string source;
    for (int i = 0; i < 400; ++i) {
      source += std::format("line {}\n", i);
    }
    Rig rig(capture, source);
    const auto [x, y] = rig.placeOf(2, 1);
    constexpr std::uint32_t kAnchor = 15; // that place
    rig.press(x, y);
    rig.dispatcher.pointerMotion(x, static_cast<float>(rig.height) + 60, ++rig.serial);
    TEST_CHECK(rig.view->scrollY() == 0);
    // Without another motion.
    Rig::until([&] {
      (void)rig.frame();
      return rig.view->scrollY() > 300;
    });
    (void)rig.frame();
    TEST_CHECK(rig.text->rows().selections.front().anchor == kAnchor);
    rig.dispatcher.pointerMotion(x, 100, ++rig.serial);
    rig.settle();
    const auto held = rig.view->scrollY();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    (void)rig.settle();
    TEST_CHECK(rig.view->scrollY() == held);
    // Back over the top, and the button ends it.
    rig.dispatcher.pointerMotion(x, -80, ++rig.serial);
    Rig::until([&] {
      (void)rig.frame();
      return rig.view->scrollY() < held - 50;
    });
    rig.release(x, -80);
    rig.settle();
    const auto left = rig.view->scrollY();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    (void)rig.settle();
    TEST_CHECK(rig.view->scrollY() == left && left > 0);
    TEST_CHECK(
        rig.text->rows().selections.front().anchor == kAnchor && rig.text->rows().selections.front().head > kAnchor
    );
    // So does the middle button, which holds no drag, however soon after it.
    rig.press(x, 100);
    rig.dispatcher.pointerMotion(x, static_cast<float>(rig.height) + 60, ++rig.serial);
    rig.release(x, static_cast<float>(rig.height) + 60);
    rig.dispatcher.pointerMotion(x, 100, ++rig.serial);
    (void)rig.dispatcher.pointerButton(x, 100, BTN_MIDDLE, true, ++rig.serial, rig.time += 10, false);
    rig.settle();
    const auto rests = rig.view->scrollY();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    (void)rig.settle();
    TEST_CHECK(rig.view->scrollY() == rests);
  }

  void usesTheClipboard(::test::SceneCapture& capture) {
    Rig rig(capture, "one two\n");
    rig.focus();
    rig.settle();
    rig.key('c', kCtrl);
    rig.key('x', kCtrl);
    TEST_CHECK(rig.content() == "one two\n" && !rig.clipboard.text); // nothing is selected
    rig.select({{.anchor = 0, .head = 3}});
    rig.key('c', kCtrl);
    Rig::until([&] { return rig.clipboard.text.has_value(); });
    TEST_CHECK(rig.clipboard.text == "one");
    rig.key('x', kCtrl);
    TEST_CHECK(rig.content() == " two\n");
    rig.key(XKB_KEY_End);
    rig.clipboard.text = std::string("a\0b\nc", 5);
    rig.key('v', kCtrl);
    TEST_CHECK(rig.content() == " twoab\nc\n");
    // What is typed meanwhile comes after it. Without the keyboard an answer is dropped, which is said.
    int said = 0;
    rig.view->hooks.said = [&](const std::string&) { ++said; };
    rig.clipboard.hold = true;
    rig.key('v', kCtrl);
    rig.type("!");
    rig.clipboard.answer();
    TEST_CHECK(rig.content() == " twoab\ncab\nc!\n" && said == 0);
    rig.key('v', kCtrl);
    rig.dispatcher.setFocus(nullptr);
    rig.clipboard.answer();
    TEST_CHECK(said == 1);
    rig.focus();
    TEST_CHECK(rig.view->line().idle());
    rig.key('v', kCtrl);
    rig.dispatcher.setFocus(nullptr); // left and come back
    rig.focus();
    rig.clipboard.answer();
    TEST_CHECK(rig.content() == " twoab\ncab\nc!\n" && said == 2);
  }

  void changesLines(::test::SceneCapture& capture) {
    Rig rig(capture, "fn a() {\nx();\n}\n", "a.rs");
    rig.focus();
    rig.key(XKB_KEY_Down);
    rig.key(XKB_KEY_slash, kCtrl, '/');
    TEST_CHECK(rig.content() == "fn a() {\n// x();\n}\n");
    rig.key(XKB_KEY_slash, kCtrl, '/');
    rig.select({{.anchor = 9, .head = 13}});
    rig.key(XKB_KEY_Tab, 0, '\t');
    const auto indented = rig.content();
    TEST_CHECK(indented.starts_with("fn a() {\n ") && indented.ends_with(" x();\n}\n"));
    rig.key(XKB_KEY_ISO_Left_Tab, kShift);
    TEST_CHECK(rig.content() == "fn a() {\nx();\n}\n");
    TEST_CHECK(rig.offer('s', kCtrl) && rig.saves == 1);
    // Shortcuts it does not know, and any with Alt or Super, are left to the page.
    TEST_CHECK(!rig.offer('q', kCtrl) && !rig.offer(XKB_KEY_Left, KeyMod::Alt) && !rig.offer('a', KeyMod::Super, 'a'));
    TEST_CHECK(!rig.offer(XKB_KEY_F5));
    // What the engine refuses is said and changes nothing.
    Rig plain(capture, "text\n");
    plain.focus();
    plain.key(XKB_KEY_slash, kCtrl, '/');
    plain.settle();
    TEST_CHECK(plain.refusals.size() == 1 && plain.content() == "text\n" && !plain.text->closed());
  }

  void takesInputMethods(::test::SceneCapture& capture) {
    Rig rig(capture, "ab\n");
    rig.focus();
    rig.key(XKB_KEY_Right);
    auto before = rig.settle();
    TextInputEdit composing;
    composing.preeditText = "\xE3\x81\x8B\xE3\x81\xAA";
    composing.preeditCursorBegin = -1;
    composing.hasPreedit = true;
    rig.view->textInputApplyEdit(composing);
    const auto shown = rig.settle();
    TEST_CHECK(rig.content() == "ab\n" && shown.rgba != before.rgba); // shown, and not in the text
    TextInputEdit commit;
    commit.commitText = "\xE4\xBB\xAE";
    commit.hasCommitText = true;
    rig.view->textInputApplyEdit(commit);
    TEST_CHECK(
        rig.content()
        == "a\xE4\xBB\xAE"
           "b\n"
    );
    const auto state = rig.view->textInputState();
    TEST_CHECK(
        state.surroundingText
            == "a\xE4\xBB\xAE"
               "b"
        && state.cursor == 4
        && state.anchor == 4
    );
    TextInputEdit replace;
    replace.hasDelete = true;
    replace.deleteBeforeLength = 3;
    replace.hasCommitText = true;
    replace.commitText = "x";
    rig.view->textInputApplyEdit(replace);
    TEST_CHECK(rig.content() == "axb\n");
  }

  // Pictures while the engine has not answered yet, and one after each answer.
  template <typename Check> void untilItAnswers(Rig& rig, const Check& check) {
    const auto pid = luciole::incant::Engine::shared(program().value()).value()->pid();
    TEST_CHECK(::kill(pid, SIGSTOP) == 0);
    check();
    auto heard = rig.text->onRows;
    rig.text->onRows = [&](incant::EditedText::Cause cause) {
      heard(cause);
      rig.view->update();
      (void)rig.capture.capture(*rig.view, rig.width, rig.height, rig.scale);
    };
    TEST_CHECK(::kill(pid, SIGCONT) == 0);
    rig.settle();
    rig.text->onRows = std::move(heard);
  }

  // The caret was scrolled out of view, and a press puts it where the user sees the text: the picture stays, whatever
  // was asked before it.
  void staysWhereItIsPressed(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; i < 400; ++i) {
      text += std::format("line {}\n", i);
    }
    Rig rig(capture, text);
    rig.focus();
    TextInputEdit composing;
    composing.preeditText = "x";
    composing.hasPreedit = true;
    for (const int before : {0, 1, 2}) { // nothing, a composition, or a motion that is not answered yet
      rig.select({caret(0)});
      rig.settle();
      if (before == 1) {
        rig.view->textInputApplyEdit(composing);
      }
      rig.settle();
      rig.view->scrollTo(0, 4000);
      rig.settle();
      const auto press = [&] {
        if (before == 2) {
          rig.key(XKB_KEY_Down);
          rig.view->scrollTo(0, 4000);
        }
        rig.click(100 + (20.0F * static_cast<float>(before)), 150); // no double click
        for (int i = 0; i < 3; ++i) {
          (void)rig.frame();
          TEST_CHECK(rig.view->scrollY() == 4000);
        }
      };
      untilItAnswers(rig, press);
      const auto at = rig.view->caretRect();
      TEST_CHECK(rig.view->scrollY() == 4000 && at && at->y <= 150 && at->y + at->height >= 150);
    }
    // Two pages asked for at once are two pages, and what is typed after a scroll shows the caret again.
    rig.select({caret(0)});
    rig.settle();
    TEST_CHECK(rig.view->scrollY() == 0);
    untilItAnswers(rig, [&] { rig.key(XKB_KEY_Page_Down); });
    const auto page = rig.view->scrollY();
    rig.select({caret(0)});
    rig.settle();
    untilItAnswers(rig, [&] {
      rig.key(XKB_KEY_Page_Down);
      rig.key(XKB_KEY_Page_Down);
    });
    TEST_CHECK(page > 100 && rig.view->scrollY() == 2 * page);
    untilItAnswers(rig, [&] {
      rig.key(XKB_KEY_Down);
      rig.view->scrollTo(0, 0);
      rig.key('x', 0, 'x');
    });
    const auto at = rig.view->caretRect();
    TEST_CHECK(at && at->y >= 0 && at->y + at->height <= 300 && rig.view->scrollY() > 0);
  }

  // One declaration is gone to at once; two open the list, which takes the keys until it closes.
  void followsNames(::test::SceneCapture& capture) {
    std::string text = "fn alone() {}\nfn twice() {}\n#[cfg(test)]\nfn twice() {}\n";
    text += std::string(100, '\n') + "fn main() { alone(); twice(); }\n";
    Rig rig(capture, text, "a.rs");
    rig.focus();
    const auto line = static_cast<std::uint32_t>(std::ranges::count(text, '\n')) - 1;
    const auto last = static_cast<std::uint32_t>(text.find("fn main"));
    const auto toEnd = [&] {
      rig.key(XKB_KEY_End, kCtrl);
      rig.settle();
    };
    toEnd();
    rig.held = kCtrl;
    rig.clickAt(line, 13);
    rig.held = 0;
    Rig::until([&] { return rig.selections() == Selections{caret(3)}; });
    TEST_CHECK(rig.view->places() == nullptr && rig.view->scrollY() == 0);

    rig.select({caret(last + 23)});
    rig.key(XKB_KEY_F12);
    rig.settle();
    Rig::until([&] { return rig.view->places() != nullptr; });
    keep(rig.settle(), "engine-editor-places", 1);
    TEST_CHECK(rig.view->places()->count() == 2 && rig.view->places()->selected() == 0);
    rig.key(XKB_KEY_Down);
    rig.type("z"); // typed at the list, not into the text
    TEST_CHECK(rig.view->places()->selected() == 1);
    rig.key(XKB_KEY_Return);
    rig.settle();
    TEST_CHECK(rig.view->places() == nullptr && rig.content() == text);
    const auto second = static_cast<std::uint32_t>(text.find("]\nfn twice")) + 5;
    TEST_CHECK(rig.selections() == Selections{caret(second)});

    rig.select({caret(last + 23)});
    rig.key(XKB_KEY_F12);
    Rig::until([&] { return rig.view->places() != nullptr; });
    rig.key(XKB_KEY_Escape);
    TEST_CHECK(rig.view->places() == nullptr && rig.escapes == 0 && rig.selections() == Selections{caret(last + 23)});
    // The file taken over again under a list: it goes on with the places there are now.
    rig.key(XKB_KEY_F12);
    Rig::until([&] { return rig.view->places() != nullptr; });
    rig.text->reload("// new\n" + rig.content());
    rig.key(XKB_KEY_Down);
    rig.key(XKB_KEY_Return);
    rig.settle();
    TEST_CHECK(rig.view->places() == nullptr && rig.selections() == Selections{caret(second + 7)});
    rig.key('z', kCtrl);
    rig.settle();
    rig.select({caret(last + 23)});
    // What is typed after F12 is for the list, also before that is there.
    rig.key(XKB_KEY_F12);
    rig.key(XKB_KEY_BackSpace);
    rig.key(XKB_KEY_Down);
    rig.settle();
    TEST_CHECK(rig.view->places() != nullptr && rig.view->places()->selected() == 1 && rig.content() == text);
    rig.key(XKB_KEY_Escape);
    // A place without a name does nothing.
    rig.select({caret(13)});
    rig.key(XKB_KEY_F12);
    rig.settle();
    TEST_CHECK(rig.view->places() == nullptr && rig.refusals.empty());
  }

  // With Ctrl held, a name under the pointer is a link: what is no name is none, and only a change is drawn.
  void showsLinks(::test::SceneCapture& capture) {
    const std::string text = "fn alone() {} // alone\nlet n = 12;\n";
    Rig rig(capture, text, "a.rs");
    rig.focus();
    const auto plain = rig.settle();
    const auto point = [&](std::uint32_t line, std::uint32_t byte) {
      const auto [x, y] = rig.placeOf(line, byte);
      rig.dispatcher.pointerMotion(x + 2, y, ++rig.serial);
    };
    const auto underlined = [&] { return !(rig.frame().rgba == plain.rgba); };
    point(0, 4);
    TEST_CHECK(!underlined());
    // Pressed over the name, and released again.
    rig.dispatcher.keyEvent(XKB_KEY_Control_L, 0, 0, true);
    rig.held = kCtrl;
    keep(rig.frame(), "engine-editor-link", 1);
    TEST_CHECK(underlined());
    const auto asked = rig.framesAsked;
    point(0, 6); // the same name
    TEST_CHECK(rig.framesAsked == asked);
    rig.dispatcher.keyEvent(XKB_KEY_Control_L, 0, 0, false);
    TEST_CHECK(!underlined());
    point(0, 5);
    TEST_CHECK(underlined());
    for (const auto& [line, byte] : {std::pair{0U, 1U}, {0U, 9U}, {0U, 18U}, {1U, 8U}}) {
      point(line, byte); // a keyword, a bracket, a comment and a number
      TEST_CHECK(!underlined());
    }
    point(0, 5);
    TEST_CHECK(underlined());
    const auto [x, y] = rig.placeOf(0, 22);
    rig.dispatcher.pointerMotion(x + 60, y, ++rig.serial); // past the line's end
    TEST_CHECK(!underlined());
    point(0, 5);
    rig.dispatcher.pointerLeave();
    TEST_CHECK(!underlined());
    TEST_CHECK(rig.content() == text);
  }

  // Ctrl+D takes the word at the caret and then each further place that holds the same, which are edited together.
  void selectsTheSameText(::test::SceneCapture& capture) {
    const std::string head = "ab cd ab\nAB abc\n";
    const std::string text = head + std::string(100, '\n') + "ab\n";
    const auto last = static_cast<std::uint32_t>(text.size()) - 3;
    Rig rig(capture, text);
    if (!rig.text->offers(request::kOccurrence)) {
      std::println("skipped: this engine does not take request {}", request::kOccurrence);
      return;
    }
    rig.focus();
    rig.select({caret(1)});
    const auto places = [&] {
      auto found = rig.selections();
      std::ranges::sort(found, {}, &Selection::start);
      return found;
    };
    const Selection first{.anchor = 0, .head = 2};
    const Selection second{.anchor = 6, .head = 8};
    const Selection third{.anchor = last, .head = last + 2};
    rig.key('d', kCtrl);
    TEST_CHECK(places() == Selections{first});
    rig.key('d', kCtrl);
    TEST_CHECK((places() == Selections{first, second}) && rig.view->scrollY() == 0);
    rig.key('d', kCtrl); // neither AB nor abc
    TEST_CHECK((places() == Selections{first, second, third}) && rig.view->scrollY() > 0);
    TEST_CHECK(rig.view->caretPosition() == last + 2);
    rig.key('d', kCtrl); // none is left
    TEST_CHECK((places() == Selections{first, second, third}));
    rig.type("x");
    TEST_CHECK(rig.content() == "x cd x\nAB abc\n" + std::string(100, '\n') + "x\n");
    rig.key('z', kCtrl);
    TEST_CHECK(rig.content() == text && places().size() == 3);
    rig.key(XKB_KEY_Escape);
    TEST_CHECK(places().size() == 1 && rig.escapes == 0);

    // One in hidden lines shows them.
    Rig folded(capture, "fn a() {\n    b();\n}\nfn b() {}\n", "a.rs");
    folded.focus();
    folded.settle();
    folded.view->foldAll();
    folded.settle();
    TEST_CHECK(folded.view->lineHidden(1));
    folded.select({caret(23)});
    folded.key('d', kCtrl);
    folded.key('d', kCtrl);
    TEST_CHECK(folded.selections().size() == 2 && !folded.view->lineHidden(1));
  }

  // Without the hooks of an application, the uses are the view's own list, and there is no menu and no way back.
  void worksWithoutHooks(::test::SceneCapture& capture) {
    Rig rig(capture, "fn alone() {}\nfn main() { alone(); }\n", "a.rs");
    rig.focus();
    rig.settle();
    rig.select({caret(4)});
    rig.key(XKB_KEY_F12, kShift);
    Rig::until([&] { return rig.view->places() != nullptr; });
    TEST_CHECK(rig.view->places()->count() == 2);
    rig.key(XKB_KEY_Escape);
    rig.key(XKB_KEY_minus, kCtrl | KeyMod::Alt);
    const auto [x, y] = rig.placeOf(1, 3);
    (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, true, ++rig.serial, 0, false);
    (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, false, ++rig.serial, 0, false);
    rig.settle();
    TEST_CHECK(rig.selections() == Selections{caret(4)} && rig.view->places() == nullptr);
  }

  // The menu's commands act on what is selected at the pointer; elsewhere the caret goes there first.
  void opensAMenu(::test::SceneCapture& capture) {
    Rig rig(capture, "one two\nthree\n", "a.txt");
    rig.focus();
    rig.settle();
    std::vector<std::vector<EditorCommand>> menu;
    LayoutRect where;
    rig.view->hooks.menuWanted = [&](auto groups, LayoutRect at) {
      menu = std::move(groups);
      where = at;
    };
    const auto open = [&](std::uint32_t line, std::uint32_t byte) {
      menu.clear();
      const auto [x, y] = rig.placeOf(line, byte);
      rig.dispatcher.pointerMotion(x, y, ++rig.serial);
      (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, true, ++rig.serial, 0, false);
      (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, false, ++rig.serial, 0, false);
      Rig::until([&] { return !menu.empty(); });
      TEST_CHECK(where.x == x && where.y == y);
    };
    rig.select({{.anchor = 0, .head = 3}});
    open(0, 2);
    TEST_CHECK(rig.selections() == (Selections{{.anchor = 0, .head = 3}}));
    TEST_CHECK(menu[0][0].enabled && menu[1].size() == 2); // there is no way back without its hooks
    menu[0][0].run();
    rig.settle();
    TEST_CHECK(rig.content() == " two\nthree\n" && rig.clipboard.text == "one");
    open(1, 2);
    TEST_CHECK(rig.selections() == Selections{caret(7)} && !menu[0][0].enabled);
    menu[0][2].run();
    rig.settle();
    TEST_CHECK(rig.content() == " two\nthoneree\n");
  }

  // A heading is passed over, and stays in view with the first item under it.
  void listHasHeadings(::test::SceneCapture& capture) {
    luciole::PlaceList list("files", std::size_t{4});
    std::optional<std::size_t> chosen;
    list.onChosen = [&](std::size_t index) { chosen = index; };
    const auto size = list.sizeWithin(600, 600);
    list.setFrameSize(size.width, size.height);
    InputDispatcher dispatcher;
    dispatcher.setSceneRoot(&list);
    dispatcher.setFocus(&list.takeKeys());
    const auto key = [&](std::uint32_t sym) { dispatcher.keyEvent(sym, 0, 0, true); };
    key(XKB_KEY_Return); // nothing is there yet
    TEST_CHECK(!chosen);
    const auto file = [](const std::string& name) {
      return std::vector<luciole::PlaceList::Item>{
          {.where = {}, .text = name, .heading = true}, {.where = "1", .text = "x"}, {.where = "2", .text = "y"}
      };
    };
    list.append(file("a"));
    TEST_CHECK(list.selected() == 1 && list.first() == 0);
    key(XKB_KEY_Down);
    list.append(file("b"));
    TEST_CHECK(list.selected() == 2 && list.count() == 6); // the choice stays while more comes in
    (void)capture.capture(list, 600, 400, 1);
    key(XKB_KEY_Down);
    TEST_CHECK(list.selected() == 4 && list.first() == 1);
    key(XKB_KEY_Up);
    TEST_CHECK(list.selected() == 2);
    key(XKB_KEY_Home);
    TEST_CHECK(list.selected() == 1 && list.first() == 0);
    dispatcher.pointerEnter(50, 45, 1); // the first heading
    dispatcher.pointerMotion(51, 45, 2);
    (void)dispatcher.pointerButton(51, 45, BTN_LEFT, true, 3, 0, false);
    (void)dispatcher.pointerButton(51, 45, BTN_LEFT, false, 4, 0, false);
    TEST_CHECK(!chosen && list.selected() == 1);
    key(XKB_KEY_End);
    key(XKB_KEY_Return);
    TEST_CHECK(chosen == 5);
    dispatcher.setSceneRoot(nullptr);
  }

  void listScrolls(::test::SceneCapture& capture) {
    std::vector<luciole::PlaceList::Item> items;
    items.reserve(40);
    for (int i = 0; i < 40; ++i) {
      items.push_back({.where = std::to_string(i + 1), .text = "a place"});
    }
    luciole::PlaceList list("40 places", std::move(items));
    std::optional<std::size_t> chosen;
    list.onChosen = [&](std::size_t index) { chosen = index; };
    const auto size = list.sizeWithin(600, 600);
    list.setFrameSize(size.width, size.height);
    (void)capture.capture(list, 600, 400, 1);
    const auto key = [&](std::uint32_t sym) { list.key({.sym = sym, .utf32 = 0, .modifiers = 0, .pressed = true}); };
    for (int i = 0; i < 12; ++i) {
      key(XKB_KEY_Down);
    }
    TEST_CHECK(list.selected() == 12 && list.first() == 3);
    key(XKB_KEY_End);
    TEST_CHECK(list.selected() == 39 && list.first() == 30);
    key(XKB_KEY_Home);
    TEST_CHECK(list.selected() == 0 && list.first() == 0);
    key(XKB_KEY_Down);
    key(XKB_KEY_Return);
    TEST_CHECK(chosen == 1);
  }

  // The engine ends under the view: no more changes are taken, and nothing waits or runs.
  void outlivesTheEngine(::test::SceneCapture& capture) {
    Rig rig(capture, "one\ntwo\n");
    rig.focus();
    rig.settle();
    bool closed = false;
    rig.text->onClosed = [&] { closed = true; };
    const auto engine = incant::Engine::shared(program().value()).value();
    TEST_CHECK(::kill(engine->pid(), SIGKILL) == 0);
    rig.type("x");
    Rig::until([&] { return closed; });
    TEST_CHECK(rig.text->stopped() && rig.text->modified());
    rig.type("yz");
    rig.key(XKB_KEY_Down);
    (void)rig.frame();
    TEST_CHECK(rig.text->rows().rows[0].text == "one" && rig.view->cellRect(1, 0).has_value());
    // The next editor starts another engine.
    Rig next(capture, "again\n");
    next.focus();
    next.type("x");
    TEST_CHECK(next.content() == "xagain\n");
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
  typesAndUndoes(*capture);
  closesPairs(*capture);
  movesAndSelects(*capture);
  picksWithThePointer(*capture);
  keepsTheOrderOfHeldKeys(*capture);
  drags(*capture);
  scrollsWhileADragIsPastTheEdge(*capture);
  usesTheClipboard(*capture);
  changesLines(*capture);
  takesInputMethods(*capture);
  staysWhereItIsPressed(*capture);
  followsNames(*capture);
  showsLinks(*capture);
  selectsTheSameText(*capture);
  worksWithoutHooks(*capture);
  opensAMenu(*capture);
  listScrolls(*capture);
  listHasHeadings(*capture);
  outlivesTheEngine(*capture);
  return 0;
}
