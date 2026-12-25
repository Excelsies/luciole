#include "temp_folder.h"
#include "test_check.h"
#include "thumbnails/preview_frames.h"

#include <cstdint>
#include <fcntl.h>
#include <fstream>
#include <print>
#include <unistd.h>
#include <vector>

// The keep rules of the small cache of video preview frames: how many and how big, and what counts as the same file.
namespace {
  using luciole::PreviewFrames;

  PreviewFrames::Key keyN(int n) {
    return PreviewFrames::Key{1, static_cast<ino_t>(n), 100, timespec{10, 0}, timespec{10, 0}, 1024};
  }
  std::vector<std::uint8_t> bytesOf(std::size_t size, std::uint8_t fill = 7) {
    return std::vector<std::uint8_t>(size, fill);
  }

  void onlyTheNewestThreeFramesAreKept() {
    PreviewFrames frames;
    for (int n = 1; n <= 4; ++n) {
      frames.add(keyN(n), bytesOf(100));
    }
    TEST_CHECK(!frames.find(keyN(1)));
    TEST_CHECK(frames.find(keyN(2)) && frames.find(keyN(3)) && frames.find(keyN(4)));
    TEST_CHECK(frames.bytes() == 300);
  }

  void aFoundFrameIsTheNewestAndOutlivesOlderOnes() {
    PreviewFrames frames;
    frames.add(keyN(1), bytesOf(10));
    frames.add(keyN(2), bytesOf(10));
    frames.add(keyN(3), bytesOf(10));
    TEST_CHECK(frames.find(keyN(1)));
    frames.add(keyN(4), bytesOf(10)); // the oldest now is 2
    TEST_CHECK(frames.find(keyN(1)) && !frames.find(keyN(2)));
  }

  void framesAreKeptWithinEightMiB() {
    constexpr std::size_t kMiB = 1024U * 1024U;
    PreviewFrames frames;
    frames.add(keyN(1), bytesOf(5 * kMiB));
    frames.add(keyN(2), bytesOf(4 * kMiB)); // 9 MiB together: the older one goes
    TEST_CHECK(!frames.find(keyN(1)) && frames.find(keyN(2)));
    TEST_CHECK(frames.bytes() == 4 * kMiB);
    frames.add(keyN(3), bytesOf(8 * kMiB + 1)); // too large alone: not kept, nothing else lost
    TEST_CHECK(!frames.find(keyN(3)) && frames.find(keyN(2)));
    frames.add(keyN(4), bytesOf(8 * kMiB));
    TEST_CHECK(frames.find(keyN(4)) && !frames.find(keyN(2)) && frames.bytes() == 8 * kMiB);
    frames.add(keyN(5), {});
    TEST_CHECK(!frames.find(keyN(5)));
  }

  void clearDropsEverything() {
    PreviewFrames frames;
    frames.add(keyN(1), bytesOf(10));
    frames.clear();
    TEST_CHECK(frames.bytes() == 0 && !frames.find(keyN(1)));
  }

  void anyChangeOfTheFileOrSideIsAMiss() {
    PreviewFrames frames;
    const auto base = keyN(1);
    frames.add(base, bytesOf(10));
    auto other = base;
    other.size = 101;
    TEST_CHECK(!frames.find(other));
    other = base;
    other.modified.tv_nsec = 1;
    TEST_CHECK(!frames.find(other));
    other = base;
    other.changed.tv_nsec = 1;
    TEST_CHECK(!frames.find(other));
    other = base;
    other.inode = 9;
    TEST_CHECK(!frames.find(other));
    other = base;
    other.side = 512;
    TEST_CHECK(!frames.find(other));
    TEST_CHECK(frames.find(base));
  }

  // A real file: appending to it changes the key keyOf reads from the open descriptor.
  void aFileThatGrewHasAnotherKey() {
    luciole::test::TempFolder temp{"luciole-preview-frames"};
    const auto path = temp.path() / "clip";
    std::ofstream(path) << "abc";
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    TEST_CHECK(fd >= 0);
    const auto before = PreviewFrames::keyOf(fd, 1024);
    TEST_CHECK(before && PreviewFrames::keyOf(fd, 1024) == before);
    std::ofstream(path, std::ios::app) << "def";
    const auto after = PreviewFrames::keyOf(fd, 1024);
    ::close(fd);
    TEST_CHECK(after && !(*after == *before) && after->size == 6);
    TEST_CHECK(!PreviewFrames::keyOf(-1, 1024));
  }
} // namespace

int main() {
  onlyTheNewestThreeFramesAreKept();
  aFoundFrameIsTheNewestAndOutlivesOlderOnes();
  framesAreKeptWithinEightMiB();
  clearDropsEverything();
  anyChangeOfTheFileOrSideIsAMiss();
  aFileThatGrewHasAnotherKey();
  std::println("preview-frames: all checks passed");
  return 0;
}
