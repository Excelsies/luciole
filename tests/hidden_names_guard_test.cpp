// The .hidden file of a folder is read the same guarded way by the listing, countFolderItems() and the measure walk:
// a pipe or a folder named .hidden reads as no names and blocks nothing, a file over the size cap reads as no names,
// and an ordinary file hides the names it lists in all three.
#include "fs/file_query.h"
#include "fs/folder_item_count.h"
#include "fs/native_listing.h"
#include "fs/subtree_measure_walk.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <print>
#include <string>
#include <sys/stat.h>
#include <thread>

namespace {
  namespace fs = std::filesystem;
  using luciole::FolderItemRules;

  constexpr std::size_t kCap = 1024 * 1024; // the largest .hidden file that is read
  constexpr auto kDeadline = std::chrono::seconds(20);

  void writeFile(const fs::path& path, const std::string& text = "x") {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
    TEST_CHECK(out.good());
  }

  // Runs `work` on a thread of its own and fails the test when it does not return in time, so a read that blocks
  // fails instead of hanging the suite. A blocked thread is left behind; the failed check ends the process.
  template <typename Work> auto within(Work work) {
    using Result = decltype(work());
    auto promise = std::make_shared<std::promise<Result>>();
    auto future = promise->get_future();
    std::thread([promise, work = std::move(work)] { promise->set_value(work()); }).detach();
    TEST_CHECK(future.wait_for(kDeadline) == std::future_status::ready);
    return future.get();
  }

  luciole::MeasureNames walked(const fs::path& root, std::uint64_t& items) {
    const auto table =
        within([root] { return luciole::measureSubtree(luciole::Location::fromPath(root.native()), {}); });
    TEST_CHECK(!table.error && !table.records.empty());
    items = table.records[0].totals.items;
    return table.records[0].names;
  }

  std::uint64_t counted(const fs::path& folder, FolderItemRules rules) {
    luciole::DirectoryEntry row{
        .place = luciole::Location::fromPath(folder.native()), .name = {}, .size = {}, .modifiedSeconds = {}
    };
    const auto facts = luciole::readFileDetails(row.location(), {});
    row.type = facts.type;
    row.setIdentity(facts.identity);
    return within([row, rules] { return luciole::countFolderItems(row, rules, {}); }).items;
  }

  bool listedHidden(const fs::path& folder, const std::string& name) {
    const auto listing = within([folder] { return luciole::listNativeFolder(folder.native(), 0, nullptr); });
    TEST_CHECK(!listing.unsupported);
    for (const auto& entry : listing.entries) {
      if (entry.name == name) {
        return entry.hidden;
      }
    }
    TEST_CHECK(false);
    return false;
  }

  // Names a and b and the .hidden entry itself: three names, one hidden by its dot.
  void expectNoNamesRead(const fs::path& root) {
    std::uint64_t items = 0;
    const auto names = walked(root, items);
    TEST_CHECK(items == 3);
    TEST_CHECK(names.hidden == 1);
    TEST_CHECK(counted(root, {.hidden = false, .backups = true}) == 2);
    TEST_CHECK(!listedHidden(root, "b"));
  }

  void aPipeNamedHiddenReadsAsNoNames(const fs::path& base) {
    const auto root = base / "pipe";
    writeFile(root / "a");
    writeFile(root / "b");
    TEST_CHECK(::mkfifo((root / ".hidden").c_str(), 0600) == 0);
    expectNoNamesRead(root);
  }

  void aFolderNamedHiddenReadsAsNoNames(const fs::path& base) {
    const auto root = base / "folder";
    writeFile(root / "a");
    writeFile(root / "b");
    fs::create_directories(root / ".hidden" / "b");
    expectNoNamesRead(root);
  }

  // The cap itself is read; a byte more reads as no names.
  void aFileOverTheCapReadsAsNoNames(const fs::path& base) {
    const std::string head = "b\n";
    const auto atCap = base / "at-cap";
    writeFile(atCap / "a");
    writeFile(atCap / "b");
    writeFile(atCap / ".hidden", head + std::string(kCap - head.size(), 'x'));
    std::uint64_t items = 0;
    TEST_CHECK(walked(atCap, items).hidden == 2); // .hidden and b
    TEST_CHECK(counted(atCap, {.hidden = false, .backups = true}) == 1);
    TEST_CHECK(listedHidden(atCap, "b"));

    const auto over = base / "over-cap";
    writeFile(over / "a");
    writeFile(over / "b");
    writeFile(over / ".hidden", head + std::string(kCap - head.size() + 1, 'x'));
    expectNoNamesRead(over);
  }

  void anOrdinaryFileStillHidesItsNames(const fs::path& base) {
    const auto root = base / "ordinary";
    writeFile(root / "a");
    writeFile(root / "b");
    writeFile(root / ".hidden", "b\n");
    std::uint64_t items = 0;
    const auto names = walked(root, items);
    TEST_CHECK(items == 3);
    TEST_CHECK(names.hidden == 2); // .hidden and b
    TEST_CHECK(counted(root, {.hidden = false, .backups = true}) == 1);
    TEST_CHECK(counted(root, {.hidden = true, .backups = true}) == 3);
    TEST_CHECK(listedHidden(root, "b"));
    TEST_CHECK(!listedHidden(root, "a"));
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("hidden-names-guard");
  const auto& base = folder.path();
  aPipeNamedHiddenReadsAsNoNames(base);
  aFolderNamedHiddenReadsAsNoNames(base);
  aFileOverTheCapReadsAsNoNames(base);
  anOrdinaryFileStillHidesItsNames(base);
  std::println("hidden_names_guard_test passed");
  return 0;
}
