// The kinds of entry below every record of a measure walk (folders, symlinks, special files, unreadable folders) equal
// an independent count of the same folder made with lstat, whatever the detail depth; a file with several names counts
// once in each folder that has a name of it below, as `files` does.
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <print>
#include <set>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureKinds;
  using luciole::MeasureTable;

  constexpr int kSkipExitCode = 77;

  void write(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  struct Counted {
    MeasureKinds kinds;
    std::uint64_t regular = 0;
  };

  // `folder`'s subtree counted from lstat alone, one name of a file with several names per call.
  void count(const fs::path& folder, Counted& into, std::set<std::pair<dev_t, ino_t>>& seen) {
    std::error_code error;
    fs::directory_iterator it(folder, error);
    if (error) {
      ++into.kinds.unreadable;
      return;
    }
    for (const fs::directory_iterator end; it != end; it.increment(error)) {
      TEST_CHECK(!error);
      struct stat info{};
      TEST_CHECK(::lstat(it->path().c_str(), &info) == 0);
      if (S_ISDIR(info.st_mode)) {
        ++into.kinds.folders;
        count(it->path(), into, seen);
        continue;
      }
      if (info.st_nlink > 1 && !seen.insert({info.st_dev, info.st_ino}).second) {
        continue;
      }
      if (S_ISLNK(info.st_mode)) {
        ++into.kinds.links;
      } else if (S_ISREG(info.st_mode)) {
        ++into.regular;
      } else {
        ++into.kinds.special;
      }
    }
  }

  Counted countOf(const fs::path& folder) {
    Counted counted;
    std::set<std::pair<dev_t, ino_t>> seen;
    count(folder, counted, seen);
    return counted;
  }

  // A tree with every kind of entry, some of them hidden and some with several names across folders.
  void build(const fs::path& root, bool lockOne) {
    write(root / "a" / "x", 100);
    fs::create_hard_link(root / "a" / "x", root / "a" / "x2");
    fs::create_symlink("x", root / "a" / "ln");
    write(root / "a" / "deep" / "more" / "plain", 7);
    fs::create_hard_link(root / "a" / "x", root / "a" / "deep" / "x3");
    TEST_CHECK(::mkfifo((root / "a" / "deep" / "pipe").c_str(), 0600) == 0);
    write(root / "a" / ".hidden-file", 3);
    write(root / "a" / ".hidden-folder" / "inside", 9);
    write(root / "b" / "own", 5);
    TEST_CHECK(::mkfifo((root / "b" / "pipe2").c_str(), 0600) == 0);
    fs::create_symlink("a/x", root / "b" / "ln-to-x");
    fs::create_directories(root / "b" / "empty");
    write(root / "locked" / "secret", 40);
    fs::create_directories(root / "locked" / "inside");
    if (lockOne) {
      fs::permissions(root / "locked", fs::perms::none);
    }
  }

  // A hard-linked symlink, on a filesystem that allows one: the link counts once where both names lie.
  bool addLinkedSymlink(const fs::path& root) {
    std::error_code error;
    fs::create_hard_link(root / "a" / "ln", root / "b" / "ln-again", error);
    return !error;
  }

  void checkAgainstFolders(const fs::path& root, const MeasureTable& table) {
    TEST_CHECK(!table.error && !table.partial && !table.truncated);
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto& record = table.records[i];
      const auto path = luciole::test::measurePathOf(table, i);
      const auto want = countOf(root / fs::path(path).relative_path());
      TEST_CHECK(record.kinds == want.kinds);
      TEST_CHECK(record.totals.files == want.regular + want.kinds.links + want.kinds.special);
    }
  }

  // Puts a folder's mode back when it goes out of scope, so a failed check leaves nothing a cleanup cannot remove.
  struct Unlocked {
    fs::path folder;
    ~Unlocked() {
      std::error_code ignored;
      fs::permissions(folder, fs::perms::owner_all, ignored);
    }
  };

  void worked(const fs::path& base, bool locked) {
    const auto root = base / (locked ? "locked-tree" : "open-tree");
    build(root, locked);
    const Unlocked guard{root / "locked"};
    const bool linkedSymlink = addLinkedSymlink(root);
    for (const std::uint32_t depth : {0U, 1U, 3U}) {
      luciole::MeasureOptions options;
      options.detailDepth = depth;
      const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
      checkAgainstFolders(root, table);
    }
    luciole::MeasureOptions options;
    const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
    const auto& top = table.records[0].kinds;
    // folders: a, a/deep, a/deep/more, a/.hidden-folder, b, b/empty, locked, and locked/inside when it was readable.
    TEST_CHECK(top.folders == (locked ? 7U : 8U));
    // links: ln and ln-to-x, plus a hard link to ln which is the same file.
    TEST_CHECK(top.links == 2);
    TEST_CHECK(top.special == 2);
    TEST_CHECK(top.unreadable == (locked ? 1U : 0U));
    // x, x2 and x3 are one file; plain, .hidden-file, inside, own and, when readable, secret. Then the links and the
    // special files.
    TEST_CHECK(table.records[0].totals.files == (locked ? 4U : 5U) + 1 + 2 + 2);
    if (linkedSymlink) {
      std::println("hard-linked symlink: counted once");
    }
  }

  void folderOfItsOwn(const fs::path& base) {
    const auto root = base / "plain";
    write(root / "f", 1);
    const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), {});
    TEST_CHECK(table.records.size() == 1);
    TEST_CHECK((table.records[0].kinds == MeasureKinds{}));
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-kinds");
  const auto& base = folder.path();
  folderOfItsOwn(base);
  worked(base, false);
  if (::geteuid() == 0) {
    std::println("unreadable folder: skipped, mode 000 does not stop the superuser");
    return kSkipExitCode;
  }
  worked(base, true);
  return 0;
}
