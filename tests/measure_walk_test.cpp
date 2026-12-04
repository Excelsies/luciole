// What the measure walk says about a tree, beside the totals: which name owns a hard-linked file and what each folder
// counts of it, partial tables, a folder that vanished or was replaced, what an exact record is when the limit, a
// cancellation or a replaced folder ends the walk early, an unreadable folder and other filesystems. Trees are
// generated in a private folder; the walk's progress callback is the one place a test can act while the walk holds a
// folder it has met and not yet opened.
#include "fs/subtree_measure_walk.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <print>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureOptions;
  using luciole::MeasureRecord;
  using luciole::MeasureTable;
  constexpr int kSkipExitCode = 77;
  // The kernel stamps a change with a clock that lags the real one by less than a jiffy, 10 ms at the slowest setting.
  constexpr std::int64_t kClockLagNs = 10'000'000;
  // At most this many 1 ms waits for the real clock to move kClockLagNs twice past a folder's newest time.
  constexpr int kMostSettleSteps = 200;

  void writeFile(const fs::path& path, std::size_t bytes) {
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  std::int64_t nanoseconds(const timespec& time) { return (time.tv_sec * 1'000'000'000LL) + time.tv_nsec; }

  // The walk sees that a folder changed only when its stamp differs from the one the walk read first, and a change made
  // within the clock's lag of the folder's last one can leave the stamp as it was. Waits until the real clock is two
  // lags past the folder's newest time, so a change made now is stamped later than that time. Fails when that takes
  // more than kMostSettleSteps milliseconds.
  void settle(const fs::path& folder) {
    for (int step = 0; step < kMostSettleSteps; ++step) {
      struct stat info{};
      TEST_CHECK(::stat(folder.c_str(), &info) == 0);
      timespec now{};
      TEST_CHECK(::clock_gettime(CLOCK_REALTIME, &now) == 0);
      if (nanoseconds(now) >= std::max(nanoseconds(info.st_mtim), nanoseconds(info.st_ctim)) + (2 * kClockLagNs)) {
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(false);
  }

  // A change made right after settle() always leaves the folder's modification and change times different, whatever
  // the filesystem's clock, so the checks of the walk's change count below do not depend on its granularity.
  void settledChangeShowsInTimes(const fs::path& base) {
    const auto root = base / "settled";
    fs::create_directories(root);
    for (int round = 0; round < 50; ++round) {
      fs::create_directory(root / "probe");
      settle(root);
      struct stat before{};
      TEST_CHECK(::stat(root.c_str(), &before) == 0);
      fs::remove(root / "probe");
      struct stat after{};
      TEST_CHECK(::stat(root.c_str(), &after) == 0);
      TEST_CHECK(nanoseconds(after.st_mtim) != nanoseconds(before.st_mtim));
      TEST_CHECK(nanoseconds(after.st_ctim) != nanoseconds(before.st_ctim));
    }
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
  // made in the order that would favor the wrong owner: the file is created under the path that sorts last. The
  // record with the lowest number owns a file, so "a" owns the first, through its own name "m" and not the one below
  // it.
  void ownerIsTheLowestRecord(const fs::path& base) {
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
      TEST_CHECK(top.owned.apparentBytes == 500 && top.owned.files == 2);
      const auto* a = child(table, 0, "a");
      const auto* b = child(table, 0, "b");
      const auto* c = child(table, 0, "c");
      // "a" and "b" each count the file, as du does; only "a" owns it.
      TEST_CHECK(a != nullptr && a->totals.apparentBytes == 300 && a->totals.files == 1 && a->totals.items == 2);
      TEST_CHECK(a->owned.apparentBytes == 300 && a->owned.files == 1);
      TEST_CHECK(b != nullptr && b->totals.apparentBytes == 300 && b->totals.files == 1 && b->totals.items == 1);
      TEST_CHECK(b->owned.apparentBytes == 0 && b->owned.files == 0);
      TEST_CHECK(a->files->size() == 1 && a->files->front().name == "m" && !a->files->front().repeatedLink);
      TEST_CHECK(a->files->front().apparentBytes == 300);
      TEST_CHECK(b->files->size() == 1 && b->files->front().repeatedLink && b->files->front().apparentBytes == 0);
      // In one folder the name that sorts first owns it.
      TEST_CHECK(c != nullptr && c->totals.apparentBytes == 200 && c->totals.files == 1);
      TEST_CHECK(c->owned.apparentBytes == 200 && c->owned.files == 1);
      TEST_CHECK(c->files->size() == 2 && c->files->at(0).name == "e" && !c->files->at(0).repeatedLink);
      TEST_CHECK(c->files->at(0).apparentBytes == 200 && c->files->at(1).name == "f" && c->files->at(1).repeatedLink);
      TEST_CHECK(table.hardLinks->entries.size() == 2 && table.hardLinks->entries[0].inode != 0);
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
    options.progressPace = 0;
    std::string acted;
    settle(root); // the root's baseline is its stamp when the walk starts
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
    TEST_CHECK(top.childCount == 99 && top.kinds.folders == 99); // the vanished folder is not counted
    TEST_CHECK(top.totals.items == 99 && top.totals.files == 198 && top.totals.apparentBytes == 99 * 30);
    // The same tree walked again says the same, apart from the times the removal changed.
    const auto after = measure(root);
    TEST_CHECK(after.records[0].totals.allocatedBytes == top.totals.allocatedBytes);
    TEST_CHECK(after.records[0].totals.items == top.totals.items);
  }

  // Folders below the detail depth have no record to show them pending, but the walk meets every folder of a listing
  // before it enters one: the first progress table, built after the 64th entry of the one folder that holds 100, finds
  // them all met and not opened. Taking them all away then leaves the folders that were met as gone, not counted.
  void vanishedBelowTheDetailDepth(const fs::path& base) {
    const auto root = base / "gone-deep";
    for (int i = 0; i < 100; ++i) {
      fs::create_directories(root / "d" / std::format("v{:03}", i));
      writeFile(root / "d" / std::format("v{:03}", i) / "a", 10);
    }
    MeasureOptions options;
    options.detailDepth = 1;
    options.progressInterval = std::chrono::milliseconds(0);
    options.progressPace = 0;
    settle(root / "d");
    bool acted = false;
    const auto table =
        luciole::measureSubtree(luciole::Location::fromPath(root.native()), options, [&](const MeasureTable&) {
          if (!acted) {
            acted = true;
            for (int i = 0; i < 100; ++i) {
              fs::remove_all(root / "d" / std::format("v{:03}", i));
            }
          }
        });
    TEST_CHECK(acted && !table.error && !table.partial && table.unreadable == 0);
    const auto* inner = child(table, 0, "d");
    TEST_CHECK(inner != nullptr && table.records.size() == 2);
    TEST_CHECK(inner->kinds.folders == 0 && table.records[0].kinds.folders == 1);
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
    // The replacement opens as another folder, and the root's listing changed: two changes.
    TEST_CHECK(table.changed == 2 && !table.partial && !table.truncated);
    TEST_CHECK(std::ranges::all_of(table.records, [](const MeasureRecord& r) {
      return r.flags.truncated && !r.flags.partial;
    }));
    const auto quiet = measure(base / "gone");
    TEST_CHECK(quiet.changed == 0 && !quiet.records[0].flags.truncated);
  }

  // A folder replaced by a file or by a symlink between its listing and its opening is not there either: gone, not
  // unreadable.
  void replacedByNonFolder(const fs::path& base) {
    for (const bool symlink : {false, true}) {
      const auto root = folderPerBlock(base, symlink ? "to-symlink" : "to-file");
      const auto [table, replaced] = walkAndAct(root, [&](const fs::path& folder) {
        fs::remove_all(folder);
        if (symlink) {
          fs::create_symlink(".", folder);
        } else {
          writeFile(folder, 3);
        }
      });
      TEST_CHECK(!replaced.empty());
      checkShape(table);
      TEST_CHECK(!table.error);
      TEST_CHECK(table.unreadable == 0);
      TEST_CHECK(!table.partial);
      TEST_CHECK(std::ranges::none_of(table.records, [](const MeasureRecord& r) { return r.flags.unreadable; }));
      TEST_CHECK(child(table, 0, replaced) == nullptr && table.records.size() == 100);
      const auto& top = table.records[0];
      // The folder is not opened, so only the root's changed listing is counted.
      TEST_CHECK(table.changed == 1 && top.flags.truncated && top.childCount == 99);
      TEST_CHECK(top.kinds.folders == 99);
      TEST_CHECK(!top.flags.unreadable && !top.flags.partial);
      TEST_CHECK(top.totals.items == 99 && top.totals.files == 198 && top.totals.apparentBytes == 99 * 30);
    }
  }

  // v000 holds a second name of v001's file "a", v010 of v011's, and so on. A table handed out while the walk runs
  // leaves linked names out, so every folder with one below it is partial even after its listing is done; the final
  // table counts them and is partial nowhere.
  void linkedNamesMakeRecordsPartial(const fs::path& base) {
    const auto root = folderPerBlock(base, "linked-partial");
    std::vector<std::string> linked;
    for (int i = 0; i < 100; i += 10) {
      fs::create_hard_link(root / std::format("v{:03}", i + 1) / "a", root / std::format("v{:03}", i) / "l");
      linked.push_back(std::format("v{:03}", i));
      linked.push_back(std::format("v{:03}", i + 1));
    }
    MeasureOptions options;
    options.progressInterval = std::chrono::milliseconds(0);
    options.progressPace = 0;
    int listedWhole = 0;
    const auto table =
        luciole::measureSubtree(luciole::Location::fromPath(root.native()), options, [&](const MeasureTable& partial) {
          TEST_CHECK(partial.partial);
          for (const auto& record : partial.records) {
            if (std::ranges::find(linked, record.name) == linked.end()) {
              continue;
            }
            TEST_CHECK(record.flags.partial);
            // Every entry of a folder was read: its listing is over, and it says it is not final all the same.
            listedWhole += record.totals.items == (record.name.back() == '0' ? 3 : 2) ? 1 : 0;
          }
        });
    TEST_CHECK(listedWhole > 0);
    TEST_CHECK(!table.partial && table.hardLinks->entries.size() == 10);
    TEST_CHECK(std::ranges::none_of(table.records, [](const MeasureRecord& r) { return r.flags.partial; }));
    TEST_CHECK(table.records[0].totals.files == 200 && table.records[0].totals.apparentBytes == 100 * 30);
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
    options.entryBudget = 5; // one whole folder below the root's four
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
    options.entryBudget = 5 + 2; // the whole folder, then a folder read for two files
    table = measure(root, options);
    // The folder the walk was inside is given back as never entered, like the ones it never reached.
    notEntered = 0;
    whole = 0;
    for (std::uint32_t i = 0; i < 4; ++i) {
      const auto& entry = table.records[table.records[0].firstChild + i];
      if (entry.flags.notEntered) {
        ++notEntered;
        // The folder the walk was inside keeps its two files; the ones it never reached count nothing.
        TEST_CHECK(entry.flags.truncated && entry.totals.apparentBytes <= 20 && entry.totals.items == 0);
        TEST_CHECK(entry.owned.apparentBytes == entry.totals.apparentBytes);
        TEST_CHECK(entry.stamp.inode == 0 && entry.files == nullptr);
      } else {
        ++whole;
        TEST_CHECK(!entry.flags.truncated && entry.totals.apparentBytes == 50);
      }
    }
    TEST_CHECK(whole == 1 && notEntered == 3 && table.records[0].totals.apparentBytes == 70);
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
    options.progressPace = 0;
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

  // The first child of `folder` on another device, as a name.
  std::optional<std::string> submountOf(const fs::path& folder) {
    struct stat parent{};
    if (::stat(folder.c_str(), &parent) != 0) {
      return std::nullopt;
    }
    std::error_code error;
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
      struct stat value{};
      if (::lstat(it->path().c_str(), &value) == 0 && S_ISDIR(value.st_mode) && value.st_dev != parent.st_dev) {
        return it->path().filename().string();
      }
    }
    return std::nullopt;
  }

  // A mount point inside /dev is listed and never entered, and nothing below it is read. False when /dev has none.
  bool otherFilesystems() {
    const auto mount = submountOf("/dev");
    if (!mount) {
      std::println("other filesystems: skipped, no child of /dev is on another device");
      return false;
    }
    MeasureOptions options;
    options.detailDepth = 1;
    const auto table = measure("/dev", options);
    TEST_CHECK(!table.error && table.otherFilesystems >= 1);
    // The folder above a mount point is exact for its own filesystem and says another one lies below it.
    // /dev changes while it is read and holds folders that cannot always be read: say plain only when nothing else cut.
    const bool whole = table.unreadable == 0 && table.changed == 0 && !table.truncated;
    if (whole) {
      TEST_CHECK(!table.records[0].flags.truncated && !table.records[0].flags.partial);
    } else {
      std::println("other filesystems: skipped, /dev was cut for another reason, so plain is not asserted");
    }
    TEST_CHECK(table.records[0].flags.otherFilesystemBelow);
    const auto* other = child(table, 0, *mount);
    TEST_CHECK(other != nullptr && other->flags.otherFilesystem && other->flags.truncated && !other->flags.partial);
    TEST_CHECK(!other->flags.otherFilesystemBelow);
    TEST_CHECK(other->totals.apparentBytes == 0 && other->totals.items == 0 && other->totals.files == 0);
    TEST_CHECK(other->stamp.inode == 0 && other->childCount == 0 && !other->flags.notEntered);
    return whole;
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-walk");
  const auto& base = folder.path();
  ownerIsTheLowestRecord(base);
  settledChangeShowsInTimes(base);
  vanishedFolder(base);
  vanishedBelowTheDetailDepth(base);
  replacedFolder(base);
  limitedWalk(base);
  cancelledWalk(base);
  replacedByNonFolder(base);
  linkedNamesMakeRecordsPartial(base);
  const bool mounted = otherFilesystems();
  const bool unreadable = unreadableFolder(base);
  return mounted && unreadable ? 0 : kSkipExitCode;
}
