// The source that answers folder totals from the Workbench cache, called from worker threads while the main context is
// pumped, on real temporary trees: the answer follows the rule of `du` (a file with several names once), a folder the
// cache records costs no walk of its own, folders under one parent are measured once, a folder the cache cannot answer
// gets one walk of its own, a call ends when it is cancelled or the source is closed, and what the source cannot answer
// is declined.
#include "fs/folder_totals_walk.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <limits>
#include <sys/stat.h>
#include <thread>
#include <vector>

namespace {
  using namespace luciole;
  using namespace luciole::test::shared;
  constexpr auto kMost = std::numeric_limits<std::size_t>::max();

  // child: a file with a second name, a symlink, a folder with a file and a fifo.
  void childTree(const fs::path& child) {
    put(child / "x", 100);
    fs::create_hard_link(child / "x", child / "y");
    fs::create_symlink("x", child / "ln");
    put(child / "sub" / "z", 7);
    TEST_CHECK(::mkfifo((child / "pipe").c_str(), 0600) == 0);
  }

  void expectChild(const FolderTotalsSnapshot& answer) {
    TEST_CHECK(answer.phase == FolderTotalsPhase::Complete);
    TEST_CHECK(answer.bytes == 100 + 1 + 7); // x once, the link's own length, z
    TEST_CHECK(answer.files == 2);           // x and z
    TEST_CHECK(answer.folders == 1 && answer.links == 1 && answer.other == 1);
    TEST_CHECK(answer.unavailable == 0 && answer.changed == 0 && !answer.limited && !answer.overflow);
    TEST_CHECK(!answer.partial());
  }

  // An exact folder is answered by the rule of `du`, which a walk of its own does not follow.
  void exactFolderFollowsDu(const fs::path& base) {
    const auto root = base / "du";
    childTree(root / "child");
    Gate gate;
    Rig rig(gate);
    const auto row = rowOf(root / "child");
    Call call(row);
    const auto answer = call.wait();
    TEST_CHECK(answer.has_value());
    expectChild(*answer);
    const auto upstream = walkFolderTotals({row}, {}, [](const auto&) {}, {});
    TEST_CHECK(upstream.bytes != answer->bytes);
    TEST_CHECK(rig.cache.tables() == 1 && rig.source->waiting() == 0);
  }

  // A child of a measured parent is answered from the parent's table, with no entry of its own.
  void recordedChildNeedsNoWalk(const fs::path& base) {
    const auto root = base / "recorded";
    childTree(root / "child");
    put(root / "other" / "f", 5);
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    TEST_CHECK(rig.cache.tables() == 1);
    Call call(rowOf(root / "child"));
    const auto answer = call.wait();
    TEST_CHECK(answer.has_value());
    expectChild(*answer);
    TEST_CHECK(rig.cache.tables() == 1);
  }

  // A child folded into the remainder of its parent's record is answered from the list of folded folders.
  void foldedChildNeedsNoWalk(const fs::path& base) {
    const auto root = base / "folded";
    childTree(root / "child");
    put(root / "big1" / "f", 5000);
    put(root / "big2" / "f", 6000);
    Gate gate;
    auto options = serviceOptions(gate, kMost);
    options.walk.childCap = 2; // the two larger folders stay records; child is folded
    SubtreeMeasureService service(options);
    MeasureCache cache(service);
    auto source = SharedFolderTotals::make(cache, kMost);
    installFolderTotalsSource(source);
    settle(cache, root);
    const auto found = cache.find(Location::fromPath(root.native()));
    TEST_CHECK(found.entry()->folded != nullptr && found.entry()->folded->find("child") != nullptr);
    {
      Call call(rowOf(root / "child"));
      const auto answer = call.wait();
      TEST_CHECK(answer.has_value());
      expectChild(*answer);
    }
    TEST_CHECK(cache.tables() == 1);
    removeFolderTotalsSource(source.get());
    source->close();
  }

  // Two children of a parent that is being walked wait for its table and then leave exactly one table.
  void childrenShareTheParentsWalk(const fs::path& base) {
    const auto root = base / "share";
    childTree(root / "a");
    childTree(root / "b");
    Gate gate;
    Rig rig(gate);
    gate.armed = true;
    const auto parent = Location::fromPath(root.native());
    auto walking = rig.cache.measure(parent, MeasurePriority::Current);
    const auto lease = rig.cache.lease(parent);
    pumpUntil([&] { return gate.heldNow() > 0; });
    Call first(rowOf(root / "a"));
    Call second(rowOf(root / "b"));
    pumpFor(std::chrono::milliseconds(200));
    TEST_CHECK(!first.done() && !second.done() && rig.source->waiting() == 2);
    gate.release();
    const auto a = first.wait();
    const auto b = second.wait();
    TEST_CHECK(a.has_value() && b.has_value());
    expectChild(*a);
    expectChild(*b);
    TEST_CHECK(rig.cache.tables() == 1);
  }

  // A child the walk of its parent held back gets one walk of its own.
  void heldChildIsWalkedOnce(const fs::path& base) {
    const auto root = base / "held";
    childTree(root / "child");
    put(root / "child" / "sub" / "z2", 3); // below the root's own entries, which the limit does not count
    put(root / "child" / "sub" / "z3", 3);
    put(root / "other" / "f", 5);
    Gate gate;
    Rig rig(gate, 1);
    settle(rig.cache, root);
    const auto* top = rig.cache.find(Location::fromPath(root.native())).entry();
    TEST_CHECK(top != nullptr && top->flags.truncated);
    Call call(rowOf(root / "child"), 1);
    const auto answer = call.wait();
    TEST_CHECK(answer.has_value());
    TEST_CHECK(answer->folders == 1 && answer->files < 4);
    TEST_CHECK(answer->limited); // three files below the folder's own entries, a limit of one
    TEST_CHECK(rig.cache.tables() == 2);
    // The second ask is served from that table.
    Call again(rowOf(root / "child"), 1);
    TEST_CHECK(again.wait().has_value() && rig.cache.tables() == 2);
  }

  // A child touched since its parent was walked fails the stamp match and is walked again, by itself.
  void touchedChildIsWalkedAgain(const fs::path& base) {
    const auto root = base / "touched";
    childTree(root / "child");
    put(root / "other" / "f", 5);
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    std::this_thread::sleep_for(std::chrono::milliseconds(30)); // past the clock's tick
    put(root / "child" / "added", 50);
    const auto row = rowOf(root / "child");
    Call call(row);
    const auto answer = call.wait();
    TEST_CHECK(answer.has_value() && answer->bytes == 100 + 1 + 7 + 50 && answer->files == 3);
    TEST_CHECK(rig.cache.tables() == 2);
    // The parent's table is untouched, still the older number, and not marked.
    TEST_CHECK(!rig.cache.own(Location::fromPath(root.native())).stale);
    // The child's own table fails the match too once the folder changes again.
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    put(root / "child" / "added-too", 5);
    Call later(rowOf(root / "child"));
    const auto next = later.wait();
    TEST_CHECK(next.has_value() && next->bytes == 100 + 1 + 7 + 50 + 5 && next->files == 4);
    TEST_CHECK(rig.cache.tables() == 2);
  }

  // A cancelled call returns within a second, its walk stops and nothing is left waiting.
  void cancelDuringAGatedWalk(const fs::path& base) {
    const auto root = base / "cancel";
    childTree(root / "child");
    put(root / "other" / "f", 5);
    Gate gate;
    Rig rig(gate, 1);
    settle(rig.cache, root);
    gate.armed = true;
    Call call(rowOf(root / "child"));
    pumpUntil([&] { return gate.heldNow() > 0; });
    TEST_CHECK(rig.service.status().running == 1);
    const auto before = std::chrono::steady_clock::now();
    call.cancel();
    const auto answer = call.wait();
    TEST_CHECK(std::chrono::steady_clock::now() - before < std::chrono::seconds(1));
    TEST_CHECK(answer.has_value() && answer->phase == FolderTotalsPhase::Cancelled);
    pumpUntil([&] { return rig.source->waiting() == 0; });
    gate.release();
    pumpUntil([&] { return rig.service.status().running == 0 && rig.service.status().queued == 0; });
    const auto found = rig.cache.own(Location::fromPath((root / "child").native()));
    TEST_CHECK(found.entry() == nullptr || !found.measuring); // the walk stopped with its lease
  }

  // Trash, other protocols, links, several rows and no source are all left to the walk.
  void declined(const fs::path& base) {
    const auto root = base / "declined";
    childTree(root / "child");
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    auto trash = rowOf(root / "child");
    trash.place = Location::fromUri("trash:///");
    trash.name = {};
    TEST_CHECK(!Call(trash).wait().has_value());
    auto remote = rowOf(root / "child");
    remote.place = Location::fromUri("sftp://example.invalid/home");
    TEST_CHECK(!Call(remote).wait().has_value());
    fs::create_symlink(root / "child", root / "link");
    TEST_CHECK(!Call(rowOf(root / "link")).wait().has_value());
    TEST_CHECK(!Call(rowOf(root / "child" / "x")).wait().has_value());
    const std::vector two{rowOf(root / "child"), rowOf(root / "child" / "sub")};
    const auto token = CancelToken{};
    TEST_CHECK(!detail::sharedFolderTotals(two, token, kMost, [](const auto&) {}).has_value());
    removeFolderTotalsSource(rig.source.get());
    TEST_CHECK(!Call(rowOf(root / "child")).wait().has_value());
    TEST_CHECK(rig.cache.tables() == 1);
  }

  // The limit cut an answer: a caller that counts more is left to its own walk, one that counts as little is served.
  void limitCutAnswers(const fs::path& base) {
    const auto root = base / "limit";
    for (int i = 0; i < 6; ++i) {
      put(root / "child" / "sub" / std::format("f{}", i), 10); // below the folder's own entries, which no limit counts
    }
    put(root / "other" / "f", 5);
    Gate gate;
    Rig rig(gate, 2);
    settle(rig.cache, root);
    TEST_CHECK(!Call(rowOf(root / "child"), kMost).wait().has_value());
    const auto served = Call(rowOf(root / "child"), 2).wait();
    TEST_CHECK(served.has_value() && served->limited && served->partial());
    // An exact answer is served whatever the caller's limit.
    const auto exact = Call(rowOf(root / "other"), kMost).wait();
    TEST_CHECK(exact.has_value() && exact->files == 1 && !exact->limited);
  }

  // Closing the source ends a waiting call without an answer, and calls after it are declined.
  void closingEndsWaitingCalls(const fs::path& base) {
    const auto root = base / "close";
    childTree(root / "a");
    childTree(root / "b");
    Gate gate;
    auto rig = std::make_unique<Rig>(gate);
    gate.armed = true;
    const auto parent = Location::fromPath(root.native());
    (void)rig->cache.measure(parent, MeasurePriority::Current);
    const auto lease = rig->cache.lease(parent);
    pumpUntil([&] { return gate.heldNow() > 0; });
    Call first(rowOf(root / "a"));
    Call second(rowOf(root / "b"));
    pumpUntil([&] { return rig->source->waiting() == 2; });
    const auto before = std::chrono::steady_clock::now();
    rig->source->close();
    TEST_CHECK(rig->source->waiting() == 0);
    TEST_CHECK(!first.wait().has_value() && !second.wait().has_value());
    TEST_CHECK(std::chrono::steady_clock::now() - before < std::chrono::seconds(1));
    TEST_CHECK(!Call(rowOf(root / "a")).wait().has_value());
    // The cache goes while handed-over work may still be queued on the main context: nothing touches it.
    Call late(rowOf(root / "a"));
    const auto source = rig->source;
    gate.release();
    pumpFor(std::chrono::milliseconds(50));
    rig.reset();
    pumpFor(std::chrono::milliseconds(200));
    TEST_CHECK(!late.wait().has_value());
    TEST_CHECK(source->waiting() == 0);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("shared-folder-totals");
  const auto& base = folder.path();
  exactFolderFollowsDu(base);
  recordedChildNeedsNoWalk(base);
  foldedChildNeedsNoWalk(base);
  childrenShareTheParentsWalk(base);
  heldChildIsWalkedOnce(base);
  touchedChildIsWalkedAgain(base);
  cancelDuringAGatedWalk(base);
  declined(base);
  limitCutAnswers(base);
  closingEndsWaitingCalls(base);
  return 0;
}
