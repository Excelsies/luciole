#include "test_check.h"
#include "workbench/entry_text.h"
#include "workbench/iris_facts.h"
#include "workbench/measure.h"
#include "workbench_fixture.h"
#include "workbench_iris_fixture.h"

#include <string>

// The piece that stands for the files the measure folded into one node: every view says what it is, in the words of
// the entry tooltip, the Iris table and the Iris readout.
namespace {
  using namespace luciole::workbench;
  using luciole::test::WorkbenchRow;
  using namespace luciole::test::iris;

  constexpr double kKiB = 1024.0;

  // "r" of 1000 KiB: ids 0 r, 1 big.bin (800 KiB), 2 the files remainder (200 KiB, `count` files, newest `modified`).
  Tree folderWithRemainder(double count, double modified) {
    return luciole::test::workbenchTree(
        {{.parent = -1, .name = "r", .folder = true, .bytes = 1000 * kKiB, .items = 1 + count, .files = 1 + count},
         {.parent = 0, .name = "big.bin", .bytes = 800 * kKiB, .modified = 100},
         {.parent = 0, .name = "", .bytes = 200 * kKiB, .items = count, .files = count, .modified = modified}},
        3700
    );
  }

  LayoutSettings sharesBySize() {
    LayoutSettings settings;
    settings.emphasis = 1;
    return settings;
  }

  void theRemainderTellsItsCountSizeShareAndNewestTime() {
    const auto tree = folderWithRemainder(37, 100);
    const auto settings = sharesBySize();
    TEST_CHECK(
        entryText(entryFacts(tree, 2, &settings)) == "37 more files\n200.0 KiB  ·  20%  ·  newest modified 1 h ago"
    );
  }

  void oneFileIsSaidInTheSingular() {
    const auto tree = folderWithRemainder(1, 100);
    const auto settings = sharesBySize();
    TEST_CHECK(entryFacts(tree, 2, &settings).name == "1 more file");
  }

  void aCountOfThousandsIsGrouped() {
    const auto tree = folderWithRemainder(12345, 100);
    TEST_CHECK(entryFacts(tree, 2).name == "12,345 more files");
  }

  void aTimeThatIsNotKnownIsNotSaid() {
    const auto tree = folderWithRemainder(37, 0);
    const auto facts = entryFacts(tree, 2);
    TEST_CHECK(facts.modified.empty() && facts.type.empty());
    TEST_CHECK(entryText(facts) == "37 more files\n200.0 KiB");
  }

  // A file with a name keeps its type and its own time.
  void aNamedFileIsUnchanged() {
    const auto tree = folderWithRemainder(37, 100);
    TEST_CHECK(entryText(entryFacts(tree, 1)) == "big.bin\n800.0 KiB  ·  BIN  ·  modified 1 h ago");
  }

  Scene compactScene(const Tree& tree) { return buildScene(tree, hostInput(340, 534, true)).value(); }

  void theIrisTableNamesTheRemainder() {
    const auto tree = folderWithRemainder(37, 100);
    const auto scene = compactScene(tree);
    const auto tip = shapeTip(tree, scene, {.node = 2, .role = shapeRole(SceneRole::Piece)});
    TEST_CHECK(tip.rows.size() == 3);
    TEST_CHECK(tip.rows[0].value == "37 more files" && tip.rows[1].value == "200.0 KiB");
  }

  void theIrisReadoutNamesTheRemainder() {
    const auto tree = folderWithRemainder(37, 100);
    const auto scene = compactScene(tree);
    ShapeMarks marks;
    marks.hovered = ShapeId{.node = 2, .role = shapeRole(SceneRole::Piece)};
    const auto line = readoutLine(tree, scene, marks, CursorStop::Marks);
    TEST_CHECK(line.text == "37 more files" && line.facts == "200.0 KiB");
  }
} // namespace

int main() {
  theRemainderTellsItsCountSizeShareAndNewestTime();
  oneFileIsSaidInTheSingular();
  aCountOfThousandsIsGrouped();
  aTimeThatIsNotKnownIsNotSaid();
  aNamedFileIsUnchanged();
  theIrisTableNamesTheRemainder();
  theIrisReadoutNamesTheRemainder();
  return 0;
}
