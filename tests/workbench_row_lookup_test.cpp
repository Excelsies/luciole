#include "workbench_session_rig.h"

#include <cstddef>
#include <format>
#include <print>

// Finding a location's row in a listing that holds more files than the session keeps facts for asks for no facts.
namespace {
  using namespace luciole;
  using namespace luciole::test;

  constexpr std::size_t kFiles = 3000; // above the session's 1,024 kept facts
  constexpr std::size_t kRounds = 300; // 5 ms each, time for any facts batch to finish

  std::size_t knownFacts(const DirectoryModel& model) {
    std::size_t known = 0;
    for (const auto id : model.rows()) {
      known += model.knownEntry(id) != nullptr ? 1 : 0;
    }
    return known;
  }

  void lookupAsksForNoFacts() {
    Rig rig;
    const auto many = rig.fixture.root / "many";
    fs::create_directories(many);
    for (std::size_t i = 0; i < kFiles; ++i) {
      std::ofstream(many / std::format("f{:04}", i)) << "x";
    }
    std::ofstream(many / ".hidden") << "x";
    rig.browser.open(rig.fixture.at("many"));
    rig.until([&rig] {
      const auto& snapshot = rig.browser.model().snapshot();
      return snapshot.status == DirectoryStatus::Ready && rig.browser.model().rows().size() == kFiles;
    });
    const auto& model = rig.browser.model();
    for (std::size_t round = 0; round < kRounds; ++round) {
      rig.once();
    }
    TEST_CHECK(knownFacts(model) == 0);

    const auto last = rowOf(model, rig.fixture.at("many/f2999"));
    TEST_CHECK(last && model.location(*last) == rig.fixture.at("many/f2999"));
    TEST_CHECK(!rowOf(model, rig.fixture.at("many/f3000")));
    TEST_CHECK(rowIndexOf(model, rig.fixture.at("many/f0007")) == std::optional<std::size_t>(7));
    TEST_CHECK(!rowOf(model, rig.fixture.at("many/.hidden"))); // hidden rows are not rows

    // Reversed, the last name is the first row.
    rig.browser.model().setSort({.descending = true, .directoriesFirst = false});
    TEST_CHECK(rowIndexOf(model, rig.fixture.at("many/f2999")) == std::optional<std::size_t>(0));
    TEST_CHECK(rowIndexOf(model, rig.fixture.at("many/f0007")) == std::optional<std::size_t>(kFiles - 1 - 7));

    rig.browser.model().setFilter(FilterOptions{.showHidden = true, .text = {}, .showBackups = true});
    TEST_CHECK(rowOf(model, rig.fixture.at("many/.hidden")).has_value());
    for (std::size_t round = 0; round < kRounds; ++round) {
      rig.once();
    }
    const auto known = knownFacts(model);
    std::println("facts known after the lookups: {} of {} rows", known, kFiles);
    TEST_CHECK(known == 0);
  }

  // Two Recent items stand for one file: the lookup answers with the one listed first, whichever way the list sorts.
  void firstRowOfTwoItemsForOneFile() {
    DirectoryModel model;
    DirectorySnapshot data;
    data.generation = 1;
    data.location = Location::recent();
    data.status = DirectoryStatus::Ready;
    const auto file = Location::fromPath("/recent-lookup-test/report.txt");
    std::vector<DirectoryEntry> items;
    for (const EntryId id : {EntryId{10}, EntryId{11}}) {
      DirectoryEntry item;
      item.id = id;
      item.place = Location::fromUri(std::format("recent:///r{}", id));
      item.name = std::format("r{}", id);
      item.type = FileType::Regular;
      item.setShortcutTarget(file);
      items.push_back(std::move(item));
    }
    data.entries = std::move(items);
    TEST_CHECK(model.applySnapshot(std::move(data)));
    TEST_CHECK(rowOf(model, file) == std::optional<EntryId>(10));
    model.setSort({.descending = true, .directoriesFirst = false});
    TEST_CHECK(rowOf(model, file) == std::optional<EntryId>(11));
    TEST_CHECK(!rowOf(model, Location::fromPath("/recent-lookup-test/other.txt")));
  }
} // namespace

int main() {
  lookupAsksForNoFacts();
  firstRowOfTwoItemsForOneFile();
  std::println("workbench row lookup checks passed");
  return 0;
}
