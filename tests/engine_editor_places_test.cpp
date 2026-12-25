#include "engine_editor_rig.h"
#include "ui/controls/input.h"

#include <csignal>
#include <format>
#include <string>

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
    rig.view->hooks.menuWanted = [&](auto groups, LayoutRect) { menu = std::move(groups); };
    const auto open = [&] {
      menu.clear();
      const auto [x, y] = rig.placeOf(1, 3);
      (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, true, ++rig.serial, 0, false);
      (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, false, ++rig.serial, 0, false);
      Rig::until([&] { return !menu.empty(); });
    };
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
    rig.text->edit(request::insert("// "));
    Rig::until([&] { return rig.view->places() == nullptr; });
    TEST_CHECK(rig.view->inputArea().focused());
    rig.settle();
    // The places of a list are not those of a text that has changed under it.
    rig.openOutline();
    rig.listed(10'000);
    rig.text->edit(request::insert("// "));
    const auto before = rig.selections();
    rig.press(XKB_KEY_Down);
    rig.press(XKB_KEY_Return);
    TEST_CHECK(rig.view->places() == nullptr && rig.selections() == before);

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
  saysWhenThereIsNothing(*capture);
  isInTheMenu(*capture);
  endsAtAnyTime(*capture);
  return 0;
}
