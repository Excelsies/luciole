#include "workbench_view_rig.h"

#include <chrono>
#include <cstddef>
#include <format>
#include <print>

// A column ahead that lists more files than the session keeps facts for: once its rows are shown, frames with no
// input start no facts work and leave the lookahead no notification.
namespace {
  using namespace luciole;
  using namespace luciole::test::view;

  constexpr std::size_t kFiles = 3000; // above the session's 1,024 kept facts
  constexpr auto kQuiet = std::chrono::seconds(1);
  constexpr auto kDeadline = std::chrono::seconds(20);
  constexpr auto kWatch = std::chrono::seconds(5);

  struct Counts {
    std::size_t frames = 0;
    std::uint64_t notifications = 0;
  };

  // wide/many is the heavier folder, so the first column ahead lists it: kFiles one-byte files and the folders
  // heavy and light, of which heavy is the one the second column lists. wide/few holds one file.
  void build(Rig& rig) {
    const auto many = rig.fixture.root / "wide" / "many";
    fs::create_directories(many);
    for (std::size_t i = 0; i < kFiles; ++i) {
      Fixture::write(many / std::format("f{:04}", i), 1);
    }
    Fixture::write(many / "heavy" / "h.bin", 5000);
    Fixture::write(many / "light" / "l.bin", 10);
    Fixture::write(rig.fixture.root / "wide" / "few" / "x", 1);
  }

  // Frames until the lookahead has sent no notification for kQuiet; fails at kDeadline, as a column that never
  // goes quiet does.
  Counts quiet(Rig& rig) {
    Counts counts;
    const auto deadline = Clock::now() + kDeadline;
    auto seen = rig.lookahead.serial();
    auto since = Clock::now();
    while (Clock::now() - since < kQuiet) {
      TEST_CHECK(Clock::now() < deadline);
      rig.pump.once();
      rig.animations.tick(16);
      rig.frame();
      ++counts.frames;
      if (rig.lookahead.serial() != seen) {
        seen = rig.lookahead.serial();
        since = Clock::now();
        ++counts.notifications;
      }
    }
    return counts;
  }

  Counts run(Rig& rig, std::chrono::seconds length) {
    Counts counts;
    const auto before = rig.lookahead.serial();
    const auto end = Clock::now() + length;
    while (Clock::now() < end) {
      rig.pump.once();
      rig.animations.tick(16);
      rig.frame();
      ++counts.frames;
    }
    counts.notifications = rig.lookahead.serial() - before;
    return counts;
  }

  void rowsStillMarked(Rig& rig) {
    const auto* heavy = rig.columnRow(0, "heavy");
    const auto* light = rig.columnRow(0, "light");
    TEST_CHECK(heavy != nullptr && heavy->share().has_value() && heavy->marks().followed);
    TEST_CHECK(light != nullptr && light->share().has_value() && !light->marks().followed);
  }
} // namespace

int main() {
  Rig rig;
  build(rig);
  rig.resize(1900, 900);
  rig.open("wide");
  rig.settle();
  rig.until([&rig] {
    return rig.lookahead.count() >= 2
        && rig.lookahead.model(0).snapshot().status == DirectoryStatus::Ready
        && rig.lookahead.model(0).rows().size() == kFiles + 2
        && rig.lookahead.model(1).snapshot().status == DirectoryStatus::Ready;
  });
  rowsStillMarked(rig);
  const auto settled = quiet(rig);
  const auto watched = run(rig, kWatch);
  std::println(
      "settling: {} frames, {} notifications; watching: {} frames, {} notifications", settled.frames,
      settled.notifications, watched.frames, watched.notifications
  );
  TEST_CHECK(watched.notifications == 0);
  rowsStillMarked(rig);
  std::println("workbench columns facts checks passed");
  return 0;
}
