// What the three folder walkers report for the same generated trees: the Workbench walk (measureSubtree), the folder
// totals walk (List cells, sort by Size, Properties) and the Disk Usage walk. Each case lists one row per walker.
// Where the rows differ, the expected values differ on purpose and a comment names the rule. Allocated bytes are read
// from the fixture's own files, as block sizes vary between filesystems.
#include "fs/disk_usage.h"
#include "fs/disk_usage_walk.h"
#include "fs/file_query.h"
#include "fs/folder_totals.h"
#include "fs/folder_totals_walk.h"
#include "fs/subtree_measure_walk.h"
#include "temp_folder.h"
#include "test_check.h"

#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <print>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using u64 = std::uint64_t;
  constexpr int kSkipExitCode = 77; // the exit status meson reports as skipped

  // Workbench walk: totals of the root record plus the table's counters.
  struct Fork {
    u64 apparent = 0, allocated = 0, files = 0, items = 0, entries = 0, unreadable = 0, otherFilesystems = 0;
    bool truncated = false, error = false, partial = false, cancelled = false;
    bool operator==(const Fork&) const = default;
    std::string text() const {
      return std::format(
          "apparent {} allocated {} files {} items {} entries {} unreadable {} otherFs {} truncated {} error {} "
          "partial {} cancelled {}",
          apparent, allocated, files, items, entries, unreadable, otherFilesystems, truncated, error, partial, cancelled
      );
    }
  };

  // Folder totals walk. It has no entry field: its entry count is files + folders + links + other.
  struct Totals {
    u64 bytes = 0, files = 0, folders = 0, links = 0, other = 0, unavailable = 0, unsupported = 0, changed = 0;
    bool limited = false, partial = false, error = false, overflow = false;
    bool operator==(const Totals&) const = default;
    std::string text() const {
      return std::format(
          "bytes {} files {} folders {} links {} other {} unavailable {} limited {} partial {} error {} "
          "unsupported {} changed {} overflow {}",
          bytes, files, folders, links, other, unavailable, limited, partial, error, unsupported, changed, overflow
      );
    }
  };

  // Disk Usage walk: bytes are allocated bytes.
  struct Usage {
    u64 allocated = 0, files = 0, folders = 0, nodes = 0, unavailable = 0, skippedMounts = 0, changed = 0;
    bool limited = false, partial = false, error = false, overflow = false;
    bool operator==(const Usage&) const = default;
    std::string text() const {
      return std::format(
          "allocated {} files {} folders {} nodes {} unavailable {} skippedMounts {} limited {} partial {} error {} "
          "changed {} overflow {}",
          allocated, files, folders, nodes, unavailable, skippedMounts, limited, partial, error, changed, overflow
      );
    }
  };

  template <typename Row> void expectRow(const char* label, const Row& actual, const Row& expected) {
    if (!(actual == expected)) {
      std::println(stderr, "{}\n  actual   {}\n  expected {}", label, actual.text(), expected.text());
    }
    TEST_CHECK(actual == expected);
  }

  luciole::DirectoryEntry entry(const fs::path& path) {
    luciole::DirectoryEntry result{
        .place = luciole::Location::fromPath(path.native()), .name = {}, .size = {}, .modifiedSeconds = {}
    };
    const auto facts = luciole::readFileDetails(result.location(), {});
    result.type = facts.type;
    result.setIdentity(facts.identity);
    result.setEtag(facts.etag);
    result.contentRevision = facts.contentRevision;
    return result;
  }

  Fork forkWalk(const fs::path& folder, u64 budget = 2'000'000) {
    luciole::MeasureOptions options;
    options.entryBudget = budget;
    const auto table = luciole::measureSubtree(luciole::Location::fromPath(folder.native()), options);
    TEST_CHECK(table.error || !table.records.empty());
    const auto totals = table.records.empty() ? luciole::MeasureTotals{} : table.records[0].totals;
    return {
        .apparent = totals.apparentBytes,
        .allocated = totals.allocatedBytes,
        .files = totals.files,
        .items = totals.items,
        .entries = table.entries,
        .unreadable = table.unreadable,
        .otherFilesystems = table.otherFilesystems,
        .truncated = table.truncated,
        .error = table.error.has_value(),
        .partial = table.partial,
        .cancelled = table.cancelled
    };
  }

  Totals totalsWalk(const fs::path& folder, std::size_t items = static_cast<std::size_t>(-1)) {
    const auto snapshot = luciole::walkFolderTotals(
        {entry(folder)}, {}, [](const auto&) {}, luciole::FolderTotalsLimits{.items = items, .sameDevice = true}
    );
    return {
        .bytes = snapshot.bytes,
        .files = snapshot.files,
        .folders = snapshot.folders,
        .links = snapshot.links,
        .other = snapshot.other,
        .unavailable = snapshot.unavailable,
        .unsupported = snapshot.unsupported,
        .changed = snapshot.changed,
        .limited = snapshot.limited,
        .partial = snapshot.partial(),
        .error = !snapshot.error.empty(),
        .overflow = snapshot.overflow
    };
  }

  Usage usageWalk(const fs::path& folder, std::size_t items = static_cast<std::size_t>(-1)) {
    const auto snapshot = luciole::walkDiskUsage(
        luciole::Location::fromPath(folder.native()), {}, [](const auto&) {}, luciole::DiskUsageLimits{.items = items}
    );
    TEST_CHECK(snapshot.phase == luciole::DiskUsagePhase::Complete && snapshot.tree);
    return {
        .allocated = snapshot.bytes,
        .files = snapshot.files,
        .folders = snapshot.folders,
        .nodes = snapshot.tree->nodes.size(),
        .unavailable = snapshot.unavailable,
        .skippedMounts = snapshot.skippedMounts,
        .changed = snapshot.changed,
        .limited = snapshot.limited,
        .partial = snapshot.partial(),
        .error = !snapshot.error.empty(),
        .overflow = snapshot.overflow
    };
  }

  // Writes the file and syncs it, so its allocated blocks are final before lstat reads them.
  void write(const fs::path& path, std::size_t size) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    TEST_CHECK(fd >= 0);
    const std::string data(size, 'x');
    std::size_t done = 0;
    // Each pass writes some bytes or stops on an error; a signal retries.
    for (int attempt = 0; attempt < 1'000'000 && done < data.size(); ++attempt) {
      const ssize_t got = ::write(fd, data.data() + done, data.size() - done);
      TEST_CHECK(got > 0 || (got < 0 && errno == EINTR));
      done += got > 0 ? static_cast<std::size_t>(got) : 0;
    }
    TEST_CHECK(done == data.size());
    TEST_CHECK(::fsync(fd) == 0);
    TEST_CHECK(::close(fd) == 0);
  }

  void link(const fs::path& target, const fs::path& name) {
    std::error_code error;
    fs::create_hard_link(target, name, error);
    TEST_CHECK(!error);
  }

  void symlink(const char* target, const fs::path& name) {
    std::error_code error;
    fs::create_symlink(target, name, error);
    TEST_CHECK(!error);
  }

  // Allocated bytes of each named entry, as lstat reports them; list a hard-linked file once.
  u64 blocksOf(const std::vector<fs::path>& paths) {
    u64 total = 0;
    for (const auto& path : paths) {
      struct stat info{};
      TEST_CHECK(::lstat(path.c_str(), &info) == 0);
      total += static_cast<u64>(info.st_blocks) * 512;
    }
    return total;
  }

  // Mode 000 for its lifetime, so the tree can always be removed.
  class Locked {
  public:
    explicit Locked(fs::path path) : m_path(std::move(path)) { TEST_CHECK(::chmod(m_path.c_str(), 0) == 0); }
    ~Locked() { TEST_CHECK(::chmod(m_path.c_str(), 0755) == 0); }
    Locked(const Locked&) = delete;
    Locked& operator=(const Locked&) = delete;

  private:
    fs::path m_path;
  };

  void plainTree(const fs::path& root) {
    const auto tree = root / "plain";
    fs::create_directories(tree / "empty");
    fs::create_directories(tree / "sub" / "deep");
    write(tree / "a.dat", 1000);
    write(tree / "b.dat", 5000);
    write(tree / "sub" / "c.dat", 12'345);
    write(tree / "sub" / "deep" / "d.dat", 1);
    const u64 allocated = blocksOf(
        {tree, tree / "empty", tree / "sub", tree / "sub" / "deep", tree / "a.dat", tree / "b.dat",
         tree / "sub" / "c.dat", tree / "sub" / "deep" / "d.dat"}
    );
    // 1000 + 5000 + 12345 + 1 apparent bytes; folders add no apparent bytes and the root is not counted as a folder.
    expectRow(
        "plain: Workbench", forkWalk(tree),
        Fork{.apparent = 18'346, .allocated = allocated, .files = 4, .items = 4, .entries = 7}
    );
    expectRow("plain: totals", totalsWalk(tree), Totals{.bytes = 18'346, .files = 4, .folders = 3});
    // Allocated bytes; the root is a node of its own and no folder of its count.
    expectRow(
        "plain: Disk Usage", usageWalk(tree), Usage{.allocated = allocated, .files = 4, .folders = 3, .nodes = 8}
    );

    const auto empty = tree / "empty";
    expectRow(
        "empty folder: Workbench", forkWalk(empty), Fork{.allocated = blocksOf({empty}), .items = 0, .entries = 0}
    );
    expectRow("empty folder: totals", totalsWalk(empty), Totals{});
    expectRow("empty folder: Disk Usage", usageWalk(empty), Usage{.allocated = blocksOf({empty}), .nodes = 1});
  }

  void hardLinksInOneFolder(const fs::path& root) {
    const auto tree = root / "links-one-folder";
    fs::create_directories(tree);
    write(tree / "a.dat", 10'000);
    link(tree / "a.dat", tree / "a.1.dat");
    link(tree / "a.dat", tree / "a.2.dat");
    write(tree / "b.dat", 500);
    const u64 allocated = blocksOf({tree, tree / "a.dat", tree / "b.dat"});
    // Workbench: the file counts once in the folder. Totals: every name counts its full size (3 x
    // 10000 + 500). Disk Usage: allocated bytes once, but its file count has every name.
    expectRow(
        "one-folder links: Workbench", forkWalk(tree),
        Fork{.apparent = 10'500, .allocated = allocated, .files = 2, .items = 4, .entries = 4}
    );
    expectRow("one-folder links: totals", totalsWalk(tree), Totals{.bytes = 30'500, .files = 4});
    expectRow("one-folder links: Disk Usage", usageWalk(tree), Usage{.allocated = allocated, .files = 4, .nodes = 5});
  }

  void hardLinksAcrossSiblings(const fs::path& root) {
    const auto tree = root / "links-siblings";
    const auto left = tree / "left";
    const auto right = tree / "right";
    fs::create_directories(left);
    fs::create_directories(right);
    write(left / "x.dat", 7000);
    link(left / "x.dat", right / "x2.dat");
    write(right / "y.dat", 3000);
    link(right / "y.dat", left / "y2.dat");
    write(left / "only.dat", 100);
    write(right / "only.dat", 200);
    const u64 leftAllocated = blocksOf({left, left / "x.dat", left / "y2.dat", left / "only.dat"});
    const u64 rightAllocated = blocksOf({right, right / "x2.dat", right / "y.dat", right / "only.dat"});
    const u64 parentAllocated =
        blocksOf({tree, left, right, left / "x.dat", right / "y.dat", left / "only.dat", right / "only.dat"});

    // Each folder alone holds its linked names; the parent holds each file once in the Workbench and in Disk Usage
    // bytes, and every name in the totals (7000 x 2 + 3000 x 2 + 100 + 200).
    expectRow(
        "sibling links, left: Workbench", forkWalk(left),
        Fork{.apparent = 10'100, .allocated = leftAllocated, .files = 3, .items = 3, .entries = 3}
    );
    expectRow(
        "sibling links, right: Workbench", forkWalk(right),
        Fork{.apparent = 10'200, .allocated = rightAllocated, .files = 3, .items = 3, .entries = 3}
    );
    expectRow(
        "sibling links, parent: Workbench", forkWalk(tree),
        Fork{.apparent = 10'300, .allocated = parentAllocated, .files = 4, .items = 2, .entries = 8}
    );
    expectRow("sibling links, left: totals", totalsWalk(left), Totals{.bytes = 10'100, .files = 3});
    expectRow("sibling links, right: totals", totalsWalk(right), Totals{.bytes = 10'200, .files = 3});
    expectRow("sibling links, parent: totals", totalsWalk(tree), Totals{.bytes = 20'300, .files = 6, .folders = 2});
    expectRow(
        "sibling links, left: Disk Usage", usageWalk(left), Usage{.allocated = leftAllocated, .files = 3, .nodes = 4}
    );
    expectRow(
        "sibling links, right: Disk Usage", usageWalk(right), Usage{.allocated = rightAllocated, .files = 3, .nodes = 4}
    );
    expectRow(
        "sibling links, parent: Disk Usage", usageWalk(tree),
        Usage{.allocated = parentAllocated, .files = 6, .folders = 2, .nodes = 9}
    );
  }

  // One Workbench walk of a parent whose folders share a file: each folder counts it as du would, the parent counts it
  // once, and the owned sums give it to `left`, whose record comes first.
  void hardLinksInsideOneWalk(const fs::path& root) {
    const auto tree = root / "links-one-walk";
    const auto left = tree / "left";
    const auto right = tree / "right";
    fs::create_directories(left);
    fs::create_directories(right);
    write(left / "x.dat", 7000);
    link(left / "x.dat", right / "x2.dat");
    write(right / "only.dat", 200);
    const auto table = luciole::measureSubtree(luciole::Location::fromPath(tree.native()), {});
    TEST_CHECK(!table.error && table.records.size() == 3);
    const auto& top = table.records[0];
    const auto& leftRecord = table.records[top.firstChild];
    const auto& rightRecord = table.records[top.firstChild + 1];
    TEST_CHECK(leftRecord.name == "left" && rightRecord.name == "right");
    TEST_CHECK(top.totals.apparentBytes == 7200 && top.totals.files == 2);
    TEST_CHECK(top.totals.allocatedBytes == blocksOf({tree, left, right, left / "x.dat", right / "only.dat"}));
    TEST_CHECK(leftRecord.totals.apparentBytes == 7000 && leftRecord.totals.files == 1);
    TEST_CHECK(leftRecord.totals.allocatedBytes == blocksOf({left, left / "x.dat"}));
    TEST_CHECK(rightRecord.totals.apparentBytes == 7200 && rightRecord.totals.files == 2);
    TEST_CHECK(rightRecord.totals.allocatedBytes == blocksOf({right, right / "x2.dat", right / "only.dat"}));
    TEST_CHECK(top.owned.apparentBytes == 7200 && top.owned.files == 2);
    TEST_CHECK(leftRecord.owned.apparentBytes == 7000 && leftRecord.owned.files == 1);
    TEST_CHECK(rightRecord.owned.apparentBytes == 200 && rightRecord.owned.files == 1);
  }

  void symbolicLinks(const fs::path& root) {
    const auto tree = root / "symlinks";
    fs::create_directories(tree / "targetdir");
    write(tree / "target.txt", 1234);
    write(tree / "targetdir" / "in.dat", 77);
    symlink("target.txt", tree / "link_file");
    symlink("targetdir", tree / "link_dir");
    const u64 allocated = blocksOf(
        {tree, tree / "targetdir", tree / "target.txt", tree / "targetdir" / "in.dat", tree / "link_file",
         tree / "link_dir"}
    );
    // Links are not followed. The Workbench and the totals add the length of the link text (10 + 9) to the bytes;
    // the Workbench counts a link among its files, the totals count it as a link, Disk Usage lists it as a node.
    expectRow(
        "symlinks: Workbench", forkWalk(tree),
        Fork{.apparent = 1330, .allocated = allocated, .files = 4, .items = 4, .entries = 5}
    );
    expectRow("symlinks: totals", totalsWalk(tree), Totals{.bytes = 1330, .files = 2, .folders = 1, .links = 2});
    expectRow(
        "symlinks: Disk Usage", usageWalk(tree), Usage{.allocated = allocated, .files = 2, .folders = 1, .nodes = 6}
    );
  }

  void specialFile(const fs::path& root) {
    const auto tree = root / "special";
    fs::create_directories(tree);
    write(tree / "regular.dat", 100);
    TEST_CHECK(::mkfifo((tree / "pipe").c_str(), 0600) == 0);
    const u64 allocated = blocksOf({tree, tree / "regular.dat", tree / "pipe"});
    // The Workbench counts the pipe among its files, folder totals count it as other, and Disk Usage lists it as a
    // node but counts only the regular file.
    expectRow(
        "special: Workbench", forkWalk(tree),
        Fork{.apparent = 100, .allocated = allocated, .files = 2, .items = 2, .entries = 2}
    );
    expectRow("special: totals", totalsWalk(tree), Totals{.bytes = 100, .files = 1, .other = 1});
    expectRow("special: Disk Usage", usageWalk(tree), Usage{.allocated = allocated, .files = 1, .nodes = 3});
  }

  // False when the case cannot run here.
  bool unreadableFolder(const fs::path& root) {
    if (::geteuid() == 0) {
      std::println("unreadable folder: skipped, mode 000 does not stop the superuser");
      return false;
    }
    const auto tree = root / "unreadable";
    fs::create_directories(tree / "open");
    fs::create_directories(tree / "locked");
    write(tree / "open" / "readable.dat", 1000);
    write(tree / "locked" / "secret.dat", 5000);
    const Locked lock(tree / "locked");
    const u64 allocated = blocksOf({tree, tree / "open", tree / "locked", tree / "open" / "readable.dat"});
    // The folder is listed and not entered; all three walkers flag it, and the two upstream walks add an error text.
    // The Workbench keeps the folder's own blocks.
    expectRow(
        "unreadable: Workbench", forkWalk(tree),
        Fork{.apparent = 1000, .allocated = allocated, .files = 1, .items = 2, .entries = 3, .unreadable = 1}
    );
    expectRow(
        "unreadable: totals", totalsWalk(tree),
        Totals{.bytes = 1000, .files = 1, .folders = 2, .unavailable = 1, .partial = true, .error = true}
    );
    expectRow(
        "unreadable: Disk Usage", usageWalk(tree),
        Usage{
            .allocated = allocated,
            .files = 1,
            .folders = 2,
            .nodes = 4,
            .unavailable = 1,
            .partial = true,
            .error = true
        }
    );
    return true;
  }

  void itemLimit(const fs::path& root) {
    const auto tree = root / "limit";
    fs::create_directories(tree);
    std::vector<fs::path> made{tree};
    for (int folder = 0; folder < 5; ++folder) {
      const auto directory = tree / std::format("f{}", folder);
      fs::create_directories(directory);
      made.push_back(directory);
      for (int file = 0; file < 20; ++file) {
        const auto path = directory / std::format("file-{:02}", file);
        write(path, 1);
        made.push_back(path);
      }
    }
    const u64 allocated = blocksOf(made); // read once the tree is complete
    // The tree has 105 entries. Within the limit every walker is exact and unflagged.
    expectRow(
        "limit, above: Workbench", forkWalk(tree),
        Fork{.apparent = 100, .allocated = allocated, .files = 100, .items = 5, .entries = 105}
    );
    expectRow("limit, above: totals", totalsWalk(tree), Totals{.bytes = 100, .files = 100, .folders = 5});
    expectRow(
        "limit, above: Disk Usage", usageWalk(tree),
        Usage{.allocated = allocated, .files = 100, .folders = 5, .nodes = 106}
    );
    // Over a limit of 10 each reports a cut walk; the partial numbers are not pinned.
    TEST_CHECK(forkWalk(tree, 10).truncated);
    const auto cutTotals = totalsWalk(tree, 10);
    TEST_CHECK(cutTotals.limited && cutTotals.partial);
    const auto cutUsage = usageWalk(tree, 10);
    TEST_CHECK(cutUsage.limited && cutUsage.partial);
  }

  // The root's allocated bytes, as the Workbench walk and Disk Usage report them for each fixture above that holds no
  // unreadable folder: the folder's own blocks, every entry's blocks, a hard-linked file once.
  void rootAllocatedMatchesDiskUsage(const fs::path& root) {
    for (const auto* name : {"plain", "links-one-folder", "links-siblings", "links-one-walk", "symlinks", "special"}) {
      const auto tree = root / name;
      TEST_CHECK(fs::is_directory(tree));
      const auto workbench = forkWalk(tree).allocated;
      const auto usage = usageWalk(tree).allocated;
      if (workbench != usage) {
        std::println(stderr, "{}: Workbench {} allocated bytes, Disk Usage {}", name, workbench, usage);
      }
      TEST_CHECK(workbench == usage);
    }
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("walkers-pin");
  plainTree(folder.path());
  hardLinksInOneFolder(folder.path());
  hardLinksAcrossSiblings(folder.path());
  hardLinksInsideOneWalk(folder.path());
  symbolicLinks(folder.path());
  specialFile(folder.path());
  const bool unreadableRan = unreadableFolder(folder.path());
  itemLimit(folder.path());
  rootAllocatedMatchesDiskUsage(folder.path());
  return unreadableRan ? 0 : kSkipExitCode;
}
