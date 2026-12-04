#include "test_check.h"
#include "workbench/entry_text.h"
#include "workbench/measure.h"
#include "workbench_fixture.h"

#include <string>
#include <vector>

// The percentage beside an entry is the value it shows over the total its folder shows, whatever the Emphasis.
namespace {
  using namespace luciole::workbench;
  using luciole::test::WorkbenchRow;

  constexpr double kMiB = 1048576.0;

  // Ids: 0 r, 1 a.bin 100 MiB, 2 b.bin 25 MiB, 3 c.bin 1 MiB, 4 the files remainder of 0.6 MiB (37 files).
  Tree folder(bool lowerBound = false) {
    auto tree = luciole::test::workbenchTree(
        {{.parent = -1, .name = "r", .folder = true, .bytes = 126.6 * kMiB, .items = 40, .files = 40},
         {.parent = 0, .name = "a.bin", .bytes = 100 * kMiB},
         {.parent = 0, .name = "b.bin", .bytes = 25 * kMiB},
         {.parent = 0, .name = "c.bin", .bytes = 1 * kMiB},
         {.parent = 0, .name = "", .bytes = 0.6 * kMiB, .items = 37, .files = 37}},
        7200
    );
    tree.nodes[3].lowerBound = lowerBound;
    return tree;
  }

  std::string secondLine(const std::string& text) {
    const auto start = text.find('\n');
    return start == std::string::npos ? std::string{} : text.substr(start + 1);
  }

  void sizeOverTotalWhateverTheEmphasis() {
    const auto tree = folder();
    for (const double emphasis : {0.0, 0.5, 1.0}) {
      LayoutSettings settings;
      settings.emphasis = emphasis;
      TEST_CHECK(secondLine(entryText(entryFacts(tree, 1, &settings))).contains("100.0\u00A0MiB  ·  79%"));
      TEST_CHECK(secondLine(entryText(entryFacts(tree, 2, &settings))).contains("25.0\u00A0MiB  ·  20%"));
      TEST_CHECK(secondLine(entryText(entryFacts(tree, 3, &settings))).contains("1.0\u00A0MiB  ·  0.8%"));
      TEST_CHECK(secondLine(entryText(entryFacts(tree, 4, &settings))).contains("614.4\u00A0KiB  ·  0.5%"));
    }
  }

  // The summed size the piece shows over the folder's total, not the sum of the members' percentages.
  void aMergedPieceShowsItsSummedSizeOverTotal() {
    const auto tree = folder();
    LayoutSettings settings;
    const std::vector<NodeId> merged{3, 4};
    TEST_CHECK(mergedText(tree, merged, &settings) == "2 more entries\n1.6\u00A0MiB  ·  1.3%");
  }

  void aLowerBoundIsAbout() {
    const auto tree = folder(true);
    LayoutSettings settings;
    TEST_CHECK(secondLine(entryText(entryFacts(tree, 1, &settings))).contains("about 79%"));
    TEST_CHECK(secondLine(entryText(entryFacts(tree, 3, &settings))).contains("1.0\u00A0MiB  ·  about 0.8%"));
  }

  // Two folders that each count a hard-linked file: their shown sizes, and so their percentages, add up to more than
  // their parent.
  void sharedFilesCanAddUpToMoreThanTheWhole() {
    const auto tree = luciole::test::workbenchTree(
        {{.parent = -1, .name = "r", .folder = true, .bytes = 150 * kMiB, .items = 2, .files = 3},
         {.parent = 0,
          .name = "x",
          .folder = true,
          .bytes = 100 * kMiB,
          .items = 1,
          .files = 2,
          .sharedBytes = 50 * kMiB},
         {.parent = 0, .name = "y", .folder = true, .bytes = 100 * kMiB, .items = 1, .files = 2}},
        7200
    );
    LayoutSettings settings;
    TEST_CHECK(entryFacts(tree, 1, &settings).share == "67%" && entryFacts(tree, 2, &settings).share == "67%");
  }

  void noPercentageWhereATotalHasNoMeaning() {
    auto tree = folder();
    tree.nodes[0].visits = 2; // the open folder opened twice, a file in it ten times
    tree.nodes[1].visits = 10;
    // Visits are counted per folder and not summed up the tree, so a child can have more than its parent.
    for (const auto measure :
         {luciole::WorkbenchMeasure::Modified, luciole::WorkbenchMeasure::Equal, luciole::WorkbenchMeasure::Visits}) {
      LayoutSettings settings;
      settings.sizeBy = measure;
      TEST_CHECK(entryFacts(tree, 1, &settings).share.empty());
      const std::vector<NodeId> merged{3, 4};
      TEST_CHECK(!mergedText(tree, merged, &settings).contains("%"));
    }
  }

  // A folder still measuring with a total above zero: the percentage is told as "about".
  void aMeasuringFolderGivesAnAboutPercentage() {
    auto tree = folder();
    tree.nodes[0].partial = true;
    LayoutSettings settings;
    TEST_CHECK(entryFacts(tree, 1, &settings).share == "about 79%");
    TEST_CHECK(secondLine(entryText(entryFacts(tree, 2, &settings))).contains("25.0\u00A0MiB  ·  about 20%"));
  }

  // The remainder of 37 files and the folder-less rest: the line shows the summed bytes, then the count of the
  // chosen measure, then its share, as a single folder shows its size, counts and share.
  void aMergedPieceUnderACountShowsTheCount() {
    const auto tree = folder();
    LayoutSettings settings;
    settings.sizeBy = luciole::WorkbenchMeasure::Files;
    const std::vector<NodeId> merged{3, 4};
    TEST_CHECK(mergedText(tree, merged, &settings) == "2 more entries\n1.6\u00A0MiB  ·  37 files  ·  92%");
  }

  // Folders still being measured tell it once on the line of a merged piece, whatever Size by says.
  void aMergedPieceTellsTheStateOnce() {
    auto tree = luciole::test::workbenchTree(
        {{.parent = -1, .name = "r", .folder = true, .items = 2},
         {.parent = 0, .name = "x", .folder = true},
         {.parent = 0, .name = "y", .folder = true}},
        7200
    );
    tree.nodes[0].partial = true;
    tree.nodes[1].partial = true;
    tree.nodes[2].partial = true;
    const auto state = measureLabel(tree, 1, luciole::WorkbenchMeasure::Bytes);
    const std::vector<NodeId> merged{1, 2};
    for (const auto measure :
         {luciole::WorkbenchMeasure::Bytes, luciole::WorkbenchMeasure::Files, luciole::WorkbenchMeasure::Items}) {
      LayoutSettings settings;
      settings.sizeBy = measure;
      TEST_CHECK(mergedText(tree, merged, &settings) == "2 more entries\n" + state);
    }
  }

  void filesAndItemsUseTheirCounts() {
    const auto tree = folder();
    LayoutSettings settings;
    settings.sizeBy = luciole::WorkbenchMeasure::Files;
    TEST_CHECK(entryFacts(tree, 4, &settings).share == "92%"); // 37 of 40 files
    TEST_CHECK(entryFacts(tree, 1, &settings).share.empty());  // a file shows no count
  }

  // A folder's items are its direct entries, not summed up the tree, so a folder can hold more than its parent.
  void noPercentageUnderItems() {
    auto tree = luciole::test::workbenchTree(
        {{.parent = -1, .name = "r", .folder = true, .bytes = 30 * kMiB, .items = 3, .files = 16},
         {.parent = 0, .name = "a", .folder = true, .bytes = 25 * kMiB, .items = 15, .files = 15},
         {.parent = 0, .name = "b", .folder = true, .bytes = 4 * kMiB, .items = 9, .files = 9},
         {.parent = 0, .name = "c", .folder = true, .bytes = 1 * kMiB, .items = 4, .files = 4}},
        7200
    );
    LayoutSettings settings;
    settings.sizeBy = luciole::WorkbenchMeasure::Items;
    TEST_CHECK(entryFacts(tree, 1, &settings).share.empty());
    TEST_CHECK(!secondLine(entryText(entryFacts(tree, 1, &settings))).contains("%"));
    const std::vector<NodeId> merged{2, 3};
    const auto text = mergedText(tree, merged, &settings);
    TEST_CHECK(!text.contains("%") && text.contains("13 items") && text.contains("5.0\u00A0MiB"));
  }

  void noPercentageForAZeroTotal() {
    const auto tree = luciole::test::workbenchTree(
        {{.parent = -1, .name = "r", .folder = true, .items = 1}, {.parent = 0, .name = "e", .folder = true}}, 7200
    );
    LayoutSettings settings;
    TEST_CHECK(entryFacts(tree, 1, &settings).share.empty());
  }
} // namespace

int main() {
  sizeOverTotalWhateverTheEmphasis();
  aMergedPieceShowsItsSummedSizeOverTotal();
  aLowerBoundIsAbout();
  sharedFilesCanAddUpToMoreThanTheWhole();
  noPercentageWhereATotalHasNoMeaning();
  aMeasuringFolderGivesAnAboutPercentage();
  aMergedPieceUnderACountShowsTheCount();
  aMergedPieceTellsTheStateOnce();
  filesAndItemsUseTheirCounts();
  noPercentageUnderItems();
  noPercentageForAZeroTotal();
  return 0;
}
