// What the parallel measure walk promises beyond the totals the old walk gave: which name owns a hard-linked file, a
// vanished folder, what an exact record is when the limit, a cancellation or a replaced folder ends the walk early,
// and an unreadable folder and other filesystems. Trees are generated in a private folder; the walk's progress
// callback is the one place a test can act while the walk holds a folder it has met and not yet opened.
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <print>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureOptions;
  using luciole::MeasureRecord;
  using luciole::MeasureTable;
  constexpr int kSkipExitCode = 77;

  void writeFile(const fs::path& path, std::size_t bytes) {
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  MeasureTable measure(const fs::path& root, const MeasureOptions& options = {}) {
    return luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
  }

  const MeasureRecord* child(const MeasureTable& table, std::uint32_t parent, const std::string& name) {
    const auto& record = table.records[parent];
    for (std::uint32_t i = 0; i < record.childCount; ++i) {
      if (table.records[record.firstChild + i].name == name) {
        return &table.records[record.firstChild + i];
      }
    }
    return nullptr;
  }

  // Parents precede children and each folder's children are contiguous and sorted by name.
  void checkShape(const MeasureTable& table) {
    TEST_CHECK(!table.records.empty() && table.records[0].parent == luciole::kNoMeasureRecord);
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto& record = table.records[i];
      TEST_CHECK(i == 0 || (record.parent < i && record.depth == table.records[record.parent].depth + 1));
      for (std::uint32_t c = 0; c < record.childCount; ++c) {
        TEST_CHECK(record.firstChild + c < table.records.size());
        TEST_CHECK(table.records[record.firstChild + c].parent == i);
        TEST_CHECK(c == 0 || table.records[record.firstChild + c - 1].name < table.records[record.firstChild + c].name);
      }
    }
  }

  // root/a/m and root/a/deep1/deep2/deep3/z and root/b/x name one file; root/c/e and root/c/f another. The names are
  // made in the order that would favor the wrong owner: the file is created under the path that sorts last.
  void ownerIsTheFirstPath(const fs::path& base) {
    const auto root = base / "owner";
    fs::create_directories(root / "a" / "deep1" / "deep2" / "deep3");
    fs::create_directories(root / "b");
    fs::create_directories(root / "c");
    writeFile(root / "b" / "x", 300);
    fs::create_hard_link(root / "b" / "x", root / "a" / "m");
    fs::create_hard_link(root / "b" / "x", root / "a" / "deep1" / "deep2" / "deep3" / "z");
    writeFile(root / "c" / "f", 200);
    fs::create_hard_link(root / "c" / "f", root / "c" / "e");
    for (int run = 0; run < 5; ++run) {
      const auto table = measure(root);
      checkShape(table);
      const auto& top = table.records[0];
      TEST_CHECK(top.totals.apparentBytes == 500 && top.totals.files == 2 && top.totals.items == 3);
      // "a" and "deep1" lead "b": the owner is below a/deep1, four levels down and under no record of its own.
      const auto* a = child(table, 0, "a");
      const auto* b = child(table, 0, "b");
      const auto* c = child(table, 0, "c");
      TEST_CHECK(a != nullptr && a->totals.apparentBytes == 300 && a->totals.files == 1 && a->totals.items == 2);
      TEST_CHECK(b != nullptr && b->totals.apparentBytes == 0 && b->totals.files == 0 && b->totals.items == 1);
      TEST_CHECK(a->files->size() == 1 && a->files->front().name == "m" && a->files->front().repeatedLink);
      TEST_CHECK(b->files->size() == 1 && b->files->front().repeatedLink && b->files->front().apparentBytes == 0);
      // In one folder the name that sorts first owns it.
      TEST_CHECK(c != nullptr && c->totals.apparentBytes == 200 && c->totals.files == 1);
      TEST_CHECK(c->files->size() == 2 && c->files->at(0).name == "e" && !c->files->at(0).repeatedLink);
      TEST_CHECK(c->files->at(0).apparentBytes == 200 && c->files->at(1).name == "f" && c->files->at(1).repeatedLink);
      TEST_CHECK(table.hardLinks->entries.size() == 2 && table.hardLinks->entries[0].inode != 0);
    }
  }

  // More than 4,096 entries so folders are shared among threads, with linked files spread over the folders: every
  // complete walk gives the same table.
  void sameTableEveryTime(const fs::path& base) {
    const auto root = base / "repeat";
    for (int d = 0; d < 40; ++d) {
      fs::create_directories(root / std::format("d{:02}", d) / "inner" / "more" / "most");
    }
    for (int i = 0; i < 1500; ++i) {
      const auto home = root / std::format("d{:02}", i % 40) / "inner" / "more" / "most" / std::format("f{:04}", i);
      writeFile(home, 5 + static_cast<std::size_t>(i % 50));
      fs::create_hard_link(home, root / std::format("d{:02}", (i * 7 + 3) % 40) / std::format("g{:04}", i));
      fs::create_hard_link(home, root / std::format("d{:02}", (i * 13 + 5) % 40) / "inner" / std::format("h{:04}", i));
    }
    for (int i = 0; i < 1500; ++i) {
      writeFile(root / std::format("d{:02}", i % 40) / "inner" / std::format("plain{:04}", i), 1);
    }
    const auto first = measure(root);
    TEST_CHECK(first.entries > 4096 && first.hardLinks->entries.size() == 1500);
    const auto expected = luciole::test::measureRecordsByPath(first);
    for (int run = 0; run < 10; ++run) {
      const auto again = measure(root);
      TEST_CHECK(luciole::test::measureRecordsByPath(again) == expected);
      TEST_CHECK(luciole::test::measureTableText(again) == luciole::test::measureTableText(first));
      TEST_CHECK(
          std::ranges::equal(again.hardLinks->entries, first.hardLinks->entries, [](const auto& a, const auto& b) {
            return a.inode == b.inode && a.apparentBytes == b.apparentBytes && a.direct == b.direct;
          })
      );
    }
  }

  // 100 folders of two files: the walk meets all of them before it enters one, so the first progress table, built after
  // the 64th entry, holds 64 folders met and not yet opened. `act` runs then, on one folder's path.
  fs::path folderPerBlock(const fs::path& base, const std::string& name) {
    const auto root = base / name;
    for (int i = 0; i < 100; ++i) {
      const auto folder = root / std::format("v{:03}", i);
      fs::create_directories(folder);
      writeFile(folder / "a", 10);
      writeFile(folder / "b", 20);
    }
    return root;
  }

  // The first name, in byte order, of the folders met and not yet entered in `partial`. The walk meets every folder of
  // a listing before it enters one, so these are all met folders of the root.
  std::optional<std::string> pendingFolder(const MeasureTable& partial) {
    std::optional<std::string> found;
    for (const auto& record : partial.records) {
      if (record.depth == 1 && record.flags.partial && record.totals.items == 0 && (!found || record.name < *found)) {
        found = record.name;
      }
    }
    return found;
  }

  template <typename Act> std::pair<MeasureTable, std::string> walkAndAct(const fs::path& root, const Act& act) {
    MeasureOptions options;
    options.progressInterval = std::chrono::milliseconds(0);
    std::string acted;
    auto table =
        luciole::measureSubtree(luciole::Location::fromPath(root.native()), options, [&](const MeasureTable& partial) {
          if (const auto name = pendingFolder(partial); name && acted.empty()) {
            acted = *name;
            act(root / *name);
          }
        });
    return {std::move(table), acted};
  }

  // A folder that vanishes between its listing and its opening is gone, not unreadable.
  void vanishedFolder(const fs::path& base) {
    const auto root = folderPerBlock(base, "gone");
    const auto [table, gone] = walkAndAct(root, [](const fs::path& folder) { fs::remove_all(folder); });
    TEST_CHECK(!gone.empty() && !fs::exists(root / gone));
    checkShape(table);
    TEST_CHECK(table.unreadable == 0 && !table.truncated && !table.partial && !table.error);
    TEST_CHECK(std::ranges::none_of(table.records, [](const MeasureRecord& r) { return r.flags.unreadable; }));
    TEST_CHECK(child(table, 0, gone) == nullptr && table.records.size() == 100);
    const auto& top = table.records[0];
    // The root's listing changed under the walk, so the engine counts one change and the root reads as a lower bound.
    TEST_CHECK(table.changed == 1 && top.flags.truncated && !top.flags.unreadable && !top.flags.partial);
    TEST_CHECK(top.childCount == 99);
    TEST_CHECK(top.totals.items == 99 && top.totals.files == 198 && top.totals.apparentBytes == 99 * 30);
    // The same tree walked again says the same, apart from the times the removal changed.
    const auto after = measure(root);
    TEST_CHECK(after.records[0].totals.allocatedBytes == top.totals.allocatedBytes);
    TEST_CHECK(after.records[0].totals.items == top.totals.items);
  }

  // A folder replaced between its stat and its open is skipped without a trace; only the walk's change count says so,
  // and then no record can claim to be exact.
  void replacedFolder(const fs::path& base) {
    const auto root = folderPerBlock(base, "replaced");
    const auto [table, replaced] = walkAndAct(root, [](const fs::path& folder) {
      fs::rename(folder, folder.native() + ".old");
      fs::create_directory(folder);
    });
    TEST_CHECK(!replaced.empty());
    TEST_CHECK(table.changed >= 1 && !table.partial && !table.truncated);
    TEST_CHECK(std::ranges::all_of(table.records, [](const MeasureRecord& r) {
      return r.flags.truncated && !r.flags.partial;
    }));
    const auto quiet = measure(base / "gone");
    TEST_CHECK(quiet.changed == 0 && !quiet.records[0].flags.truncated);
  }

  // 4 folders of 5 files of 10 bytes. The walk meets all four before it enters one, so at the limit the folder being
  // read is cut, the rest were met and never entered, and each says so.
  void limitedWalk(const fs::path& base) {
    const auto root = base / "limit";
    for (int folder = 0; folder < 4; ++folder) {
      fs::create_directories(root / std::format("d{}", folder));
      for (int file = 0; file < 5; ++file) {
        writeFile(root / std::format("d{}", folder) / std::format("f{}", file), 10);
      }
    }
    MeasureOptions options;
    options.entryBudget = 4 + 5; // the four folders, then one whole folder
    auto table = measure(root, options);
    checkShape(table);
    TEST_CHECK(table.truncated && !table.cancelled && table.entries == 9);
    const auto& top = table.records[0];
    TEST_CHECK(top.flags.truncated && !top.flags.partial && top.childCount == 4 && top.totals.items == 4);
    int whole = 0, notEntered = 0;
    for (std::uint32_t i = 0; i < top.childCount; ++i) {
      const auto& entry = table.records[top.firstChild + i];
      TEST_CHECK(!entry.flags.partial);
      if (entry.flags.notEntered) {
        ++notEntered;
        TEST_CHECK(entry.flags.truncated && entry.totals.apparentBytes == 0 && entry.stamp.inode == 0);
      } else {
        ++whole;
        TEST_CHECK(!entry.flags.truncated && entry.totals.apparentBytes == 50 && entry.totals.files == 5);
      }
    }
    TEST_CHECK(whole == 1 && notEntered == 3 && top.totals.apparentBytes == 50);
    options.entryBudget = 4 + 5 + 2; // the whole folder, then a folder read for two files
    table = measure(root, options);
    int cut = 0;
    for (std::uint32_t i = 0; i < 4; ++i) {
      const auto& entry = table.records[table.records[0].firstChild + i];
      if (entry.flags.truncated && !entry.flags.notEntered) {
        ++cut;
        TEST_CHECK(entry.totals.apparentBytes == 20 && entry.totals.items == 2);
      }
    }
    TEST_CHECK(cut == 1 && table.records[0].totals.apparentBytes == 70);
    options.entryBudget = 2'000'000;
    options.deadline = std::chrono::steady_clock::now();
    const auto late = measure(root, options);
    TEST_CHECK(late.truncated && late.records[0].flags.truncated && !late.records[0].flags.notEntered);
    TEST_CHECK(!measure(root).truncated);
  }

  // A cancelled walk leaves folders it had not finished partial, and never calls them cut.
  void cancelledWalk(const fs::path& base) {
    const auto root = folderPerBlock(base, "cancelled");
    MeasureOptions options;
    options.progressInterval = std::chrono::milliseconds(0);
    int calls = 0;
    const auto table =
        luciole::measureSubtree(luciole::Location::fromPath(root.native()), options, [&](const MeasureTable&) {
          ++calls;
          options.cancel.cancel();
        });
    TEST_CHECK(calls == 1 && table.cancelled && !table.truncated && table.entries < 300);
    TEST_CHECK(table.records[0].flags.partial && !table.records[0].flags.truncated);
    for (const auto& record : table.records) {
      TEST_CHECK(!record.flags.notEntered);
      TEST_CHECK(record.flags.partial != (record.totals.items == 2));
    }
  }

  // False when the case cannot run here.
  bool unreadableFolder(const fs::path& base) {
    if (::geteuid() == 0) {
      std::println("unreadable folder: skipped, mode 000 does not stop the superuser");
      return false;
    }
    const auto root = base / "locked-tree";
    fs::create_directories(root / "locked" / "inside");
    fs::create_directories(root / "open");
    writeFile(root / "open" / "five", 5);
    writeFile(root / "locked" / "secret", 40);
    fs::permissions(root / "locked", fs::perms::none);
    const auto table = measure(root);
    const auto rootOfLocked = measure(root / "locked");
    fs::permissions(root / "locked", fs::perms::owner_all);
    TEST_CHECK(!table.error && table.unreadable == 1 && !table.truncated);
    const auto* locked = child(table, 0, "locked");
    TEST_CHECK(locked != nullptr && locked->flags.unreadable && locked->flags.truncated && !locked->flags.partial);
    TEST_CHECK(locked->totals.items == 0 && locked->totals.files == 0);
    TEST_CHECK(table.records[0].flags.truncated && !child(table, 0, "open")->flags.truncated);
    TEST_CHECK(table.records[0].totals.apparentBytes == 5 && table.records[0].totals.items == 2);
    TEST_CHECK(rootOfLocked.error && rootOfLocked.records.empty());
    return true;
  }

  // /dev holds other filesystems (devpts, tmpfs) that are listed and never entered; nothing below them is read.
  void otherFilesystems() {
    MeasureOptions options;
    options.detailDepth = 1;
    const auto table = measure("/dev", options);
    TEST_CHECK(!table.error && table.otherFilesystems >= 1);
    TEST_CHECK(table.records[0].flags.truncated && !table.records[0].flags.partial);
    const auto other =
        std::ranges::find_if(table.records, [](const MeasureRecord& r) { return r.flags.otherFilesystem; });
    TEST_CHECK(other != table.records.end() && other->flags.truncated && !other->flags.partial);
    TEST_CHECK(other->totals.apparentBytes == 0 && other->totals.items == 0 && other->stamp.inode == 0);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-walk");
  const auto& base = folder.path();
  ownerIsTheFirstPath(base);
  sameTableEveryTime(base);
  vanishedFolder(base);
  replacedFolder(base);
  limitedWalk(base);
  cancelledWalk(base);
  otherFilesystems();
  return unreadableFolder(base) ? 0 : kSkipExitCode;
}
