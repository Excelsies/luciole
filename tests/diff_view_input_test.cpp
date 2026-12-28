#include "diff_view_rig.h"

using namespace luciole::test::diff;

namespace {
  constexpr const char* kOlder = "one\ntwo here\nthree\nfour\n";
  constexpr const char* kNewer = "one\n2 here\ntwo and a half\nthree\nfour";

  std::string manyChanges(std::string_view changed) {
    std::string out;
    for (int i = 0; i < 6; ++i) {
      out += numbered(0, 40) + std::format("{} {}\n", changed, i);
    }
    return out + numbered(0, 40);
  }

  // The keys go from change to change, each with the lines before it, and stop at the ends.
  void goesFromChangeToChange(::test::SceneCapture& capture) {
    Rig rig(capture, manyChanges("before"), manyChanges("after"));
    rig.height = 200;
    (void)rig.settle();
    TEST_CHECK(rig.view->summary()->changes == 6);
    std::vector<std::size_t> seen;
    for (int i = 0; i < 8; ++i) {
      TEST_CHECK(rig.key(XKB_KEY_F7));
      (void)rig.settle();
      seen.push_back(rig.view->changeInView().value());
      const auto row = rig.view->rowRect(rig.view->rowLayout().rowsOf(seen.back()).first);
      TEST_CHECK(row.y >= 0 && row.y + row.height <= 200);
    }
    TEST_CHECK(seen == (std::vector<std::size_t>{0, 1, 2, 3, 4, 5, 5, 5}));
    const auto pixels = rig.settle();
    keep(pixels, "diff-gone-to", 1);
    auto mark = rig.view->rowRect(rig.view->rowLayout().rowsOf(5).first);
    mark.width = 3;
    TEST_CHECK(pixelsOf(pixels, mark, 1, bytesOf(rig.view->colors().inView), 6) > 20);
    TEST_CHECK(!rig.view->nextChange());
    seen.clear();
    while (rig.view->previousChange()) {
      (void)rig.settle();
      seen.push_back(rig.view->changeInView().value());
    }
    TEST_CHECK(seen == (std::vector<std::size_t>{4, 3, 2, 1, 0}));
    // From where the view was scrolled to, not from the change gone to before.
    rig.view->scrollTo(0, rig.view->maxScrollY());
    (void)rig.settle();
    TEST_CHECK(rig.key(XKB_KEY_F7, KeyMod::Shift));
    (void)rig.settle();
    TEST_CHECK(rig.view->changeInView() >= 4U);
  }

  void scrolls(::test::SceneCapture& capture) {
    const auto text = numbered(0, 3) + std::string(300, 'x') + "\n" + manyChanges("before");
    Rig rig(capture, text, numbered(0, 3) + std::string(300, 'y') + "\n" + manyChanges("after"));
    (void)rig.settle();
    TEST_CHECK(rig.view->maxScrollY() > 100 && rig.view->maxScrollX() > 100);
    const auto row = rig.view->rowRect(0).height;
    TEST_CHECK(rig.key(XKB_KEY_Down) && rig.key(XKB_KEY_Down));
    TEST_NEAR(rig.view->scrollY(), 2.0 * row, 0.01);
    TEST_CHECK(rig.key(XKB_KEY_Up) && rig.key(XKB_KEY_Page_Down));
    TEST_NEAR(rig.view->scrollY(), 400.0 - row, 0.01);
    TEST_CHECK(rig.key(XKB_KEY_End));
    TEST_NEAR(rig.view->scrollY(), rig.view->maxScrollY(), 0.01);
    TEST_CHECK(rig.key(XKB_KEY_Page_Up) && rig.key(XKB_KEY_Home) && rig.view->scrollY() == 0);
    (void)rig.settle();
    TEST_CHECK(rig.key(XKB_KEY_Right) && rig.view->scrollX() > 0);
    TEST_CHECK(rig.key(XKB_KEY_Left) && rig.view->scrollX() == 0);
    TEST_CHECK(rig.wheel(300, 200, true, 2) && rig.view->scrollY() > 0);
    rig.held = KeyMod::Shift;
    TEST_CHECK(rig.wheel(300, 200, true, 2) && rig.view->scrollX() > 0);
    // Both texts go sideways together.
    rig.view->setSideBySide(true);
    (void)rig.settle();
    rig.view->scrollTo(80, 0);
    (void)rig.settle();
    TEST_NEAR(rig.cell(DiffSide::Newer, 3, 20).x - rig.cell(DiffSide::Older, 3, 20).x, 350.0F, 1.0F);
    TEST_CHECK(!rig.key(XKB_KEY_Down, KeyMod::Alt) && !rig.key(XKB_KEY_F7, KeyMod::Alt));
  }

  // Keys that a text would take, and that the page would give to the files, stay with the view. Those of the window and
  // the page go on.
  void keepsKeysFromTheFiles(::test::SceneCapture& capture) {
    Rig rig(capture, kOlder, kNewer);
    (void)rig.settle();
    constexpr auto ctrl = KeyMod::Ctrl;
    constexpr auto shift = KeyMod::Shift;
    constexpr auto alt = KeyMod::Alt;
    const std::pair<std::uint32_t, std::uint32_t> kept[]{
        {'x', ctrl},
        {'v', ctrl},
        {'z', ctrl},
        {'Z', ctrl | shift},
        {XKB_KEY_Insert, shift},
        {XKB_KEY_Delete, 0},
        {XKB_KEY_Delete, shift},
        {XKB_KEY_KP_Delete, 0},
        {XKB_KEY_BackSpace, 0},
        {XKB_KEY_BackSpace, shift},
        {XKB_KEY_Return, 0},
        {XKB_KEY_Return, shift},
        {XKB_KEY_KP_Enter, 0},
        {XKB_KEY_Return, ctrl},
        {XKB_KEY_Return, ctrl | shift},
        {XKB_KEY_Return, ctrl | alt},
        {XKB_KEY_Return, alt | shift},
        {XKB_KEY_F2, 0},
        {XKB_KEY_F2, shift},
        {XKB_KEY_space, 0},
        {XKB_KEY_space, shift},
        {XKB_KEY_space, ctrl},
        {'x', 0},
        {'X', shift},
        {'7', 0},
        {XKB_KEY_eacute, 0},
        {'c', ctrl | alt},
        {'u', ctrl | alt},
        {'N', ctrl | shift},
        {'n', ctrl | alt},
        {'I', ctrl | shift},
        {'s', ctrl},
    };
    for (const auto& [sym, modifiers] : kept) {
      if (!rig.key(sym, modifiers)) {
        std::println("key {:#x} with {} goes to the page", sym, modifiers);
        TEST_CHECK(false);
      }
    }
    const std::pair<std::uint32_t, std::uint32_t> passed[]{
        {XKB_KEY_Tab, 0},      {XKB_KEY_ISO_Left_Tab, shift},
        {XKB_KEY_F1, 0},       {XKB_KEY_F3, 0},
        {XKB_KEY_F4, 0},       {XKB_KEY_F5, 0},
        {XKB_KEY_F9, 0},       {XKB_KEY_F11, 0},
        {'t', ctrl},           {'w', ctrl},
        {'q', ctrl},           {'f', ctrl},
        {'l', ctrl},           {'h', ctrl},
        {'4', ctrl},           {'=', ctrl},
        {',', ctrl},           {XKB_KEY_Left, alt},
        {XKB_KEY_Up, alt},     {XKB_KEY_Home, alt},
        {XKB_KEY_Return, alt}, {XKB_KEY_Menu, 0},
        {XKB_KEY_F10, shift},  {'x', KeyMod::Super},
    };
    for (const auto& [sym, modifiers] : passed) {
      if (rig.key(sym, modifiers)) {
        std::println("key {:#x} with {} stays with the view", sym, modifiers);
        TEST_CHECK(false);
      }
    }
  }

  // A copy holds the text alone: no numbers and no signs, each piece from the text it is shown of.
  void copies(::test::SceneCapture& capture) {
    Rig rig(capture, kOlder, kNewer);
    (void)rig.settle();
    TEST_CHECK(rig.rows() == "=0,0 -1 +1 +2 =2,3 -3 +4");
    TEST_CHECK(!rig.copied()); // nothing is selected
    const auto drag = [&](DiffSide a, std::uint32_t line, std::uint32_t byte, DiffSide b, std::uint32_t to,
                          std::uint32_t end) {
      rig.dragFrom(rig.placeOf(a, line, byte), rig.placeOf(b, to, end));
      const auto pixels = rig.settle();
      keep(pixels, "diff-selection", 1);
      return rig.copied();
    };
    TEST_CHECK(drag(DiffSide::Newer, 1, 2, DiffSide::Newer, 1, 5) == "her");
    TEST_CHECK(drag(DiffSide::Newer, 0, 1, DiffSide::Newer, 1, 3) == "ne\ntwo here\n2 h");
    TEST_CHECK(drag(DiffSide::Newer, 1, 3, DiffSide::Newer, 0, 1) == "ne\ntwo here\n2 h");
    TEST_CHECK(drag(DiffSide::Older, 1, 4, DiffSide::Newer, 2, 3) == "here\n2 here\ntwo");
    TEST_CHECK(rig.key(XKB_KEY_a, KeyMod::Ctrl));
    TEST_CHECK(rig.copied() == "one\ntwo here\n2 here\ntwo and a half\nthree\nfour\nfour");
    // Escape takes the selection first, and then is the caller's.
    TEST_CHECK(rig.key(XKB_KEY_Escape) && rig.escapes == 0 && !rig.copied());
    TEST_CHECK(rig.key(XKB_KEY_Escape) && rig.escapes == 1);
    rig.view->hooks.escape = {};
    TEST_CHECK(!rig.key(XKB_KEY_Escape));

    rig.view->setSideBySide(true);
    (void)rig.settle();
    TEST_CHECK(rig.rows() == "=0,0 1|1 .|2 =2,3 3|4");
    TEST_CHECK(drag(DiffSide::Older, 0, 1, DiffSide::Older, 2, 2) == "ne\ntwo here\nth");
    TEST_CHECK(drag(DiffSide::Newer, 0, 1, DiffSide::Newer, 3, 2) == "ne\n2 here\ntwo and a half\nth");
    // A drag that strays into the other text stays in its own; beside a blank it reaches the end of the line above.
    const auto from = rig.placeOf(DiffSide::Older, 1, 4);
    const auto to = rig.placeOf(DiffSide::Newer, 2, 1);
    rig.dragFrom(from, to);
    TEST_CHECK(rig.copied() == "here");
    TEST_CHECK(rig.key(XKB_KEY_a, KeyMod::Ctrl) && rig.copied() == "one\ntwo here\nthree\nfour");
  }

  void selectsWordsAndLines(::test::SceneCapture& capture) {
    Rig rig(capture, "alpha beta gamma\nsecond line\n", "alpha beta delta\nsecond line\n");
    (void)rig.settle();
    const auto [x, y] = rig.placeOf(DiffSide::Newer, 0, 7);
    rig.click(x, y);
    rig.click(x, y);
    TEST_CHECK(rig.copied() == "beta");
    rig.click(x, y);
    TEST_CHECK(rig.copied() == "alpha beta delta");
    // A drag after a double click goes on by words, to either side, and keeps the first one.
    (void)rig.settle();
    std::this_thread::sleep_for(std::chrono::milliseconds(420));
    rig.click(x, y);
    rig.press(x, y);
    const auto later = rig.placeOf(DiffSide::Newer, 0, 13);
    rig.move(later.first, later.second);
    TEST_CHECK(rig.copied() == "beta delta");
    const auto earlier = rig.placeOf(DiffSide::Newer, 0, 2);
    rig.move(earlier.first, earlier.second);
    rig.release(earlier.first, earlier.second);
    TEST_CHECK(rig.copied() == "alpha beta");
    // Shift moves the end of a selection.
    std::this_thread::sleep_for(std::chrono::milliseconds(420));
    const auto start = rig.placeOf(DiffSide::Newer, 0, 1);
    rig.click(start.first, start.second);
    rig.held = KeyMod::Shift;
    rig.click(later.first, later.second);
    TEST_CHECK(rig.copied() == "lpha beta de");
  }

  // Lines folded away within a selection are part of it, and so is what a row leaves out of a very long line.
  void copiesWhatIsNotShown(::test::SceneCapture& capture) {
    const auto text = numbered(0, 60);
    Rig rig(capture, text + "a\n", text + "b\n");
    (void)rig.settle();
    TEST_CHECK(rig.key(XKB_KEY_a, KeyMod::Ctrl) && rig.copied() == text + "a\nb");
    TEST_CHECK(rig.view->rowLayout().row(0).kind == DiffRowKind::Fold);
    rig.dragFrom({200, 390}, rig.placeOf(DiffSide::Newer, 58, 4));
    TEST_CHECK(rig.copied() == " 58\nline 59\na\nb");
    const std::string longLine(30'000, 'x');
    Rig cut(capture, "short\n", longLine + "\n");
    (void)cut.settle();
    TEST_CHECK(cut.key(XKB_KEY_a, KeyMod::Ctrl) && cut.copied() == "short\n" + longLine);
  }

  // A text with thousands of pieces, more than one request can place.
  void copiesManyPieces(::test::SceneCapture& capture) {
    std::string before;
    std::string after;
    std::string both;
    for (int i = 0; i < 3000; ++i) {
      before += std::format("same {}\nold {}\n", i, i);
      after += std::format("same {}\nnew {}\n", i, i);
      both += std::format("same {}\nold {}\nnew {}\n", i, i, i);
    }
    Rig rig(capture, before, after);
    (void)rig.settle();
    TEST_CHECK(rig.key(XKB_KEY_a, KeyMod::Ctrl));
    const auto copied = rig.copied();
    TEST_CHECK(copied.has_value());
    both.pop_back();
    TEST_CHECK(copied == both);
  }

  // A drag past the edge scrolls and goes on selecting.
  void dragsPastTheEdge(::test::SceneCapture& capture) {
    Rig rig(capture, manyChanges("before"), manyChanges("after"));
    rig.height = 200;
    (void)rig.settle();
    const auto [x, y] = rig.placeOf(DiffSide::Newer, 40, 0);
    rig.press(x, y);
    rig.move(x, 230);
    TEST_CHECK(rig.view->scrollY() == 0);
    // It goes on without another motion.
    luciole::test::engine::Rig::until([&] {
      (void)rig.settle();
      return rig.view->scrollY() > 60;
    });
    rig.release(x, 230);
    (void)rig.settle();
    const auto left = rig.view->scrollY();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    (void)rig.settle();
    TEST_CHECK(rig.view->scrollY() == left);
    TEST_CHECK(rig.copied()->starts_with("after 0\nline 0\n"));
  }
} // namespace

int main() {
  if (!program()) {
    return 0;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  goesFromChangeToChange(*capture);
  scrolls(*capture);
  keepsKeysFromTheFiles(*capture);
  copies(*capture);
  selectsWordsAndLines(*capture);
  copiesWhatIsNotShown(*capture);
  copiesManyPieces(*capture);
  dragsPastTheEdge(*capture);
  return 0;
}
