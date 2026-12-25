#include "cpu_budget.h"
#include "engine_editor_rig.h"
#include "ui/controls/name_list.h"

#include <chrono>
#include <csignal>
#include <format>
#include <string>
#include <thread>

// Names offered at the caret: what the list has while typing goes on, which keys are its, an answer that comes too
// late, and names offered without being asked for.
namespace {
  using namespace luciole::test::engine;
  using Selections = std::vector<Selection>;

  constexpr std::uint32_t kCtrl = KeyMod::Ctrl;
  constexpr std::string_view kSource = "let total = 1;\nlet token = 2;\nlet other = 3;\nfn main() {\n    \n}\n";
  constexpr std::uint32_t kInMain = 61; // the end of the empty line

  struct NamesRig : Rig {
    explicit NamesRig(
        ::test::SceneCapture& capture, std::string_view content = kSource, std::uint32_t at = kInMain,
        std::string_view name = "a.rs"
    )
        : Rig(capture, content, name) {
      view->hooks.focusWanted = [this](InputArea& area) { dispatcher.setFocus(&area); };
      view->hooks.frameNeeded = [this] {
        if (auto shown = names(); !shown.empty()) {
          seen.push_back(std::move(shown));
        }
      };
      focus();
      settle();
      select({caret(at)});
    }
    void press(std::uint32_t sym, std::uint32_t modifiers = 0) { TEST_CHECK(offer(sym, modifiers)); }
    void write(std::string_view ascii) {
      for (const char c : ascii) {
        const auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(c));
        TEST_CHECK(offer(code, 0, code));
      }
    }
    void complete() { press(XKB_KEY_space, kCtrl); }
    std::vector<std::string> names() const {
      std::vector<std::string> out;
      const auto* const list = view->names();
      for (std::size_t i = 0; list != nullptr && i < list->count(); ++i) {
        out.push_back(list->item(i).text);
      }
      return out;
    }
    void
    offered(const std::vector<std::string>& wanted, std::source_location caller = std::source_location::current()) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
      while (names() != wanted && std::chrono::steady_clock::now() < deadline) {
        pump();
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
      if (names() != wanted) {
        std::println("line {}: offered {} instead of {}", caller.line(), names(), wanted);
      }
      TEST_CHECK(names() == wanted);
    }
    // Every list there was, also one that another answer took away at once.
    std::vector<std::vector<std::string>> seen;
    std::optional<std::size_t> marked() const { return view->names()->marked(); }
    // Long enough for every answer and for the pause.
    void rest() {
      const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
      while (std::chrono::steady_clock::now() < until) {
        frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      settle();
    }
    std::string line() { // the one in main
      const auto all = content();
      const auto from = all.find("{\n") + 2;
      return all.substr(from, all.find('\n', from) - from);
    }
  };

  void offersNames(::test::SceneCapture& capture) {
    NamesRig rig(capture);
    rig.write("to");
    rig.settle();
    TEST_CHECK(rig.view->names() == nullptr);
    rig.complete();
    rig.offered({"token", "total"}); // the nearest first
    TEST_CHECK(rig.marked() == 0U);
    keep(rig.settle(), "engine-editor-names", 1);
    // It starts where the name does, under the line, and the text keeps the keyboard.
    const auto* const list = rig.view->names();
    const auto cell = rig.view->cellRect(4, 4);
    TEST_CHECK(cell.has_value() && list->x() == cell->x && list->y() >= cell->y + cell->height);
    TEST_CHECK(rig.view->inputArea().focused());
    rig.write("t");
    TEST_CHECK(rig.names() == std::vector<std::string>{"total"}); // at once
    const float before = list->x();
    rig.settle();
    TEST_CHECK(rig.names() == std::vector<std::string>{"total"} && rig.view->names()->x() == before);
    rig.press(XKB_KEY_BackSpace);
    rig.offered({"token", "total"}); // the engine names the other one again
    rig.press(XKB_KEY_Down);
    TEST_CHECK(rig.marked() == 1U);
    rig.press(XKB_KEY_Down);
    TEST_CHECK(rig.marked() == 1U); // the last one
    rig.press(XKB_KEY_Return);
    TEST_CHECK(rig.view->names() == nullptr && rig.line() == "    total");
    rig.press('z', kCtrl);
    TEST_CHECK(rig.line() != "    total" && rig.line() != "    "); // taken back by itself
    TEST_CHECK(rig.refusals.empty());
  }

  void takesWithTabAndClick(::test::SceneCapture& capture) {
    NamesRig rig(capture);
    rig.write("to");
    rig.complete();
    rig.offered({"token", "total"});
    rig.press(XKB_KEY_Tab);
    TEST_CHECK(rig.line() == "    token");
    rig.write(" to");
    rig.complete();
    rig.offered({"token", "total"});
    rig.settle();
    const auto* const list = rig.view->names();
    rig.click(list->x() + 20, list->y() + 4 + 22 + 11); // the second row
    rig.settle();
    TEST_CHECK(rig.view->names() == nullptr && rig.line() == "    token total" && rig.view->inputArea().focused());
    // What is behind the caret stays.
    rig.select({caret(kInMain + 2)});
    rig.complete();
    rig.offered({"total", "token"});
    rig.press(XKB_KEY_Return);
    TEST_CHECK(rig.line() == "    totalken total");
  }

  void keysThatAreNotTheLists(::test::SceneCapture& capture) {
    NamesRig rig(capture);
    rig.write("to");
    const auto open = [&] {
      rig.complete();
      rig.offered({"token", "total"});
    };
    open();
    rig.press(XKB_KEY_Escape);
    TEST_CHECK(rig.view->names() == nullptr && rig.escapes == 0 && rig.line() == "    to");
    open();
    rig.press(XKB_KEY_Left);
    TEST_CHECK(rig.view->names() == nullptr);
    rig.press(XKB_KEY_Right);
    open();
    rig.press('s', kCtrl);
    TEST_CHECK(rig.saves == 1);
    rig.press(XKB_KEY_Escape);
    open();
    rig.clickAt(0, 0);
    TEST_CHECK(rig.view->names() == nullptr);
    rig.select({caret(kInMain + 2)});
    open();
    rig.write("("); // no part of a name
    TEST_CHECK(rig.view->names() == nullptr);
    rig.rest();
    TEST_CHECK(rig.view->names() == nullptr && rig.line() == "    to()");
    // With nothing before the caret every name is one, until the user has had enough of them.
    rig.complete();
    Rig::until([&] { return rig.names().size() > 3; });
    rig.press(XKB_KEY_BackSpace);
    TEST_CHECK(rig.view->names() == nullptr);
    rig.rest();
    TEST_CHECK(rig.view->names() == nullptr && rig.line() == "    to");
    // Not while a character is composed: its keys are the input method's.
    rig.complete();
    Rig::until([&] { return rig.view->names() != nullptr; });
    TextInputEdit composed;
    composed.hasPreedit = true;
    composed.preeditText = "\u00b4";
    rig.view->textInputApplyEdit(composed);
    if (rig.view->names() != nullptr) {
      const auto marked = rig.marked();
      (void)rig.offer(XKB_KEY_Down);
      TEST_CHECK(rig.view->names() == nullptr || rig.marked() == marked);
    }
    composed.preeditText.clear();
    rig.view->textInputApplyEdit(composed);
    rig.press(XKB_KEY_Escape);
    rig.settle();
    // What is selected goes with the first letter, and the names for it as well.
    rig.select({{.anchor = kInMain, .head = kInMain + 2}});
    rig.complete();
    Rig::until([&] { return rig.view->names() != nullptr; });
    rig.write("t");
    TEST_CHECK(rig.view->names() == nullptr && rig.line() == "    t");
    rig.press('z', kCtrl);
    // One that is typed whole is left as it is, though a longer one starts with it.
    NamesRig whole(capture, "let tot = 1;\nlet total = 2;\nfn main() {\n    \n}\n", 44);
    whole.write("to");
    whole.complete();
    whole.offered({"total", "tot"});
    TEST_CHECK(whole.marked() == 0U);
    whole.write("t");
    TEST_CHECK(whole.marked() == 1U);
    whole.offered({"total", "tot"});
    whole.press(XKB_KEY_Return);
    TEST_CHECK(whole.line() == "    tot" && whole.view->names() == nullptr);
  }

  void takesOnlyWhatIsTyped(::test::SceneCapture& capture) {
    // Keys that come faster than any answer: Enter takes what still fits, and is a line break when nothing does.
    NamesRig rig(capture);
    rig.write("to");
    rig.complete();
    rig.offered({"token", "total"});
    rig.write("ta");
    rig.press(XKB_KEY_Return);
    TEST_CHECK(rig.line() == "    total");
    rig.write(" to");
    rig.complete();
    rig.offered({"total", "token"});
    rig.write("x");
    TEST_CHECK(rig.view->names() == nullptr);
    rig.press(XKB_KEY_Return);
    rig.rest();
    TEST_CHECK(rig.line() == "    total tox" && rig.view->names() == nullptr);
    // An answer to what was there before is dropped: typed on, moved away from, or changed by someone else.
    rig.select({caret(kInMain + 5)});
    const auto answered = [&] { // every question so far
      bool done = false;
      rig.text->ask(request::folds(), [&](const auto&) { done = true; });
      Rig::until([&] {
        TEST_CHECK(rig.view->names() == nullptr);
        return done;
      });
    };
    rig.seen.clear();
    rig.complete();
    rig.press(XKB_KEY_Left);
    answered();
    rig.complete();
    rig.press(XKB_KEY_Escape);
    rig.escapes = 0;
    rig.text->edit(request::undo()); // not sent by the view
    answered();
    rig.rest();
    rig.complete();
    rig.text->edit(request::undo());
    answered();
    TEST_CHECK(rig.view->names() == nullptr && rig.seen.empty());
  }

  // What is typed while the engine looks makes the answer one to another question.
  void dropsLateAnswers(::test::SceneCapture& capture) {
    NamesRig rig(capture);
    rig.write("to");
    rig.settle();
    rig.complete();
    rig.write("t");
    rig.offered({"total"});
    rig.settle();
    TEST_CHECK(std::ranges::all_of(rig.seen, [](const auto& names) { return names.size() == 1; }));
    // Changed by someone else, the text has other names, and the caret may be elsewhere.
    rig.text->edit(request::undo());
    rig.settle();
    TEST_CHECK(rig.view->names() == nullptr);
    // A mark that no name goes on with is no part to complete, though it is one elsewhere.
    rig.view->setCompletesWhileTyping(true);
    rig.write("-");
    rig.rest();
    TEST_CHECK(rig.view->names() == nullptr);
  }

  void takesAtEveryCaret(::test::SceneCapture& capture) {
    NamesRig rig(capture, "let total = 1;\nto\nto\n", 0);
    rig.select({caret(17), caret(20)});
    rig.complete();
    rig.offered({"total"});
    rig.write("t");
    rig.offered({"total"});
    rig.press(XKB_KEY_Tab);
    TEST_CHECK(rig.content() == "let total = 1;\ntotal\ntotal\n");
    rig.press('z', kCtrl);
    TEST_CHECK(rig.content() == "let total = 1;\ntot\ntot\n");
    // What is selected goes with the part before the caret.
    rig.select({{.anchor = 15, .head = 17}});
    rig.complete();
    rig.offered({"tot", "total"});
    rig.write("o"); // replaces it
    TEST_CHECK(rig.view->names() == nullptr);
  }

  void offersByItself(::test::SceneCapture& capture) {
    NamesRig rig(capture);
    rig.write("to");
    rig.rest();
    TEST_CHECK(rig.view->names() == nullptr); // off at first
    rig.view->setCompletesWhileTyping(false);
    rig.complete();
    rig.view->setCompletesWhileTyping(false); // an application may say so at any time, while it asks and with the list
    rig.offered({"token", "total"});
    rig.view->setCompletesWhileTyping(false);
    TEST_CHECK(rig.view->names() != nullptr);
    rig.press(XKB_KEY_Escape);
    rig.write("k");
    rig.rest();
    TEST_CHECK(rig.view->names() == nullptr); // also after a list that was asked for
    rig.press(XKB_KEY_BackSpace);
    rig.view->setCompletesWhileTyping(true);
    rig.write("t");
    rig.settle();
    TEST_CHECK(rig.view->names() == nullptr); // only after a pause
    rig.offered({"total"});
    TEST_CHECK(!rig.marked().has_value());
    keep(rig.settle(), "engine-editor-names-typing", 1);
    rig.press(XKB_KEY_Return); // still a line break
    TEST_CHECK(rig.view->names() == nullptr && rig.line() == "    tot");
    rig.press(XKB_KEY_BackSpace);
    rig.press('z', kCtrl);
    rig.settle();
    rig.rest();
    TEST_CHECK(rig.view->names() == nullptr); // neither erasing nor undoing asks
    const auto back = [&] {
      rig.text->move(request::select({caret(kInMain + 3)}));
      rig.settle();
    };
    // Nothing is marked, so the arrows are the text's. Asked for, the list has them.
    for (const auto sym : {XKB_KEY_Down, XKB_KEY_Up, XKB_KEY_Page_Down, XKB_KEY_Page_Up}) {
      back();
      rig.press(XKB_KEY_BackSpace);
      rig.write("t");
      rig.offered({"total"});
      const auto line = rig.text->rows().caretLine;
      rig.press(sym);
      rig.settle();
      TEST_CHECK(rig.view->names() == nullptr && rig.text->rows().caretLine != line);
    }
    back();
    rig.press(XKB_KEY_BackSpace);
    rig.write("t");
    rig.offered({"total"});
    rig.complete();
    Rig::until([&] { return rig.view->names() != nullptr && rig.marked().has_value(); });
    TEST_CHECK(rig.names() == std::vector<std::string>{"total"} && rig.marked() == 0U);
    rig.press(XKB_KEY_Tab);
    TEST_CHECK(rig.line() == "    total");
    // Tab is still an indent.
    rig.write(" to");
    rig.offered({"total", "token"});
    rig.press(XKB_KEY_Tab);
    TEST_CHECK(rig.view->names() == nullptr && rig.line().starts_with("    total to "));
    rig.press('z', kCtrl);
    TEST_CHECK(rig.line() == "    total to");
    rig.write("k");
    rig.offered({"token"});
    rig.press(XKB_KEY_BackSpace);
    rig.offered({"total", "token"});
    rig.complete();
    Rig::until([&] { return rig.view->names() != nullptr && rig.marked().has_value(); });
    rig.press(XKB_KEY_Down);
    TEST_CHECK(rig.marked() == 1U);
    rig.press(XKB_KEY_Up);
    // The one marked stays marked while others go.
    rig.write("t");
    TEST_CHECK(rig.names() == std::vector<std::string>{"total"} && rig.marked() == 0U);
    rig.press(XKB_KEY_BackSpace);
    rig.offered({"total", "token"});
    TEST_CHECK(rig.marked() == 0U);
    rig.write("k");
    TEST_CHECK(rig.names() == std::vector<std::string>{"token"} && rig.marked() == 0U); // it was asked for
    rig.press(XKB_KEY_Escape);
    rig.press(XKB_KEY_BackSpace);
    rig.write("k");
    (void)rig.content(); // Escape waited for the names
    rig.offered({"token"});
    TEST_CHECK(!rig.marked().has_value());
    // Escape closes it and does nothing else, but of several carets it leaves one all the same.
    TEST_CHECK(rig.view->names() != nullptr && rig.escapes == 0);
    rig.press(XKB_KEY_Escape);
    TEST_CHECK(rig.view->names() == nullptr && rig.escapes == 0);
    rig.press(XKB_KEY_BackSpace);
    rig.settle();
    rig.select({caret(1), caret(rig.selections().front().head)});
    rig.write("t");
    Rig::until([&] { return rig.view->names() != nullptr; });
    rig.press(XKB_KEY_Escape);
    rig.settle();
    TEST_CHECK(rig.view->names() == nullptr && rig.escapes == 0 && rig.selections().size() == 1);
    rig.press('z', kCtrl);
    rig.settle();
    rig.select({caret(kInMain + 8)});
    rig.write("k");
    rig.offered({"token"});
    // Turned off, it is gone, and so is a question that waits for its pause.
    rig.view->setCompletesWhileTyping(false);
    TEST_CHECK(rig.view->names() == nullptr);
    rig.view->setCompletesWhileTyping(true);
    rig.press(XKB_KEY_BackSpace);
    rig.write("k");
    rig.view->setCompletesWhileTyping(false);
    rig.rest();
    TEST_CHECK(rig.view->names() == nullptr);
    // A letter of an input method counts as typed.
    rig.view->setCompletesWhileTyping(true);
    rig.press(XKB_KEY_BackSpace);
    rig.settle();
    TextInputEdit edit;
    edit.hasCommitText = true;
    edit.commitText = "k";
    rig.view->textInputApplyEdit(edit);
    rig.offered({"token"});
  }

  void staysInView(::test::SceneCapture& capture) {
    std::string source = "let total = 1;\n";
    for (int i = 0; i < 200; ++i) {
      source += "tot\n";
    }
    NamesRig rig(capture, source, static_cast<std::uint32_t>(source.size() - 1));
    rig.complete();
    rig.offered({"tot", "total"});
    rig.settle();
    const auto* list = rig.view->names();
    const auto at = rig.view->caretRect();
    TEST_CHECK(at && list->y() + list->height() <= at->y && list->y() >= 0); // over the last line
    TEST_CHECK(rig.wheel(100, 50, true, -20));
    rig.settle();
    TEST_CHECK(rig.view->names() == nullptr); // no list that is not seen takes keys
    rig.complete();                           // the caret comes back into view
    rig.offered({"tot", "total"});
    rig.settle();
    TEST_CHECK(rig.view->names() != nullptr && rig.view->names()->visible());
    rig.view->setShown(false);
    TEST_CHECK(rig.view->names() == nullptr);
    rig.view->setShown(true);
    rig.settle();
    // Another list or another area with the keyboard closes it.
    rig.complete();
    rig.offered({"tot", "total"});
    rig.press('g', kCtrl);
    TEST_CHECK(rig.view->names() == nullptr && rig.view->places() != nullptr);
    rig.press(XKB_KEY_Escape);
    rig.complete();
    rig.offered({"tot", "total"});
    rig.dispatcher.setFocus(nullptr);
    TEST_CHECK(rig.view->names() == nullptr);
  }

  void isInTheMenu(::test::SceneCapture& capture) {
    NamesRig rig(capture);
    std::vector<std::vector<EditorCommand>> menu;
    rig.view->hooks.menuWanted = [&](auto groups, LayoutRect) { menu = std::move(groups); };
    rig.write("to");
    const auto [x, y] = rig.placeOf(4, 6);
    rig.dispatcher.pointerMotion(x, y, ++rig.serial);
    (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, true, ++rig.serial, rig.time += 10, false);
    (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, false, ++rig.serial, rig.time += 10, false);
    Rig::until([&] { return !menu.empty(); });
    std::size_t found = 0;
    for (const auto& command : menu.front()) {
      if (command.shortcut == "Ctrl+Space") {
        ++found;
        command.run();
      }
    }
    TEST_CHECK(found == 1);
    rig.offered({"token", "total"});
  }

  void endsAtAnyTime(::test::SceneCapture& capture) {
    {
      NamesRig rig(capture); // hidden while a command from the menu waits for the letters before it, and shown again
      std::function<void()> complete;
      rig.view->hooks.menuWanted = [&](const auto& groups, LayoutRect) {
        for (const auto& group : groups) {
          for (const auto& command : group) {
            complete = command.label == "Complete Name" ? command.run : complete;
          }
        }
      };
      rig.press(XKB_KEY_Menu);
      rig.write("to");
      complete();
      rig.view->setShown(false);
      TEST_CHECK(rig.content().contains("    to\n"));
      rig.view->setShown(true);
      rig.settle();
      TEST_CHECK(rig.view->names() == nullptr && rig.seen.empty());
    }
    {
      NamesRig rig(capture); // with a question on its way
      rig.write("to");
      rig.complete();
    }
    {
      NamesRig rig(capture); // with a pause that runs
      rig.view->setCompletesWhileTyping(true);
      rig.write("to");
    }
    {
      NamesRig rig(capture); // the view goes, the text stays
      rig.write("to");
      rig.complete();
      rig.dispatcher.setSceneRoot(nullptr);
      rig.view.reset();
      TEST_CHECK(rig.content().contains("    to\n"));
      rig.makeView();
      rig.settle();
    }
    NamesRig rig(capture);
    rig.write("to");
    rig.complete();
    rig.offered({"token", "total"});
    const auto engine = luciole::incant::Engine::shared(program().value());
    TEST_CHECK(::kill((*engine)->pid(), SIGKILL) == 0);
    Rig::until([&] { return rig.text->stopped(); });
    (void)rig.offer(XKB_KEY_Down);
    TEST_CHECK(rig.view->names() == nullptr);
    rig.frame();
    rig.complete(); // of a text that is gone
    rig.frame();
    rig.view->setCompletesWhileTyping(true);
    (void)rig.offer('t', 0, 't');
    for (int i = 0; i < 400; ++i) {
      rig.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(rig.view->names() == nullptr);
  }

  double milliseconds(std::chrono::steady_clock::duration time) {
    return std::chrono::duration<double, std::milli>(time).count();
  }

  // From the key to the list, in a text with a name on each of so many lines, and in one of a single line.
  double offeredWithin(::test::SceneCapture& capture, int count, bool oneLine) {
    std::string source;
    for (int i = 0; i < count; ++i) {
      source += std::format("name{} = {};{}", i, i, oneLine ? ' ' : '\n');
    }
    source += "\nname";
    NamesRig rig(capture, source, static_cast<std::uint32_t>(source.size()), "a.js");
    const auto started = std::chrono::steady_clock::now();
    rig.complete();
    Rig::until([&] { return rig.view->names() != nullptr; });
    const auto took = milliseconds(std::chrono::steady_clock::now() - started);
    TEST_CHECK(rig.names().size() == 50 && (oneLine || rig.names().front() == std::format("name{}", count - 1)));
    // Also at the end of the one long line, which the view has only the start of.
    if (oneLine) {
      rig.select({caret(static_cast<std::uint32_t>(source.size() - 5))});
      rig.write("name");
      rig.complete();
      Rig::until([&] { return rig.view->names() != nullptr; });
      rig.settle();
      const auto taken = rig.names().front();
      rig.press(XKB_KEY_Return);
      TEST_CHECK(rig.content().ends_with(std::format(" {}\nname", taken)));
    }
    return took;
  }

  void staysFast(::test::SceneCapture& capture) {
    const double lines = offeredWithin(capture, 20'000, false);
    const double lineOfAll = offeredWithin(capture, 20'000, true);
    TEST_CHECK(TEST_WITHIN_GUARD(lines, 60.0));
    TEST_CHECK(TEST_WITHIN_GUARD(lineOfAll, 60.0));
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
  offersNames(*capture);
  takesWithTabAndClick(*capture);
  keysThatAreNotTheLists(*capture);
  takesOnlyWhatIsTyped(*capture);
  dropsLateAnswers(*capture);
  takesAtEveryCaret(*capture);
  offersByItself(*capture);
  staysInView(*capture);
  isInTheMenu(*capture);
  endsAtAnyTime(*capture);
  staysFast(*capture);
  return 0;
}
