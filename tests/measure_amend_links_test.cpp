#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "measure_walk_held_support.h"
#include "temp_folder.h"
#include "test_check.h"

#include <cstdint>
#include <filesystem>
#include <format>
#include <set>
#include <string>
#include <sys/stat.h>
#include <vector>

// A table amended until no folder is left never entered keeps the files with several names it counted: used later as
// the amendment of a folder in a cut table that counted one of those files already, it must not count it twice.
namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureTable;
  using luciole::test::held::child;
  using luciole::test::held::put;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-amend-links") {}
  };

  struct Count {
    std::uint64_t bytes = 0;
    std::uint64_t files = 0;
  };

  // `du`-style count by lstat of everything below `root`, a file once.
  Count countOf(const fs::path& root) {
    Count count;
    std::set<std::uint64_t> seen;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
      struct stat info{};
      TEST_CHECK(::lstat(entry.path().c_str(), &info) == 0);
      if (S_ISDIR(info.st_mode) || !seen.insert(info.st_ino).second) {
        continue;
      }
      count.bytes += static_cast<std::uint64_t>(info.st_size);
      ++count.files;
    }
    return count;
  }

  // `top` has one folder of its own files and a link, `deep` folders of files, one of them holding a name of the file
  // linked with `top`. `topFirst` makes the folders in the other order.
  fs::path build(const fs::path& base, const std::string& name, bool topFirst) {
    const auto root = base / name;
    const auto makeTop = [&] {
      for (int i = 0; i < 6; ++i) {
        put(root / "top" / std::format("t{}", i), static_cast<std::size_t>(20 + i));
      }
      put(root / "top" / "shared", 500);
    };
    const auto makeDeep = [&] {
      for (int c = 0; c < 4; ++c) {
        for (int i = 0; i < 6; ++i) {
          put(root / "deep" / std::format("c{}", c) / std::format("d{}", i), static_cast<std::size_t>(30 + i + c));
        }
      }
      put(root / "deep" / "c0" / "sub" / "x", 9);
    };
    if (topFirst) {
      makeTop();
      makeDeep();
    } else {
      makeDeep();
      makeTop();
    }
    fs::create_hard_link(root / "top" / "shared", root / "deep" / "c1" / "shared");
    return root;
  }

  std::vector<luciole::MeasureAmendment> heldAlone(const fs::path& root, const MeasureTable& table) {
    std::vector<luciole::MeasureAmendment> amendments;
    const auto& top = table.records[0];
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      if (table.records[c].flags.notEntered) {
        const auto name = table.records[c].name;
        amendments.push_back(
            luciole::test::amendment(
                name, luciole::measureSubtree(luciole::Location::fromPath((root / name).native()), {})
            )
        );
      }
    }
    return amendments;
  }

  // The table of `deep` cut inside it with the folder holding the shared name not entered, amended until nothing is
  // left never entered; null when no budget gives that.
  std::shared_ptr<const MeasureTable> amendedToCompletion(const fs::path& root) {
    const auto deep = root / "deep";
    for (std::uint64_t budget = 3; budget < 80; ++budget) {
      luciole::MeasureOptions options;
      options.entryBudget = budget;
      const auto table = luciole::measureSubtree(luciole::Location::fromPath(deep.native()), options);
      const auto* held = child(table, "c1");
      if (table.error || held == nullptr || !held->flags.notEntered) {
        continue;
      }
      const auto amended = luciole::amendedTable(table, heldAlone(deep, table));
      TEST_CHECK(amended != nullptr);
      const auto whole = countOf(deep);
      const auto& top = amended->records[0];
      if (top.flags.truncated) {
        continue; // the walk ended inside another folder, which no amendment finishes
      }
      TEST_CHECK(top.totals.apparentBytes == whole.bytes && top.totals.files == whole.files);
      const auto& records = amended->records;
      for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
        TEST_CHECK(!records[c].flags.notEntered);
      }
      return amended;
    }
    return nullptr;
  }

  // The table of the root cut with `top` finished and `deep` never entered; null when no budget gives that.
  std::shared_ptr<const MeasureTable> cutRoot(const fs::path& root) {
    for (std::uint64_t budget = 3; budget < 120; ++budget) {
      luciole::MeasureOptions options;
      options.entryBudget = budget;
      auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
      const auto* deep = child(table, "deep");
      const auto* top = child(table, "top");
      if (!table.error && deep != nullptr && top != nullptr && deep->flags.notEntered && !top->flags.notEntered) {
        return std::make_shared<const MeasureTable>(std::move(table));
      }
    }
    return nullptr;
  }

  // Returns whether the case was reached.
  bool usedAsAmendment(const fs::path& root) {
    const auto finished = amendedToCompletion(root);
    const auto cut = cutRoot(root);
    if (!finished || !cut) {
      return false;
    }
    const auto amended = luciole::amendedTable(*cut, std::vector{luciole::test::amendment("deep", *finished)});
    TEST_CHECK(amended != nullptr);
    const auto whole = countOf(root);
    const auto& top = amended->records[0];
    TEST_CHECK(top.totals.apparentBytes == whole.bytes && top.totals.files == whole.files);
    TEST_CHECK(top.owned.apparentBytes == whole.bytes && top.owned.files == whole.files);
    TEST_CHECK(!top.flags.truncated);
    return true;
  }
} // namespace

int main() {
  const Scratch scratch;
  bool reached = false;
  reached = usedAsAmendment(build(scratch.path(), "topfirst", true)) || reached;
  reached = usedAsAmendment(build(scratch.path(), "deepfirst", false)) || reached;
  TEST_CHECK(reached); // some order of the walk gave the cut table and the finished one
  return 0;
}
