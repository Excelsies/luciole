#include "test_check.h"
#include "workbench/entry_text.h"
#include "workbench/flame_scene.h"
#include "workbench/flow_topology.h"
#include "workbench/iris_facts.h"
#include "workbench/measure.h"
#include "workbench/nest_labels.h"
#include "workbench/scene_shapes.h"
#include "workbench/scene_style.h"
#include "workbench_fixture.h"
#include "workbench_iris_fixture.h"

#include <string>
#include <string_view>
#include <vector>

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

  // "r" of 1000 KiB: ids 0 r, 1 d (a folder of 800 KiB), 2 the folders remainder (200 KiB, `count` folders holding 120
  // files, newest `modified`).
  Tree folderWithFolderRemainder(double count, double modified) {
    return luciole::test::workbenchTree(
        {{.parent = -1, .name = "r", .folder = true, .bytes = 1000 * kKiB, .items = 1 + count, .files = 123},
         {.parent = 0, .name = "d", .folder = true, .bytes = 800 * kKiB, .items = 3, .files = 3, .modified = 100},
         {.parent = 0,
          .name = "",
          .folder = true,
          .bytes = 200 * kKiB,
          .items = count,
          .files = 120,
          .modified = modified}},
        3700
    );
  }

  void theFolderRemainderTellsItsCountSizeShareFilesAndNewestTime() {
    const auto tree = folderWithFolderRemainder(37, 100);
    const auto settings = sharesBySize();
    TEST_CHECK(
        entryText(entryFacts(tree, 2, &settings))
        == "37 more folders\n200.0\u00A0KiB  \u00B7  20%  \u00B7  120 files  \u00B7  newest modified 1 h ago"
    );
  }

  void oneFolderIsSaidInTheSingularAndThousandsAreGrouped() {
    TEST_CHECK(entryFacts(folderWithFolderRemainder(1, 100), 2).name == "1 more folder");
    TEST_CHECK(entryFacts(folderWithFolderRemainder(12345, 100), 2).name == "12,345 more folders");
  }

  void aFolderRemainderWithoutATimeSaysNone() {
    const auto facts = entryFacts(folderWithFolderRemainder(37, 0), 2);
    TEST_CHECK(facts.modified.empty());
  }

  void aFolderRemainderKeepsItsSentences() {
    auto tree = folderWithFolderRemainder(37, 100);
    tree.nodes[2].lowerBound = true;
    tree.nodes[2].otherFilesystemBelow = true;
    const auto text = entryText(entryFacts(tree, 2));
    TEST_CHECK(text.starts_with("37 more folders\nat least 200.0\u00A0KiB"));
    TEST_CHECK(text.ends_with(" These entries include another filesystem, which is not counted."));
  }

  void aNamedFolderIsUnchanged() {
    const auto tree = folderWithFolderRemainder(37, 100);
    TEST_CHECK(
        entryText(entryFacts(tree, 1))
        == "d\n800.0\u00A0KiB  \u00B7  3 items  \u00B7  3 files  \u00B7  modified 1 h ago"
    );
  }

  void theIrisTableAndReadoutNameTheFolderRemainder() {
    const auto tree = folderWithFolderRemainder(37, 100);
    const auto scene = buildScene(tree, hostInput(340, 534, true)).value();
    const ShapeId id{.node = 2, .role = shapeRole(SceneRole::Piece)};
    const auto tip = shapeTip(tree, scene, id);
    TEST_CHECK(tip.rows.size() == 3 && tip.rows[0].value == "37 more folders");
    ShapeMarks marks;
    marks.hovered = id;
    const auto line = readoutLine(tree, scene, marks, CursorStop::Marks);
    TEST_CHECK(line.text == "37 more folders");
  }

  // Where a picture draws a name, the piece reads as what it holds, in the picture's own fit.
  void everyPictureDrawsTheNameOfAFilesRemainder() {
    const auto tree = folderWithRemainder(37, 100);
    TEST_CHECK(scene_style::nodeName(tree, 2) == "37 more files" && scene_style::nodeName(tree, 1) == "big.bin");
    const auto tile = nestTileLabel(tree, LayoutSettings{}, 2, {.x = 0, .y = 0, .w = 220, .h = 100});
    TEST_CHECK(tile.has_value() && tile->name == "37 more files");
    for (const auto& scene :
         {buildScene(tree, hostInput(340, 534, true)).value(), buildScene(tree, fullInput()).value()}) {
      std::size_t named = 0;
      for (const auto* rows : {&scene.rows.right, &scene.rows.left}) {
        for (const auto& row : *rows) {
          if (scene.main.sectors[row.sector].node == 2) {
            TEST_CHECK(row.name == "37 more files");
            ++named;
          }
        }
      }
      TEST_CHECK(named == 1);
    }
  }

  void everyPictureDrawsTheNameOfAFoldersRemainder() {
    const auto tree = folderWithFolderRemainder(12, 100);
    TEST_CHECK(scene_style::nodeName(tree, 2) == "12 more folders" && scene_style::nodeName(tree, 1) == "d");
    const auto tile = nestTileLabel(tree, LayoutSettings{}, 2, {.x = 0, .y = 0, .w = 220, .h = 100});
    TEST_CHECK(tile.has_value() && tile->name == "12 more folders");
    const auto flow = buildFlowTopology(tree, 0, LayoutSettings{});
    const auto record = flowRecordFor(tree, flow, 2);
    TEST_CHECK(record.has_value() && flowRecordName(tree, flow, *record) == "12 more folders");
  }

  // The Flow keeps "/" for a top folder that has no name.
  void aTopFolderWithoutANameIsTheRoot() {
    const auto tree = luciole::test::workbenchTree(
        {{.parent = -1, .name = "", .folder = true, .bytes = 800 * kKiB, .items = 1, .files = 1},
         {.parent = 0, .name = "d", .folder = true, .bytes = 800 * kKiB, .items = 1, .files = 1}},
        3700
    );
    const auto flow = buildFlowTopology(tree, 0, LayoutSettings{});
    TEST_CHECK(!flow.records.empty() && flowRecordName(tree, flow, 0) == "/");
  }

  // The count of the folders is in the name; the tile's second line and the Flame bar do not say it again.
  void aFolderRemainderIsNotCountedTwice() {
    const auto tree = folderWithFolderRemainder(12, 100);
    const auto tile = nestTileLabel(tree, LayoutSettings{}, 2, {.x = 0, .y = 0, .w = 220, .h = 100});
    const auto named = nestTileLabel(tree, LayoutSettings{}, 1, {.x = 0, .y = 0, .w = 220, .h = 100});
    TEST_CHECK(tile.has_value() && tile->detail == "200.0\u00A0KiB");
    TEST_CHECK(named.has_value() && named->detail == "800.0\u00A0KiB  \u00B7  3 items");
    // A bar is the current folder or an ancestor, never a remainder: the scene is given one to reach the bar's text.
    LabelFont font;
    font.ascii.fill(6);
    font.other = 6;
    const FlameFonts fonts{.firstAhead = font, .ahead = font, .ancestor = font, .value = font};
    auto scene = flameScene(tree, {}, 980, 120, fonts);
    for (auto& row : scene.rows) {
      for (auto& item : row.items) {
        item.bar = item.bar || item.node == 2;
      }
    }
    const auto shapes = flameShapes(tree, {}, scene, {}, {});
    std::size_t shown = 0;
    std::size_t counted = 0;
    for (const auto& label : shapes.labels) {
      shown += label.node == 2 && label.text == "200.0\u00A0KiB" ? 1 : 0;
      counted += label.text.contains("items") ? 1 : 0;
      TEST_CHECK(!(label.node == 2 && label.text.contains("items")));
    }
    TEST_CHECK(shown == 1 && counted == 1); // the current folder's bar still counts its items
  }

  // The shares of the pieces never sum past the whole.
  void aMergedShareStaysWithinTheWhole() {
    const auto tree = folderWithRemainder(37, 100);
    const auto settings = sharesBySize();
    const std::vector<NodeId> twice{1, 1};
    TEST_CHECK(mergedText(tree, twice, &settings).contains("\u00B7  100%"));
  }

  // One entry is told as itself: "1 more entries" is never said.
  void aMergedPieceOfOneEntryIsThatEntry() {
    const auto tree = folderWithRemainder(37, 100);
    const std::vector<NodeId> one{1};
    TEST_CHECK(mergedText(tree, one) == "big.bin\n800.0\u00A0KiB  \u00B7  BIN  \u00B7  modified 1 h ago");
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
  theFolderRemainderTellsItsCountSizeShareFilesAndNewestTime();
  oneFolderIsSaidInTheSingularAndThousandsAreGrouped();
  aFolderRemainderWithoutATimeSaysNone();
  aFolderRemainderKeepsItsSentences();
  aNamedFolderIsUnchanged();
  theIrisTableAndReadoutNameTheFolderRemainder();
  everyPictureDrawsTheNameOfAFilesRemainder();
  everyPictureDrawsTheNameOfAFoldersRemainder();
  aTopFolderWithoutANameIsTheRoot();
  aFolderRemainderIsNotCountedTwice();
  aMergedShareStaysWithinTheWhole();
  aMergedPieceOfOneEntryIsThatEntry();
  return 0;
}
