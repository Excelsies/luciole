#include "browser/measured_tree.h"
#include "browser/workbench_snapshot.h"
#include "test_check.h"
#include "workbench_fixture.h"

#include <memory>
#include <optional>

// Folders that share hard-linked files with a name outside them: grafting a refreshed child moves the shared sums of
// the folder with the others, and a snapshot that differs only in a shared sum is published.
namespace {
  using luciole::MeasuredTree;
  using luciole::test::WorkbenchRow;
  using luciole::test::workbenchTree;

  std::shared_ptr<const MeasuredTree> measured(const std::vector<WorkbenchRow>& rows) {
    return std::make_shared<const MeasuredTree>(
        MeasuredTree{.tree = workbenchTree(rows, 0), .remainders = {}, .folded = nullptr}
    );
  }

  // r holds a and b; r shares 300 bytes in 3 files with a name above it, a shares 100 in 2 files.
  std::shared_ptr<const MeasuredTree> parent(double sharedByB = 0) {
    return measured(
        {{.parent = -1,
          .name = "r",
          .folder = true,
          .bytes = 1000,
          .items = 2,
          .files = 10,
          .sharedBytes = 300,
          .sharedFiles = 3},
         {.parent = 0,
          .name = "a",
          .folder = true,
          .bytes = 400,
          .items = 2,
          .files = 5,
          .sharedBytes = 100,
          .sharedFiles = 2},
         {.parent = 0, .name = "b", .folder = true, .bytes = 600, .items = 2, .files = 5, .sharedBytes = sharedByB}}
    );
  }

  luciole::WorkbenchDraft draftOf(std::shared_ptr<const MeasuredTree> tree) {
    return {
        .location = luciole::Location::fromPath("/r"),
        .ancestors = {},
        .measured = std::move(tree),
        .refreshed = {},
        .visits = nullptr,
        .settings = {},
        .error = std::nullopt,
        .carry = false
    };
  }

  // a measured again: 450 bytes in 6 files, 120 of them in 4 files owned elsewhere. The root moves by the difference in
  // each of its four sums.
  void graftingMovesTheSharedSums() {
    auto draft = draftOf(parent());
    draft.refreshed.push_back(
        {.name = "a",
         .measured = measured(
             {{.parent = -1,
               .name = "x",
               .folder = true,
               .bytes = 450,
               .items = 3,
               .files = 6,
               .sharedBytes = 120,
               .sharedFiles = 4}}
         ),
         .error = std::nullopt,
         .from = nullptr}
    );
    const auto snapshot = luciole::finishSnapshot(draft, nullptr);
    TEST_CHECK(snapshot != nullptr);
    const auto& root = snapshot->tree.nodes[snapshot->tree.root];
    TEST_CHECK(root.bytes == 1050 && root.files == 11);
    TEST_CHECK(root.sharedBytes == 320 && root.sharedFiles == 5);
  }

  // Two trees that differ in the shared bytes of one folder only are two snapshots.
  void aChangeOfSharedBytesIsPublished() {
    const auto first = luciole::finishSnapshot(draftOf(parent()), nullptr);
    TEST_CHECK(first != nullptr && luciole::finishSnapshot(draftOf(parent()), first) == nullptr);
    const auto next = luciole::finishSnapshot(draftOf(parent(50)), first);
    TEST_CHECK(next != nullptr && next->serial == 2);
  }
} // namespace

int main() {
  graftingMovesTheSharedSums();
  aChangeOfSharedBytesIsPublished();
  return 0;
}
