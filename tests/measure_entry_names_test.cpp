// The names of a folder the measure walk keeps per record (hidden, backups, both) give, under every rule combination,
// the number countFolderItems() gives for the same folder, for the root and for the records below it, also while a
// folder vanishes during the walk.
#include "fs/file_query.h"
#include "fs/folder_item_count.h"
#include "fs/measure_entry_names.h"
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "stamp_change.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <print>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {
  namespace fs = std::filesystem;
  using luciole::FolderItemRules;
  using luciole::MeasureNames;
  using luciole::MeasureOptions;
  using luciole::MeasureTable;

  constexpr FolderItemRules kRules[] = {
      {.hidden = true, .backups = true},
      {.hidden = false, .backups = true},
      {.hidden = true, .backups = false},
      {.hidden = false, .backups = false},
  };

  void writeFile(const fs::path& path, const std::string& text = "x") {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
    TEST_CHECK(out.good());
  }

  luciole::DirectoryEntry entry(const fs::path& path) {
    luciole::DirectoryEntry result{
        .place = luciole::Location::fromPath(path.native()), .name = {}, .size = {}, .modifiedSeconds = {}
    };
    const auto facts = luciole::readFileDetails(result.location(), {});
    result.type = facts.type;
    result.setIdentity(facts.identity);
    return result;
  }

  std::uint64_t counted(const fs::path& folder, FolderItemRules rules) {
    const auto result = luciole::countFolderItems(entry(folder), rules, {});
    TEST_CHECK(!result.changed);
    return result.items;
  }

  MeasureTable measure(const fs::path& root, const MeasureOptions& options = {}) {
    return luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
  }

  // Every readable record of `table` gives what countFolderItems() gives for its folder, under every rule.
  std::size_t checkRecords(const fs::path& root, const MeasureTable& table) {
    TEST_CHECK(!table.error);
    std::size_t checked = 0;
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto& record = table.records[i];
      if (record.flags.unreadable || record.flags.otherFilesystem) {
        continue;
      }
      const auto folder = root / fs::path(luciole::test::measurePathOf(table, i)).relative_path();
      for (const auto& rules : kRules) {
        const auto items = luciole::directItems(record.totals.items, record.names, rules);
        TEST_CHECK(items.has_value());
        TEST_CHECK(*items == counted(folder, rules));
      }
      ++checked;
    }
    return checked;
  }

  // Worked example with literal numbers: the names of one folder, counted by hand.
  void literalExample(const fs::path& base) {
    const auto root = base / "literal";
    fs::create_directories(root / "backup-folder~");
    writeFile(root / "notes.txt");
    writeFile(root / "notes.txt~");
    writeFile(root / ".dotfile");
    writeFile(root / "listed-hidden");
    writeFile(root / ".hidden", "listed-hidden\n");
    writeFile(root / ".both~");
    const auto table = measure(root);
    const auto& top = table.records[0];
    // Seven names. Hidden: .dotfile, listed-hidden, .hidden and .both~. Backups: notes.txt~ and .both~; the folder
    // backup-folder~ is no backup.
    TEST_CHECK(top.totals.items == 7);
    TEST_CHECK((top.names == MeasureNames{.hidden = 4, .backups = 2, .hiddenBackups = 1}));
    TEST_CHECK(luciole::directItems(7, top.names, {.hidden = true, .backups = true}) == 7);
    TEST_CHECK(luciole::directItems(7, top.names, {.hidden = false, .backups = true}) == 3);
    TEST_CHECK(luciole::directItems(7, top.names, {.hidden = true, .backups = false}) == 5);
    TEST_CHECK(luciole::directItems(7, top.names, {.hidden = false, .backups = false}) == 2);
  }

  void directItemsRefusesWhatItCannotTrust() {
    const FolderItemRules off{.hidden = false, .backups = false};
    TEST_CHECK(!luciole::directItems(5, {.hidden = luciole::kMeasureNamesFull, .backups = 0, .hiddenBackups = 0}, off));
    TEST_CHECK(!luciole::directItems(5, {.hidden = 0, .backups = luciole::kMeasureNamesFull, .hiddenBackups = 0}, off));
    TEST_CHECK(!luciole::directItems(2, {.hidden = 3, .backups = 0, .hiddenBackups = 0}, off)); // more than the names
    TEST_CHECK(!luciole::directItems(9, {.hidden = 1, .backups = 3, .hiddenBackups = 2}, off)); // both exceeds hidden
  }

  // A counter stops at its largest value when summed and stays there when reduced; a difference stops at 0.
  void countersSaturate() {
    constexpr auto full = luciole::kMeasureNamesFull;
    const auto sum = luciole::sumNames(
        {.hidden = full - 1, .backups = full, .hiddenBackups = 4}, {.hidden = 2, .backups = 7, .hiddenBackups = 5}
    );
    TEST_CHECK((sum == MeasureNames{.hidden = full, .backups = full, .hiddenBackups = 9}));
    const auto exact = luciole::sumNames(
        {.hidden = full - 1, .backups = 0, .hiddenBackups = 0}, {.hidden = 1, .backups = 0, .hiddenBackups = 0}
    );
    TEST_CHECK(exact.hidden == full); // reaches the largest value exactly, which reads as full
    const auto less = luciole::lessNames(
        {.hidden = full, .backups = 3, .hiddenBackups = 5}, {.hidden = 9, .backups = 5, .hiddenBackups = 2}
    );
    TEST_CHECK(
        (less == MeasureNames{.hidden = full, .backups = 0, .hiddenBackups = 3})
    ); // full stays, 3 - 5 stops at 0
    const auto none = luciole::lessNames(
        {.hidden = 0, .backups = 0, .hiddenBackups = 0}, {.hidden = 1, .backups = 1, .hiddenBackups = 1}
    );
    TEST_CHECK((none == MeasureNames{}));
  }

  // Every kind of name, in the root and in folders below it, some with a .hidden file of their own.
  void agreesWithTheListing(const fs::path& base, bool lockOne) {
    const auto root = base / (lockOne ? "mixed-locked" : "mixed");
    writeFile(root / ".dot");
    writeFile(root / "plain");
    writeFile(root / "a~");
    writeFile(root / ".b~");
    writeFile(root / "secret");
    writeFile(root / ".hidden", "secret\nd~\nghost\n");
    fs::create_directories(root / "d~");
    fs::create_directories(root / "dir-link-target");
    fs::create_symlink("dir-link-target", root / "x~"); // a link is no folder, so its tilde makes a backup
    fs::create_symlink("missing", root / "broken");
    TEST_CHECK(::mkfifo((root / "pipe").c_str(), 0600) == 0);
    TEST_CHECK(::mkfifo((root / "pipe~").c_str(), 0600) == 0);
    writeFile(root / "c1" / "one");
    writeFile(root / "c1" / ".two");
    writeFile(root / "c1" / "three~");
    writeFile(root / "c1" / ".hidden", "one\n\n");
    fs::create_directories(root / "c1" / "deeper" / ".deepest~");
    writeFile(root / "c1" / "deeper" / ".deepest~" / "z~");
    fs::create_directories(root / "empty");
    writeFile(root / "locked" / "secret");
    if (lockOne) {
      fs::permissions(root / "locked", fs::perms::none);
    }
    const struct Unlock {
      fs::path folder;
      ~Unlock() {
        std::error_code ignored;
        fs::permissions(folder, fs::perms::owner_all, ignored);
      }
    } guard{root / "locked"};
    for (const std::uint32_t depth : {0U, 1U, 3U}) {
      MeasureOptions options;
      options.detailDepth = depth;
      const auto table = measure(root, options);
      const auto checked = checkRecords(root, table);
      TEST_CHECK(checked >= 1);
      if (depth == 3) {
        TEST_CHECK(checked >= 6); // root, c1, deeper, .deepest~, empty, d~, dir-link-target ...
      }
    }
  }

  // The first name, in byte order, of the folders met and not yet entered in `partial`.
  std::optional<std::string> pendingFolder(const MeasureTable& partial) {
    std::optional<std::string> found;
    for (const auto& record : partial.records) {
      if (record.depth == 1 && record.flags.partial && record.totals.items == 0 && (!found || record.name < *found)) {
        found = record.name;
      }
    }
    return found;
  }

  // A folder of the root vanishes after the walk met it and before it entered it: the numbers still say what the
  // folder holds afterwards, and the walk reports the change.
  void vanishedFolder(const fs::path& base) {
    const auto root = base / "vanish";
    for (int i = 0; i < 100; ++i) {
      const auto name = i % 3 == 0 ? std::format(".v{:03}", i)
          : i % 3 == 1             ? std::format("v{:03}~", i)
                                   : std::format("v{:03}", i);
      writeFile(root / name / "a");
    }
    writeFile(root / "file~");
    writeFile(root / ".hidden", "v002\n");
    MeasureOptions options;
    options.progressInterval = std::chrono::milliseconds(0);
    options.progressPace = 0;
    std::string acted;
    const auto table =
        luciole::measureSubtree(luciole::Location::fromPath(root.native()), options, [&](const MeasureTable& partial) {
          if (const auto name = pendingFolder(partial); name && acted.empty()) {
            acted = *name;
            luciole::test::touchUntilStamped(root, ".probe"); // the root's time moves on, whatever the clock's lag
            fs::remove(root / ".probe");
            fs::remove_all(root / *name);
          }
        });
    TEST_CHECK(!acted.empty() && !fs::exists(root / acted));
    TEST_CHECK(table.changed != 0); // a record of such a table is a lower bound, which the answer to a row refuses
    TEST_CHECK(table.records[0].flags.truncated);
    TEST_CHECK(table.records[0].totals.items == 101); // 100 folders, file~ and .hidden, less the vanished one
    for (const auto& rules : kRules) {
      const auto items = luciole::directItems(table.records[0].totals.items, table.records[0].names, rules);
      TEST_CHECK(items.has_value());
      TEST_CHECK(*items == counted(root, rules));
    }
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-entry-names");
  const auto& base = folder.path();
  literalExample(base);
  directItemsRefusesWhatItCannotTrust();
  countersSaturate();
  agreesWithTheListing(base, false);
  vanishedFolder(base);
  if (::geteuid() == 0) {
    std::println("locked folder: skipped, mode 000 does not stop the superuser");
    return 77;
  }
  agreesWithTheListing(base, true);
  std::println("measure_entry_names_test passed");
  return 0;
}
