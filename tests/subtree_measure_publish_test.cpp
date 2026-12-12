// A finished walk reaches the main context when it ends, whatever the publish interval; the interval paces only the
// partial tables of walks still running.
#include "fs/subtree_measure.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <glib.h>
#include <string>
#include <thread>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;
  using luciole::Location;
  using luciole::MeasurePriority;
  using luciole::SubtreeMeasureService;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-measure-publish") {}
  };

  void pumpUntil(const std::function<bool()>& done, std::chrono::seconds limit = std::chrono::seconds(20)) {
    const auto deadline = Clock::now() + limit;
    while (!done()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(Clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  // A folder of `files` files of 10 bytes.
  Location folderOf(const fs::path& path, int files) {
    fs::create_directories(path);
    for (int f = 0; f < files; ++f) {
      std::ofstream(path / std::format("f{}", f)) << "0123456789";
    }
    return Location::fromPath(path.native());
  }

  luciole::MeasureServiceOptions slowTimer(std::size_t workers = 2) {
    luciole::MeasureServiceOptions options;
    options.publishInterval = std::chrono::seconds(10);
    options.workers = workers;
    return options;
  }

  // The final table of a small folder arrives within a second of its walk, not after the 10 s interval.
  void finalTableDoesNotWaitForTheTimer(const Location& tiny) {
    SubtreeMeasureService service(slowTimer());
    int changes = 0;
    service.setChangedCallback([&] { ++changes; });
    const auto started = Clock::now();
    const auto handle = service.request(tiny, MeasurePriority::Current);
    pumpUntil([&] { return handle.done(); }, std::chrono::seconds(5));
    TEST_CHECK(Clock::now() - started < std::chrono::seconds(1));
    TEST_CHECK(handle.table() != nullptr && !handle.table()->partial && handle.table()->records[0].totals.files == 3);
    // Published once: nothing follows for the same walk.
    pumpUntil([&, until = Clock::now() + std::chrono::milliseconds(300)] { return Clock::now() >= until; });
    TEST_CHECK(changes == 1 && handle.done());
  }

  // Walks that end while the main context is busy are delivered together, by one callback.
  void walksEndedTogetherAreOneDispatch(const std::vector<Location>& folders) {
    SubtreeMeasureService service(slowTimer());
    int changes = 0;
    service.setChangedCallback([&] { ++changes; });
    std::vector<luciole::MeasureHandle> handles;
    handles.reserve(folders.size());
    for (const auto& folder : folders) {
      handles.push_back(service.request(folder, MeasurePriority::Current));
    }
    const auto deadline = Clock::now() + std::chrono::seconds(20);
    while (service.status().queued != 0 || service.status().running != 0) { // the main context is not iterated
      TEST_CHECK(Clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(changes == 0);
    pumpUntil([&] { return changes != 0; });
    pumpUntil([&, until = Clock::now() + std::chrono::milliseconds(200)] { return Clock::now() >= until; });
    TEST_CHECK(changes == 1);
    for (const auto& handle : handles) {
      TEST_CHECK(handle.done() && handle.table() != nullptr);
    }
  }

  // A request dropped before its walk ends is never delivered, and its end tells nobody.
  void releasedBeforeItEnds(const Location& tiny) {
    SubtreeMeasureService service(slowTimer(1));
    int changes = 0;
    service.setChangedCallback([&] { ++changes; });
    {
      const auto handle = service.request(tiny, MeasurePriority::Current);
    }
    const auto deadline = Clock::now() + std::chrono::seconds(20);
    while (service.status().queued != 0 || service.status().running != 0) {
      TEST_CHECK(Clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    pumpUntil([until = Clock::now() + std::chrono::milliseconds(200)] { return Clock::now() >= until; });
    TEST_CHECK(changes == 0);
  }

  // A walk that ends while the service is destroyed, and a dispatch left behind, are harmless.
  void endsDuringShutdown(const std::vector<Location>& folders) {
    {
      SubtreeMeasureService service(slowTimer());
      std::vector<luciole::MeasureHandle> handles;
      handles.reserve(folders.size());
      for (const auto& folder : folders) {
        handles.push_back(service.request(folder, MeasurePriority::Current));
      }
    }
    pumpUntil([until = Clock::now() + std::chrono::milliseconds(200)] { return Clock::now() >= until; });
  }
} // namespace

int main() {
  const Scratch scratch;
  const auto tiny = folderOf(scratch.path() / "tiny", 3);
  std::vector<Location> folders;
  folders.reserve(40);
  for (int i = 0; i < 40; ++i) {
    folders.push_back(folderOf(scratch.path() / std::format("many{:02}", i), 2));
  }
  finalTableDoesNotWaitForTheTimer(tiny);
  walksEndedTogetherAreOneDispatch(folders);
  releasedBeforeItEnds(tiny);
  endsDuringShutdown(folders);
  return 0;
}
