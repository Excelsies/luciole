#include "engine_editor_rig.h"
#include "render/animation/animation_manager.h"
#include "ui/controls/button.h"
#include "ui/controls/drop_later.h"
#include "ui/controls/input.h"

#include <chrono>
#include <cmath>
#include <csignal>
#include <format>
#include <string>
#include <thread>

// Going to a place in the text by the list of what it declares: what the list has, its field, and an outline that is
// closed, outdated or cut off while the engine reads.
namespace {
  using namespace luciole::test::engine;
  namespace incant = luciole::incant;

  constexpr std::uint32_t kCtrl = KeyMod::Ctrl;
  constexpr std::uint32_t kShift = KeyMod::Shift;
  using Selections = std::vector<Selection>;

  struct PlacesRig : Rig {
    std::vector<std::uint32_t> left; // the places jumped away from
    PlacesRig(::test::SceneCapture& capture, std::string_view content, std::string_view name)
        : Rig(capture, content, name) {
      hook();
    }
    void hook() {
      view->hooks.focusWanted = [this](InputArea& area) { dispatcher.setFocus(&area); };
      view->hooks.jumping = [this](std::uint32_t position) { left.push_back(position); };
      focus();
      settle();
    }
    // A key as the page offers it: the editor first.
    void press(std::uint32_t sym, std::uint32_t modifiers = 0, std::uint32_t utf32 = 0) {
      TEST_CHECK(offer(sym, modifiers, utf32));
    }
    void write(std::string_view ascii) {
      for (const char c : ascii) {
        const auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(c));
        press(code, 0, code);
      }
    }
    void openOutline() { press('O', kCtrl | kShift); }
    const luciole::PlaceList& list() const { return *view->places(); }
    void listed(std::size_t count, std::source_location caller = std::source_location::current()) {
      until([&] { return view->places() != nullptr && list().count() == count; }, caller);
    }
    const Input& field() const { return *dynamic_cast<const Input*>(list().filterArea()->parent()); }
  };

  constexpr std::string_view kSource = "use std::fmt;\n"
                                       "mod shapes {\n"
                                       "    pub struct Circle { radius: u32 }\n"
                                       "    impl Circle {\n"
                                       "        pub fn area(&self, times: u32) -> u32 { self.radius * times }\n"
                                       "    }\n"
                                       "}\n"
                                       "fn main() {\n"
                                       "    println!(\"{}\", 1);\n"
                                       "}\n";

  void listsWhatIsDeclared(::test::SceneCapture& capture) {
    PlacesRig rig(capture, kSource, "a.rs");
    const auto plain = rig.settle();
    const auto inMain = static_cast<std::uint32_t>(kSource.find("println"));
    rig.select({caret(inMain)});
    rig.openOutline();
    // The field has the keyboard before the engine has answered, so nothing typed at it gets into the text.
    TEST_CHECK(&rig.view->keyArea() == rig.list().filterArea() && rig.list().filterArea()->focused());
    rig.listed(4);
    keep(rig.settle(), "engine-editor-outline", 1);
    // One for a line, neither imports nor parameters, and what is inside another is set in.
    TEST_CHECK(rig.list().item(0).where == "2" && rig.list().item(0).text == "mod shapes {");
    TEST_CHECK(rig.list().item(1).where == "3" && rig.list().item(1).text.starts_with("  pub struct Circle"));
    TEST_CHECK(rig.list().item(2).where == "5" && rig.list().item(2).text.starts_with("  pub fn area"));
    TEST_CHECK(rig.list().item(3).where == "8" && rig.list().title() == "Declarations: 4");
    TEST_CHECK(rig.list().selected() == 3); // the one the caret is in
    rig.press(XKB_KEY_Up);
    rig.press(XKB_KEY_Return);
    rig.settle();
    TEST_CHECK(rig.view->places() == nullptr && &rig.view->keyArea() == &rig.view->inputArea());
    TEST_CHECK(rig.view->inputArea().focused());
    const auto area = static_cast<std::uint32_t>(kSource.find("area"));
    TEST_CHECK(rig.selections() == Selections{caret(area)} && rig.left == std::vector{inMain});
    // Escape goes back to the text, and nothing stays.
    rig.openOutline();
    rig.listed(4);
    TEST_CHECK(rig.list().selected() == 2);
    rig.press(XKB_KEY_Escape);
    TEST_CHECK(rig.view->places() == nullptr && rig.view->inputArea().focused() && rig.escapes == 0);
    rig.select({caret(0)});
    rig.key(XKB_KEY_Left);
    TEST_CHECK(rig.settle().rgba == plain.rgba && rig.content() == kSource && rig.left.size() == 1);
  }

  void filters(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; i < 40; ++i) {
      text += std::format("fn step{}() {{}}\n", i);
    }
    text += "fn Größe() {}\n";
    PlacesRig rig(capture, text, "a.rs");
    rig.openOutline();
    rig.write("STEP3"); // before the answer
    rig.listed(41);
    TEST_CHECK(rig.field().value() == "STEP3" && rig.list().shownCount() == 11 && rig.list().selected() == 0);
    keep(rig.settle(), "engine-editor-outline-filter", 1);
    const auto height = rig.list().height();
    rig.press(XKB_KEY_End); // of the field
    rig.press('5', 0, '5');
    TEST_CHECK(rig.list().shownCount() == 1 && !rig.field().invalid());
    rig.settle();
    TEST_CHECK(rig.list().height() == height);
    rig.press('5', 0, '5');
    TEST_CHECK(rig.list().shownCount() == 0 && rig.field().invalid());
    rig.press(XKB_KEY_Return); // nothing to choose
    TEST_CHECK(rig.view->places() != nullptr);
    rig.press(XKB_KEY_BackSpace);
    TEST_CHECK(rig.list().shownCount() == 1);
    rig.press(XKB_KEY_Return);
    rig.settle();
    const auto step35 = static_cast<std::uint32_t>(text.find("step35"));
    TEST_CHECK(rig.selections() == Selections{caret(step35)} && rig.content() == text);

    // By a click, and a letter in another case beyond ASCII.
    rig.openOutline();
    rig.listed(41);
    TEST_CHECK(rig.list().selected() == 35 && rig.list().first() > 0);
    for (const std::uint32_t c : {U'g', U'R', U'Ö'}) {
      rig.press(0x1000000 + c, 0, c);
    }
    TEST_CHECK(rig.list().shownCount() == 1);
    rig.settle();
    const auto& list = rig.list();
    rig.click(list.x() + 60, list.y() + 6 + 24 + 32 + 12);
    rig.settle();
    TEST_CHECK(rig.selections() == Selections{caret(static_cast<std::uint32_t>(text.find("Gr")))});
    TEST_CHECK(rig.view->places() == nullptr && rig.view->inputArea().focused());
  }

  // A list that comes to more room shows as many rows as there is room for, whatever is selected.
  void fillsItsRoom(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; i < 40; ++i) {
      text += std::format("fn step{}() {{}}\n", i);
    }
    PlacesRig rig(capture, text, "a.rs");
    const auto rows = [&] {
      rig.settle();
      return static_cast<std::size_t>((rig.list().height() - 6 - 24 - 32 - 6) / 24); // see the click in filters()
    };
    for (const std::size_t line : {0U, 20U, 38U, 39U}) {
      rig.select({caret(static_cast<std::uint32_t>(text.find(std::format("step{}(", line))))});
      rig.height = 100;
      rig.openOutline();
      rig.listed(40);
      const auto few = rows();
      TEST_CHECK(few < 4 && rig.list().first() <= line && line < rig.list().first() + few);
      rig.height = 400;
      const auto many = rows();
      TEST_CHECK(many == luciole::PlaceList::kMostRows && rig.list().selected() == line);
      TEST_CHECK(rig.list().first() <= line && rig.list().first() + many <= 40);
      TEST_CHECK(rig.list().first() + many > line && (line < 10 || rig.list().first() < line));
      // A page is what is seen, also when the key comes before the first frame.
      rig.press(XKB_KEY_Escape);
      rig.select({caret(0)});
      rig.openOutline();
      Rig::until([&] { return rig.list().count() == 40; });
      rig.press(XKB_KEY_Page_Down);
      Rig::until([&] { return rig.list().selected() > 0; });
      TEST_CHECK(rig.list().selected() == many - 1);
      rig.press(XKB_KEY_Escape);
    }
  }

  // What has another modifier than Shift is the field's: it does not choose, move or close.
  void leavesChordsToTheField(::test::SceneCapture& capture) {
    PlacesRig rig(capture, kSource, "a.rs");
    rig.openOutline();
    rig.write("a");
    rig.listed(4);
    const auto selected = rig.list().selected();
    const auto shown = rig.list().shownCount();
    TEST_CHECK(shown > 1);
    for (const auto modifiers : {std::uint32_t{kCtrl}, std::uint32_t{KeyMod::Alt}}) {
      for (const auto sym : {XKB_KEY_Return, XKB_KEY_Escape, XKB_KEY_Down, XKB_KEY_Page_Down}) {
        rig.press(sym, modifiers);
        rig.settle();
        TEST_CHECK(rig.view->places() != nullptr && rig.list().selected() == selected);
      }
    }
    rig.press('a', kCtrl);
    rig.press(XKB_KEY_BackSpace);
    rig.settle();
    TEST_CHECK(rig.field().value().empty() && rig.list().shownCount() == 4 && rig.content() == kSource);
  }

  // A list closed while its field has not the keyboard leaves that where it is.
  void leavesTheKeyboardElsewhere(::test::SceneCapture& capture) {
    PlacesRig rig(capture, kSource, "a.rs");
    int wanted = 0;
    rig.openOutline();
    rig.listed(4);
    rig.view->hooks.focusWanted = [&](InputArea&) { ++wanted; };
    rig.view->foldAll(); // nothing of the list
    rig.settle();
    TEST_CHECK(wanted == 0);
    rig.dispatcher.setFocus(nullptr); // which dismisses it
    rig.settle();
    TEST_CHECK(rig.view->places() == nullptr && wanted == 0 && !rig.view->inputArea().focused());
  }

  void saysWhenThereIsNothing(::test::SceneCapture& capture) {
    PlacesRig rig(capture, "only words\n", "a.txt");
    rig.openOutline();
    Rig::until([&] { return rig.list().title() == "Nothing is declared in this file."; });
    keep(rig.settle(), "engine-editor-outline-empty", 1);
    rig.press(XKB_KEY_Return);
    rig.press(XKB_KEY_Down);
    TEST_CHECK(rig.view->places() != nullptr && rig.list().count() == 0);
    // A press beside it goes to the text.
    rig.click(200, 250);
    TEST_CHECK(rig.view->places() == nullptr && rig.selections() == Selections{caret(11)});
    // Without a way to give the field the keyboard there is no outline.
    rig.view->hooks.focusWanted = nullptr;
    rig.openOutline();
    TEST_CHECK(rig.view->places() == nullptr);
  }

  void isInTheMenu(::test::SceneCapture& capture) {
    PlacesRig rig(capture, kSource, "a.rs");
    std::vector<std::vector<EditorCommand>> menu;
    LayoutRect place;
    rig.view->hooks.menuWanted = [&](auto groups, LayoutRect at) {
      menu = std::move(groups);
      place = at;
    };
    const auto open = [&] {
      menu.clear();
      const auto [x, y] = rig.placeOf(1, 3);
      (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, true, ++rig.serial, 0, false);
      (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, false, ++rig.serial, 0, false);
      Rig::until([&] { return !menu.empty(); });
    };
    // By the keyboard it is at the caret, also when that is scrolled away.
    rig.select({caret(static_cast<std::uint32_t>(kSource.find("area")))});
    for (const auto& [sym, modifiers] : {std::pair(XKB_KEY_Menu, 0U), std::pair(XKB_KEY_F10, kShift)}) {
      menu.clear();
      rig.press(sym, modifiers);
      const auto cell = rig.view->caretRect();
      TEST_CHECK(!menu.empty() && cell && place.x == cell->x && place.y == cell->y && place.height == cell->height);
    }
    const auto outline = [&] -> const EditorCommand* {
      for (const auto& group : menu) {
        for (const auto& command : group) {
          if (command.label == "Outline") {
            return &command;
          }
        }
      }
      return nullptr;
    };
    open();
    TEST_CHECK(outline() != nullptr && outline()->shortcut == "Ctrl+Shift+O" && outline()->enabled);
    outline()->run();
    rig.listed(4);
    rig.press(XKB_KEY_Escape);
    rig.view->hooks.focusWanted = nullptr;
    open();
    TEST_CHECK(outline() == nullptr);
  }

  // The engine these tests run may be older than the request; what it lacks is not offered.
  bool offers(const Rig& rig, std::uint8_t operation) {
    if (!rig.text->offers(operation)) {
      std::println("skipped: this engine does not take request {}", operation);
    }
    return rig.text->offers(operation);
  }

  void goesToALine(::test::SceneCapture& capture) {
    std::string text = "one\ntwo ä three\n";
    for (int i = 0; i < 200; ++i) {
      text += '\n';
    }
    text += "last";
    PlacesRig rig(capture, text, "a.txt");
    if (!offers(rig, request::kGo)) {
      return;
    }
    const auto end = static_cast<std::uint32_t>(text.size());
    const auto go = [&](std::string_view typed) {
      const bool waits = !rig.view->settled(); // then all of it does, in its order
      rig.press('g', kCtrl);
      TEST_CHECK(waits || (&rig.view->keyArea() == rig.list().filterArea() && rig.list().filterArea()->focused()));
      rig.write(typed);
      rig.press(XKB_KEY_Return);
      rig.settle();
      return rig.view->places() == nullptr && rig.view->inputArea().focused();
    };
    TEST_CHECK(go("2") && rig.selections() == Selections{caret(4)} && rig.left == std::vector{0U});
    TEST_CHECK(go(" 2:7 ") && rig.selections() == Selections{caret(11)}); // characters, not bytes
    TEST_CHECK(go("2:99") && rig.selections() == Selections{caret(16)} && rig.view->scrollY() == 0);
    TEST_CHECK(go("203") && rig.selections() == Selections{caret(end - 4)} && rig.view->scrollY() > 0);
    TEST_CHECK(go("1") && rig.selections() == Selections{caret(0)} && rig.view->scrollY() == 0);
    TEST_CHECK(go("100") && std::abs(rig.view->caretRect().value().y - (rig.view->height() / 2)) < 30); // in the middle
    TEST_CHECK(go("1"));
    TEST_CHECK(go("99999999999:99999999999") && rig.selections() == Selections{caret(end)});
    TEST_CHECK(rig.left.size() == 8 && rig.content() == text);

    // What is no line is not left, and goes on being edited.
    for (const std::string_view wrong : {"", "0", "2:0", "2:", ":3", "-1", "1x", "1:2:3", "one"}) {
      TEST_CHECK(!go(wrong) && rig.field().invalid() && rig.selections() == Selections{caret(end)});
      if (wrong == "one") {
        keep(rig.settle(), "engine-editor-go-to-line", 1);
      }
      rig.press(XKB_KEY_Escape);
      TEST_CHECK(rig.view->places() == nullptr && rig.view->inputArea().focused());
    }
    TEST_CHECK(!go("2:"));
    rig.press('4', 0, '4');
    TEST_CHECK(!rig.field().invalid() && rig.list().title() == "Go to a line from 1 to 203");
    rig.press(XKB_KEY_Return);
    TEST_CHECK(rig.selections() == Selections{caret(7)} && rig.left.size() == 9);

    // After an edit on its way, and with the view gone before the answer.
    rig.press('x', 0, 'x');
    TEST_CHECK(go("1") && rig.selections() == Selections{caret(0)});
    rig.press('g', kCtrl);
    rig.write("3");
    rig.press(XKB_KEY_Return);
    rig.dispatcher.setSceneRoot(nullptr);
    rig.view.reset();
    (void)rig.content();
    rig.makeView();
    rig.hook();
    TEST_CHECK(rig.selections() == Selections{caret(18)});
    // Without a way to give the field the keyboard there is no such command.
    rig.view->hooks.focusWanted = nullptr;
    rig.press('x', 0, 'x');
    rig.settle();
    TEST_CHECK(!rig.offer('g', kCtrl) && rig.view->places() == nullptr);
  }

  void goesIntoAFold(::test::SceneCapture& capture) {
    PlacesRig rig(capture, kSource, "a.rs");
    if (!offers(rig, request::kGo)) {
      return;
    }
    rig.view->foldAll();
    rig.settle();
    TEST_CHECK(rig.view->lineHidden(4));
    rig.press('g', kCtrl);
    rig.write("5:9");
    rig.press(XKB_KEY_Return);
    rig.settle();
    TEST_CHECK(!rig.view->lineHidden(4) && rig.text->rows().caretLine == 4 && rig.text->rows().caretColumn == 8);
  }

  // A name the text does not declare, or only imports, is the application's to find; every other one is found here.
  void looksElsewhere(::test::SceneCapture& capture) {
    const std::string text = "use shapes::area;\n"
                             "fn own(size: u32) { area(size); lost(); own(1); }\n"
                             "struct Kept;\n";
    PlacesRig rig(capture, text, "a.rs");
    std::vector<std::string> wanted;
    const auto hook = [&] {
      rig.view->hooks.declarationWanted = [&](std::string name) { wanted.push_back(std::move(name)); };
    };
    hook();
    const auto at = [&](std::string_view what) { return static_cast<std::uint32_t>(text.find(what)); };
    // What was asked is answered, also what was asked because of it: a scan takes its turn after the ones before it,
    // while other requests pass them.
    const auto answered = [&] {
      for (int i = 0; i < 2; ++i) { // the declaration, and then its scan
        bool done = false;
        rig.text->scan("own", [&](const incant::Reply&) { done = true; });
        Rig::until([&] { return done; });
      }
    };
    const auto follow = [&](std::uint32_t position) {
      rig.select({caret(position)});
      rig.press(XKB_KEY_F12);
      rig.settle();
      answered();
      rig.settle();
    };
    follow(at("area(size)"));
    follow(at("area;"));
    follow(at("lost") + 4); // right behind it
    TEST_CHECK((wanted == std::vector<std::string>{"area", "area", "lost"}) && rig.view->places() == nullptr);
    TEST_CHECK(rig.selections() == Selections{caret(at("lost") + 4)} && rig.left.empty());

    follow(at("size);"));
    TEST_CHECK(rig.selections() == Selections{caret(at("size:"))});
    follow(at("size:")); // declared here, so where it is used
    TEST_CHECK(rig.view->places() != nullptr && rig.list().count() == 2);
    rig.press(XKB_KEY_Escape);
    follow(at("own(size"));
    TEST_CHECK(rig.view->places() != nullptr && rig.list().count() == 2);
    rig.press(XKB_KEY_Escape);
    follow(at("Kept"));
    follow(at("struct"));
    TEST_CHECK(rig.view->places() == nullptr && wanted.size() == 3 && rig.refusals.empty());

    // What is typed before it is known comes after it.
    rig.select({caret(at("lost"))});
    rig.press(XKB_KEY_F12);
    rig.press('x', 0, 'x');
    rig.settle();
    TEST_CHECK(wanted.size() == 4 && wanted.back() == "lost" && rig.view->places() == nullptr);
    TEST_CHECK(rig.content().contains(" xlost()"));
    rig.press('z', kCtrl);
    rig.settle();
    // Nobody to ask: the import, and the uses here.
    rig.view->hooks.declarationWanted = nullptr;
    follow(at("area(size)"));
    TEST_CHECK(rig.selections() == Selections{caret(at("area;"))} && wanted.size() == 4);
  }

  // While it is not known yet whether the text declares a name, what is typed waits, at any time. After the end of the
  // view or of the engine nothing is looked for elsewhere.
  void looksElsewhereUntilItGoes(::test::SceneCapture& capture) {
    std::string text = "fn main() { lost(); }\n";
    for (int i = 0; i < 4000; ++i) {
      text += std::format("fn step{}() {{ step{}(); }}\n", i, i / 2);
    }
    const auto lost = static_cast<std::uint32_t>(text.find("lost"));
    PlacesRig rig(capture, text, "a.rs");
    int wanted = 0;
    const auto ask = [&](int turns) {
      rig.view->hooks.declarationWanted = [&](const std::string& name) { wanted += name == "lost" ? 1 : 100; };
      rig.select({caret(lost)});
      wanted = 0;
      rig.press(XKB_KEY_F12);
      for (int i = 0; i < turns && wanted == 0; ++i) {
        (void)g_main_context_iteration(nullptr, FALSE);
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
      return wanted;
    };
    TEST_CHECK(ask(100'000) == 1);
    int before = 0; // rounds that ended it before it was known
    for (int round = 0; round < 60; ++round) {
      const int known = ask(round);
      before += known == 0 ? 1 : 0;
      if (round % 2 == 0) {
        rig.press('x', 0, 'x');
      } else {
        rig.dispatcher.setSceneRoot(nullptr);
        rig.view.reset();
      }
      for (int i = 0; i < 2; ++i) { // the uses, and then the scan, which takes its turn among the requests
        bool done = false;
        rig.text->scan("lost", [&](const incant::Reply&) { done = true; });
        Rig::until([&] { return done; });
      }
      if (round % 2 == 0) {
        rig.settle();
        TEST_CHECK(wanted == 1 && rig.content().starts_with("fn main() { xlost(); }\n"));
      } else {
        TEST_CHECK(wanted == known);
      }
      if (round % 2 == 0) {
        rig.press('z', kCtrl);
      } else {
        rig.makeView();
        rig.hook();
      }
      rig.settle();
    }
    TEST_CHECK(before > 0 && rig.content() == text);
    (void)ask(3);
    const auto engine = incant::Engine::shared(program().value()).value();
    TEST_CHECK(::kill(engine->pid(), SIGKILL) == 0);
    Rig::until([&] { return rig.text->stopped(); });
    TEST_CHECK(wanted <= 1);
  }

  // The list is closed, the text changes, or the view, the text's engine or all of them go while an answer is owed.
  void endsAtAnyTime(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; i < 20'000; ++i) {
      text += std::format("fn step{}() {{}}\n", i);
    }
    PlacesRig rig(capture, text, "a.rs");
    rig.openOutline();
    rig.press(XKB_KEY_Escape);
    rig.openOutline(); // the answer to the first one is not for this list
    rig.write("step77");
    rig.listed(10'000);
    TEST_CHECK(rig.list().title() == "Declarations: 10000+" && rig.list().shownCount() == 111);
    rig.press(XKB_KEY_Escape);

    rig.openOutline();
    rig.view->setShown(false);
    TEST_CHECK(rig.view->places() == nullptr);
    rig.view->setShown(true);
    rig.openOutline();
    rig.dispatcher.setSceneRoot(nullptr);
    rig.view.reset();
    (void)rig.content(); // the answers have come
    rig.makeView();
    rig.hook();
    rig.openOutline();
    const auto engine = incant::Engine::shared(program().value()).value();
    TEST_CHECK(::kill(engine->pid(), SIGKILL) == 0);
    Rig::until([&] { return rig.text->stopped() && rig.view->places() == nullptr; });
    TEST_CHECK(rig.view->inputArea().focused());
    rig.openOutline(); // of a text that is gone
    Rig::until([&] { return rig.view->places() == nullptr; });
  }

  // The file changes on disk under a list: it shows the places there are now, and what was typed and selected stays.
  void takesTheFileOverAgain(::test::SceneCapture& capture) {
    PlacesRig rig(capture, kSource, "a.rs");
    std::vector<std::string> said;
    rig.view->hooks.said = [&](const std::string& sentence) { said.push_back(sentence); };
    const auto reload = [&](std::string text) {
      rig.text->reload(std::move(text));
      rig.settle();
    };
    const auto longer = "struct First;\n// Circle\n" + std::string(kSource);
    rig.openOutline();
    rig.write("circle");
    rig.press(XKB_KEY_Down);
    rig.press(XKB_KEY_Up);
    rig.listed(4);
    reload(longer);
    TEST_CHECK(rig.view->places() != nullptr && rig.list().count() == 5 && rig.list().title() == "Declarations: 5");
    TEST_CHECK(rig.field().value() == "circle" && rig.list().shownCount() == 1 && rig.list().selected() == 0);
    rig.press(XKB_KEY_Return);
    TEST_CHECK(rig.selections() == Selections{caret(static_cast<std::uint32_t>(longer.find("Circle {")))});
    // The entry that is selected is the one it was, and Enter waits for the places there are now.
    rig.openOutline();
    rig.listed(5);
    TEST_CHECK(rig.list().selected() == 2);
    rig.text->reload("\n" + longer);
    rig.press(XKB_KEY_Up);
    rig.press(XKB_KEY_Return);
    rig.settle();
    TEST_CHECK(rig.text->rows().caretLine == 4);
    // So does a click: one on the places from before goes nowhere.
    rig.openOutline();
    rig.listed(5);
    const auto stays = rig.selections();
    const auto answered = rig.text->answeredEdits();
    rig.text->reload(longer);
    rig.list().onChosen(0);
    Rig::until([&] {
      rig.pump();
      return rig.text->answeredEdits() != answered;
    });
    if (rig.list().item(0).where == "2") { // unless the new places are here as well
      rig.list().onChosen(0);
    }
    TEST_CHECK(rig.view->places() != nullptr);
    rig.settle();
    TEST_CHECK(rig.selections().front().head == stays.front().head - 1 && rig.list().item(0).where == "1");
    rig.press(XKB_KEY_Escape);

    // The uses of a name, and none any more.
    const std::string used = "fn own() {}\nfn main() { own(); own(); }\n";
    reload(used);
    rig.select({caret(static_cast<std::uint32_t>(used.find("own")))});
    rig.press(XKB_KEY_F12, kShift);
    rig.listed(3);
    rig.press(XKB_KEY_End);
    reload("// new\n" + used + "fn more() { own(); }\n");
    TEST_CHECK(rig.list().count() == 4 && rig.list().title() == "4 uses of own" && rig.list().item(0).where == "2");
    reload("nothing here\n");
    TEST_CHECK(rig.view->places() == nullptr && rig.view->inputArea().focused() && said.size() == 1);

    // How many lines there are.
    if (offers(rig, request::kGo)) {
      rig.press('g', kCtrl);
      rig.settle();
      TEST_CHECK(rig.list().title() == "Go to a line from 1 to 2");
      reload("a\nb\nc\nd");
      TEST_CHECK(rig.view->places() != nullptr && rig.list().title() == "Go to a line from 1 to 4");
      rig.press(XKB_KEY_Escape);
    }

    // The declaration of a name, which has moved by the time its place is known.
    reload(used);
    rig.select({caret(static_cast<std::uint32_t>(used.rfind("own")))});
    rig.press(XKB_KEY_F12);
    rig.text->reload("// new\n" + used);
    Rig::until([&] {
      rig.pump();
      return rig.view->line().idle();
    });
    rig.settle();
    TEST_CHECK(rig.selections() == Selections{caret(7 + 3)});
  }

  // Commands that come to nothing say why.
  void saysWhy(::test::SceneCapture& capture) {
    PlacesRig rig(capture, "fn own() {}\n\n", "a.rs");
    std::vector<std::string> said;
    rig.view->hooks.said = [&](const std::string& sentence) { said.push_back(sentence); };
    rig.view->hooks.renameWanted = [](const incant::Places&) { TEST_CHECK(false); };
    rig.view->hooks.goBack = [] { TEST_CHECK(false); };
    rig.view->hooks.mayGoBack = [] { return false; };
    rig.select({caret(12)});
    const std::string noName = "There is no name at the caret.";
    const auto says = [&](std::uint32_t sym, std::uint32_t modifiers, const std::string& sentence) {
      said.clear();
      rig.press(sym, modifiers);
      rig.settle();
      return said == std::vector{sentence} && rig.view->places() == nullptr;
    };
    TEST_CHECK(says(XKB_KEY_F12, 0, noName) && says(XKB_KEY_F12, kShift, noName) && says(XKB_KEY_F2, 0, noName));
    TEST_CHECK(says(XKB_KEY_minus, kCtrl | KeyMod::Alt, "There is no place to go back to."));
    TEST_CHECK(says(XKB_KEY_bracketleft, kCtrl, "There is nothing to fold here."));
    TEST_CHECK(says(XKB_KEY_bracketright, kCtrl, "Nothing is folded at this line."));
    // Of a text whose engine has ended no list is made.
    const auto engine = incant::Engine::shared(program().value()).value();
    TEST_CHECK(::kill(engine->pid(), SIGKILL) == 0);
    Rig::until([&] { return rig.text->stopped(); });
    for (const auto& [sym, modifiers] : std::initializer_list<std::pair<std::uint32_t, std::uint32_t>>{
             {XKB_KEY_F12, 0},
             {XKB_KEY_F12, kShift},
             {XKB_KEY_F2, 0},
             {'O', kCtrl | kShift},
             {'g', kCtrl},
             {XKB_KEY_space, kCtrl},
             {'f', kCtrl},
             {XKB_KEY_bracketleft, kCtrl}
         }) {
      said.clear();
      rig.press(sym, modifiers);
      TEST_CHECK(said.size() == 1 && rig.view->places() == nullptr && rig.view->findBar() == nullptr);
      TEST_CHECK(rig.view->line().idle());
    }
  }

  // An answer that comes to a view that is not shown any more does nothing.
  void leavesAHiddenViewAlone(::test::SceneCapture& capture) {
    const std::string text = "fn area() {}\nfn main() { area(); }\n";
    PlacesRig rig(capture, text, "a.rs");
    int asked = 0;
    rig.view->hooks.renameWanted = [&](const incant::Places&) { ++asked; };
    rig.view->hooks.usesWanted = [&](const incant::Places&) { ++asked; };
    rig.view->hooks.declarationWanted = [&](const std::string&) { ++asked; };
    const auto at = static_cast<std::uint32_t>(text.rfind("area"));
    for (const auto& [sym, modifiers] : std::initializer_list<std::pair<std::uint32_t, std::uint32_t>>{
             {XKB_KEY_F12, 0}, {XKB_KEY_F12, kShift}, {XKB_KEY_F2, 0}
         }) {
      rig.select({caret(at)});
      rig.press(sym, modifiers);
      rig.view->setShown(false);
      TEST_CHECK(rig.content() == text);
      rig.view->setShown(true);
      rig.settle();
      TEST_CHECK(rig.view->places() == nullptr && rig.selections() == Selections{caret(at)});
      TEST_CHECK(rig.left.empty() && asked == 0);
      rig.press(sym, modifiers); // and it does something in one that is
      rig.settle();
      TEST_CHECK(!rig.left.empty() || asked == 1 || rig.view->places() != nullptr);
      rig.left.clear();
      asked = 0;
      if (rig.view->places() != nullptr) {
        rig.press(XKB_KEY_Escape);
      }
    }
  }

  // What is dropped goes after the call, when the scene and its animations may be gone.
  void dropsAfterTheScene() {
    struct Told : Node {
      bool* gone;
      explicit Told(bool& flag) : gone(&flag) {}
      ~Told() override { *gone = true; }
    };
    bool gone = false;
    int steps = 0;
    auto animations = std::make_unique<AnimationManager>();
    auto scene = std::make_unique<Node>();
    scene->setAnimationManager(animations.get());
    auto* const list = scene->addChild(std::make_unique<Node>());
    auto* const row = list->addChild(std::make_unique<Told>(gone));
    TEST_CHECK(row->animationManager() == animations.get());
    (void)animations->animate(0.0F, 1.0F, 1000.0F, Easing::Linear, [&](float) { ++steps; }, {}, row);
    luciole::dropLater(scene->removeChild(list));
    luciole::dropLater(nullptr);
    TEST_CHECK(!gone && !animations->hasActive() && steps == 0);
    scene.reset();
    animations.reset();
    Rig::pump();
    TEST_CHECK(gone);
  }

  // A button whose colors are on their way goes: what would have colored it goes with it.
  void dropsAButtonBeingColored(::test::SceneCapture& capture) {
    AnimationManager animations; // outlives the scene
    Node scene;
    scene.setAnimationManager(&animations);
    auto* const button = static_cast<Button*>(scene.addChild(std::make_unique<Button>()));
    (void)capture.capture(scene, 100, 40, 1); // changes of color are animated from the first layout on
    button->setSelected(true);
    TEST_CHECK(animations.hasActive());
    luciole::dropLater(scene.removeChild(button));
    TEST_CHECK(!animations.hasActive());
    Rig::pump(); // the button is destroyed
    animations.tick(0);
  }

  // The places kept for Go Back have no more mark layers than there are places, which is 50. One that was given up goes
  // nowhere, and one that is kept goes to its own text, also after others were gone back to and new ones kept.
  void keepsNoMoreSpotsThanPlaces(::test::SceneCapture& capture) {
    std::string content;
    for (int i = 0; i < 80; ++i) {
      content += "x\n";
    }
    PlacesRig rig(capture, content, "notes.txt");
    const auto marked = [&] {
      std::size_t found = 0;
      std::size_t answered = 0;
      for (std::uint32_t layer = 0; layer < 80; ++layer) {
        rig.text->ask(incant::request::marks((1U << 30U) + layer), [&](incant::Reply reply) {
          const auto* const marks = std::get_if<incant::Marks>(&reply);
          TEST_CHECK(marks != nullptr);
          found += marks->marks.size();
          ++answered;
        });
      }
      Rig::until([&] { return answered == 80; });
      return found;
    };
    const auto goes = [&](std::uint64_t spot, std::uint32_t to) {
      rig.select({caret(0)});
      TEST_CHECK(rig.view->goToSpot(spot));
      rig.settle();
      Rig::until([&] { return rig.view->line().idle(); });
      TEST_CHECK(rig.selections() == Selections{caret(to)});
    };
    std::vector<std::uint64_t> spots;
    const auto keep = [&](std::uint32_t at) {
      const auto spot = rig.view->keepSpot(at);
      TEST_CHECK(spot.has_value());
      spots.push_back(*spot);
    };
    for (std::uint32_t i = 0; i < 60; ++i) {
      keep(2 * i);
    }
    TEST_CHECK(marked() == 50);
    for (std::uint32_t i = 0; i < 10; ++i) {
      TEST_CHECK(!rig.view->goToSpot(spots[i]));
    }
    rig.select({caret(0)});
    rig.type("ab"); // which the places kept move with
    rig.settle();
    for (std::uint32_t i = 59; i >= 40; --i) {
      goes(spots[i], (2 * i) + 2);
    }
    for (std::uint32_t i = 60; i < 80; ++i) {
      keep((2 * (i - 60)) + 2);
    }
    TEST_CHECK(marked() == 50);
    for (std::uint32_t i = 79; i >= 60; --i) {
      goes(spots[i], (2 * (i - 60)) + 2);
    }
    for (std::uint32_t i = 39; i >= 10; --i) {
      goes(spots[i], (2 * i) + 2);
    }
    TEST_CHECK(marked() <= 50);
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
  listsWhatIsDeclared(*capture);
  filters(*capture);
  fillsItsRoom(*capture);
  leavesChordsToTheField(*capture);
  leavesTheKeyboardElsewhere(*capture);
  saysWhenThereIsNothing(*capture);
  isInTheMenu(*capture);
  goesToALine(*capture);
  goesIntoAFold(*capture);
  looksElsewhere(*capture);
  looksElsewhereUntilItGoes(*capture);
  endsAtAnyTime(*capture);
  takesTheFileOverAgain(*capture);
  saysWhy(*capture);
  leavesAHiddenViewAlone(*capture);
  dropsAfterTheScene();
  dropsAButtonBeingColored(*capture);
  keepsNoMoreSpotsThanPlaces(*capture);
  return 0;
}
