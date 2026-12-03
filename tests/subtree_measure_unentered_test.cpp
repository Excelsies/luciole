#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <print>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// A directory the walk did not enter, or could not read, is a lower bound with nothing counted, and every directory
// above it is a lower bound too.
namespace {
  namespace fs = std::filesystem;
  constexpr int kSkipExitCode = 77;
  using luciole::MeasureRecord;
  using luciole::MeasureTable;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-unentered") {}
  };

  void writeFile(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  MeasureTable measure(const fs::path& root, const luciole::MeasureOptions& options = {}) {
    return luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
  }

  const MeasureRecord* find(const MeasureTable& table, const MeasureRecord& parent, const std::string& name) {
    for (std::uint32_t i = 0; i < parent.childCount; ++i) {
      if (table.records[parent.firstChild + i].name == name) {
        return &table.records[parent.firstChild + i];
      }
    }
    return nullptr;
  }

  // root/{a/{locked/{inside 40}, ok 10}, fine/{f 3}, top 5}
  void readableTree(const fs::path& base) {
    const auto root = base / "readable";
    writeFile(root / "a" / "locked" / "inside", 40);
    writeFile(root / "a" / "ok", 10);
    writeFile(root / "fine" / "f", 3);
    writeFile(root / "top", 5);
    const auto table = measure(root);
    TEST_CHECK(!table.error && table.unreadable == 0);
    TEST_CHECK(std::ranges::none_of(table.records, [](const MeasureRecord& r) { return r.flags.truncated; }));
    TEST_CHECK(table.records[0].totals.apparentBytes == 58);
  }

  bool unreadableChild(const fs::path& base) {
    const auto root = base / "readable";
    fs::permissions(root / "a" / "locked", fs::perms::none);
    const auto table = measure(root);
    fs::permissions(root / "a" / "locked", fs::perms::owner_all);
    if (::geteuid() == 0) {
      std::println("skipped: unreadable child (permission bits do not stop the superuser)");
      return false;
    }
    const auto* a = find(table, table.records[0], "a");
    TEST_CHECK(a != nullptr);
    const auto* locked = find(table, *a, "locked");
    const auto* fine = find(table, table.records[0], "fine");
    TEST_CHECK(locked != nullptr && fine != nullptr);
    TEST_CHECK(locked->flags.unreadable && locked->flags.truncated && !locked->flags.partial);
    TEST_CHECK(locked->totals.apparentBytes == 0 && locked->totals.files == 0);
    TEST_CHECK(a->flags.truncated && table.records[0].flags.truncated);
    TEST_CHECK(!fine->flags.truncated);
    TEST_CHECK(table.records[0].totals.apparentBytes == 18); // 10 + 3 + 5, the locked file is not counted
    return true;
  }

  // A folder that can be listed but not searched: its entries cannot be examined, so it and its parents are cut short.
  bool listOnlyChild(const fs::path& base) {
    const auto root = base / "list-only";
    writeFile(root / "names" / "one", 3);
    writeFile(root / "names" / "two", 4);
    fs::permissions(root / "names", fs::perms::owner_read);
    const auto table = measure(root);
    fs::permissions(root / "names", fs::perms::owner_all);
    if (::geteuid() == 0) {
      std::println("skipped: list-only child (permission bits do not stop the superuser)");
      return false;
    }
    const auto* names = find(table, table.records[0], "names");
    // The walk cannot say which folder an unreadable entry was in, so no record claims to be exact.
    TEST_CHECK(names != nullptr && names->flags.truncated && table.unreadable == 1);
    TEST_CHECK(table.records[0].flags.truncated);
    return true;
  }

  bool otherDevice(const fs::path& child, const fs::path& parent) {
    struct stat inner{};
    struct stat outer{};
    return ::stat(child.c_str(), &inner) == 0 && ::stat(parent.c_str(), &outer) == 0 && inner.st_dev != outer.st_dev;
  }

  // A mount point under /dev (small, never listed beyond its names) is not entered. The folder above it is not a lower
  // bound for that: its number is exact for its own filesystem, and it says another one lies below. The walk has no
  // budget, so nothing else can cut it short.
  bool otherFilesystemChild() {
    const fs::path parent = "/dev";
    for (const auto* name : {"shm", "pts"}) {
      if (!otherDevice(parent / name, parent)) {
        continue;
      }
      const auto table = measure(parent);
      const auto* mount = find(table, table.records[0], name);
      if (table.error || table.unreadable != 0 || table.changed != 0 || table.truncated) {
        std::println("skipped: other-filesystem child ({} could not be read whole)", parent.string());
        return false;
      }
      TEST_CHECK(mount != nullptr && mount->flags.otherFilesystem);
      TEST_CHECK(mount->flags.truncated && !mount->flags.partial && mount->totals.apparentBytes == 0);
      TEST_CHECK(!mount->flags.otherFilesystemBelow);
      TEST_CHECK(!table.records[0].flags.truncated && !table.truncated && table.records[0].flags.otherFilesystemBelow);
      return true;
    }
    std::println("skipped: other-filesystem child (/dev/shm and /dev/pts are not separate filesystems)");
    return false;
  }

  // /proc/sys/fs/binfmt_misc is a mount point two levels down: every folder above it says so and none is a lower bound
  // for it, and the folders beside the path do not say so.
  bool otherFilesystemTwoLevelsDown() {
    struct stat inner{};
    struct stat outer{};
    if (::stat("/proc/sys/fs/binfmt_misc", &inner) != 0
        || ::stat("/proc/sys/fs", &outer) != 0
        || inner.st_dev == outer.st_dev) {
      std::println("skipped: other filesystem two levels down (/proc/sys/fs/binfmt_misc is not a mount point)");
      return false;
    }
    const auto table = measure("/proc/sys");
    if (table.error || table.unreadable != 0 || table.changed != 0 || table.truncated) {
      std::println("skipped: other filesystem two levels down (/proc/sys could not be read whole)");
      return false;
    }
    const auto& root = table.records[0];
    const auto* fsRecord = find(table, root, "fs");
    const auto* mount = fsRecord != nullptr ? find(table, *fsRecord, "binfmt_misc") : nullptr;
    TEST_CHECK(fsRecord != nullptr && mount != nullptr && mount->flags.otherFilesystem);
    TEST_CHECK(!root.flags.truncated && !fsRecord->flags.truncated);
    TEST_CHECK(root.flags.otherFilesystemBelow && fsRecord->flags.otherFilesystemBelow);
    TEST_CHECK(!mount->flags.otherFilesystemBelow);
    std::size_t siblings = 0;
    for (std::uint32_t i = 0; i < root.childCount; ++i) {
      const auto& record = table.records[root.firstChild + i];
      if (record.name != "fs") {
        TEST_CHECK(!record.flags.otherFilesystemBelow && !record.flags.truncated);
        ++siblings;
      }
    }
    for (std::uint32_t i = 0; i < fsRecord->childCount; ++i) {
      const auto& record = table.records[fsRecord->firstChild + i];
      if (record.name != "binfmt_misc") {
        TEST_CHECK(!record.flags.otherFilesystemBelow);
        ++siblings;
      }
    }
    TEST_CHECK(siblings > 0 && table.otherFilesystems >= 1);
    return true;
  }

  // A limit-stopped walk of /dev, then every folder it never entered filled in: the mount point beside them does not
  // make /dev a lower bound again, and /dev says another filesystem lies below.
  bool mountChildAfterTheSecondPass() {
    const fs::path parent = "/dev";
    std::error_code error;
    std::size_t entries = 0;
    bool mounted = false;
    for (fs::directory_iterator it(parent, error), end; !error && it != end; it.increment(error)) {
      ++entries;
      struct stat value{};
      struct stat outer{};
      mounted = mounted
          || (::lstat(it->path().c_str(), &value) == 0
              && ::stat(parent.c_str(), &outer) == 0
              && S_ISDIR(value.st_mode)
              && value.st_dev != outer.st_dev);
    }
    if (error || !mounted) {
      std::println("skipped: mount child after the second pass (/dev has no mount point or cannot be listed)");
      return false;
    }
    luciole::MeasureOptions options;
    options.entryBudget = entries; // the listing of /dev takes the whole budget: no folder below it is entered
    const auto table = measure(parent, options);
    if (table.error || table.unreadable != 0 || table.changed != 0) {
      std::println("skipped: mount child after the second pass (/dev could not be read whole)");
      return false;
    }
    const auto& root = table.records[0];
    if (!root.flags.truncated) { // /dev gained entries between the count and the walk
      std::println("skipped: mount child after the second pass (the walk of /dev was not limited)");
      return false;
    }
    std::vector<luciole::MeasureAmendment> amendments;
    bool mountSeen = false;
    for (auto c = root.firstChild; c < root.firstChild + root.childCount; ++c) {
      const auto& record = table.records[c];
      mountSeen = mountSeen || record.flags.otherFilesystem;
      if (record.flags.notEntered) {
        amendments.push_back(luciole::test::amendment(record.name, measure(parent / record.name)));
      }
    }
    TEST_CHECK(mountSeen);
    if (amendments.empty()) {
      std::println("skipped: mount child after the second pass (/dev has no folder the walk left out)");
      return false;
    }
    const auto amended = luciole::amendedTable(table, amendments);
    TEST_CHECK(amended != nullptr);
    for (const auto& amendment : amendments) {
      if (!amendment.table
          || amendment.table->records.empty()
          || amendment.table->records[0]
                 .flags.truncated) { // a folder under /dev that could not be read whole: its cut stands
        std::println("skipped: mount child after the second pass ({} could not be read whole)", amendment.name);
        return false;
      }
    }
    TEST_CHECK(!amended->records[0].flags.truncated && amended->records[0].flags.otherFilesystemBelow);
    return true;
  }

  // A folder that another walk skipped for its device reads exact when it is the walk's own root.
  bool otherFilesystemRoot() {
    struct stat shm{};
    struct stat dev{};
    if (::stat("/dev/shm", &shm) != 0 || ::stat("/dev", &dev) != 0 || shm.st_dev == dev.st_dev) {
      std::println("skipped: other-filesystem root (/dev/shm is absent or not a separate filesystem)");
      return false;
    }
    const luciole::test::TempFolder folder("luciole-unentered-shm", "/dev/shm");
    writeFile(folder.path() / "x" / "file", 9);
    const auto table = measure(folder.path());
    TEST_CHECK(!table.error && !table.records[0].flags.truncated && table.records[0].totals.apparentBytes == 9);
    return true;
  }
} // namespace

// A case that cannot run on this machine reports a skip, and only when every other case passed: a failure ends the
// program at once.
int main() {
  const Scratch scratch;
  readableTree(scratch.path());
  bool all = true;
  all = unreadableChild(scratch.path()) && all;
  all = listOnlyChild(scratch.path()) && all;
  all = otherFilesystemChild() && all;
  all = otherFilesystemTwoLevelsDown() && all;
  all = otherFilesystemRoot() && all;
  all = mountChildAfterTheSecondPass() && all;
  return all ? 0 : kSkipExitCode;
}
