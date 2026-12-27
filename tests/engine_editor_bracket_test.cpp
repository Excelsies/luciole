#include "engine_editor_rig.h"
#include "ui/palette.h"

#include <string>
#include <vector>

// The bracket at the caret and its partner.
using luciole::test::engine::caret;
using luciole::test::engine::pixelsOf;
using luciole::test::engine::program;
using luciole::test::engine::Rig;
using luciole::test::tiles::Pixel;
namespace request = luciole::incant::request;
namespace incant = luciole::incant;

namespace {
  Pixel pixelOf(const Color& color) {
    const auto part = [](float value) { return static_cast<std::uint8_t>(std::lround(value * 255)); };
    return {part(color.r), part(color.g), part(color.b)};
  }

  void findsThePartner(::test::SceneCapture& capture) {
    Rig rig(capture, "f(a[1]);\nx = ((1);\n", "a.py");
    rig.settle();
    using incant::BracketState;
    const auto found = [&](std::uint32_t position) {
      rig.select({caret(position)});
      return rig.view->bracket();
    };
    TEST_CHECK((found(1) == incant::Bracket{.state = BracketState::Pair, .position = 1, .partner = 6}));
    TEST_CHECK((found(7) == incant::Bracket{.state = BracketState::Pair, .position = 6, .partner = 1}));
    TEST_CHECK((found(4) == incant::Bracket{.state = BracketState::Pair, .position = 3, .partner = 5}));
    TEST_CHECK(!found(0) && !found(9));
    const auto alone = found(13);
    TEST_CHECK(alone && alone->state == BracketState::Alone && alone->position == 13);
    // A frame around both, in the warning color around one alone.
    const auto edge = [&](std::uint32_t line, std::uint32_t byte, ColorRole role) {
      const auto pixels = rig.settle();
      const auto cell = *rig.view->cellRect(line, byte);
      return pixelsOf(
                 pixels, {.x = cell.x, .y = cell.y, .width = 1, .height = cell.height}, 1, pixelOf(colorForRole(role)),
                 20
             )
          > static_cast<std::size_t>(cell.height * 0.8F);
    };
    TEST_CHECK(edge(1, 4, ColorRole::Error));
    (void)found(1);
    TEST_CHECK(edge(0, 1, ColorRole::OnSurfaceVariant) && edge(0, 6, ColorRole::OnSurfaceVariant));
    TEST_CHECK(!edge(1, 4, ColorRole::Error));
    // A selection, several carets and an edit take it away, and the last of many motions counts.
    rig.select({{.anchor = 0, .head = 1}});
    TEST_CHECK(!rig.view->bracket());
    rig.select({caret(1), caret(4)});
    TEST_CHECK(!rig.view->bracket());
    for (const std::uint32_t position : {1U, 4U, 0U, 1U, 4U}) {
      rig.text->move(request::select({caret(position)}));
    }
    rig.settle();
    TEST_CHECK(rig.view->bracket() && rig.view->bracket()->position == 3);
    rig.text->edit(request::insert("z"));
    rig.settle();
    TEST_CHECK(!rig.view->bracket());
  }

  // Also where the caret's line is known only after the caret is there, and after the file's text was read again.
  void findsThePartnerElsewhere(::test::SceneCapture& capture) {
    std::string source;
    for (int i = 0; i < 600; ++i) {
      source += "a = 1\n";
    }
    const auto place = static_cast<std::uint32_t>(source.size() + 1);
    source += "f(a)\n";
    Rig rig(capture, source, "a.py");
    rig.settle();
    rig.view->goTo(place);
    rig.settle();
    TEST_CHECK(
        rig.view->bracket() && rig.view->bracket()->position == place && rig.view->bracket()->partner == place + 2
    );
    // Scrolling asks for nothing.
    const auto heard = rig.text->heard();
    rig.view->scrollTo(0, 0);
    rig.settle();
    TEST_CHECK(rig.text->heard() > heard && rig.view->bracket());
    rig.text->reload("b = 1\n" + source);
    rig.settle();
    rig.view->goTo(place + 6);
    rig.settle();
    TEST_CHECK(rig.view->bracket() && rig.view->bracket()->position == place + 6);
    rig.text->reload(source);
    rig.settle();
    TEST_CHECK(!rig.view->bracket() || rig.view->bracket()->position == place);
    // Another text at the same place is another question.
    Rig other(capture, "(a)\n", "a.py");
    other.settle();
    TEST_CHECK(other.view->bracket().has_value());
    other.text->reload("bab\n");
    other.settle();
    TEST_CHECK(!other.view->bracket());
    // Hidden, the view asks for nothing, and it catches up once it is shown.
    rig.view->setShown(false);
    rig.text->move(request::select({caret(0)}));
    rig.text->move(request::select({caret(place + 3)}));
    Rig::until([&] { return rig.text->settled(); });
    TEST_CHECK(!rig.view->bracket());
    rig.view->setShown(true);
    rig.settle();
    TEST_CHECK(rig.view->bracket() && rig.view->bracket()->partner == place);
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
  findsThePartner(*capture);
  findsThePartnerElsewhere(*capture);
  return 0;
}
