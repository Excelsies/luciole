#include "own_picture_support.h"

#include <print>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

// A reader that runs out of memory under the helper's limit ends in the sentence for a picture too large, not in an
// exception or a crash. Not run under AddressSanitizer, which needs more address space than the limit allows.
namespace {
  using namespace luciole::test::own;

  // A Sun raster of 8000 by 8000 pixels of 8 bits, run-length coded: 262,144 groups of three bytes that each make 256,
  // which the file's 768 KiB can hold, and 256 MiB of pixels that a limit of 160 MiB cannot.
  Bytes bigSun() {
    Bytes out;
    be32(out, 0x59A66A95);
    be32(out, 8000);
    be32(out, 8000);
    be32(out, 8);
    be32(out, 0);
    be32(out, 2);
    be32(out, 0);
    be32(out, 0);
    for (std::size_t group = 0; group < 250'000; ++group) {
      out.insert(out.end(), {0x80, 0xFF, static_cast<std::uint8_t>(group)});
    }
    return out;
  }

  [[maybe_unused]] int decodeUnderTheLimit() {
    const Bytes bytes = bigSun();
    constexpr rlim_t kLimit = 160ULL << 20;
    const rlimit limit{kLimit, kLimit};
    if (setrlimit(RLIMIT_DATA, &limit) != 0) {
      return 3;
    }
    try {
      const auto image = luciole::decodeRasterImage(bytes, 64, 64'000'000, nullptr, "image/x-cmu-raster", true);
      return !image && luciole::imageFailureOf(image.error()) == luciole::ImageFailure::TooLarge ? 0 : 4;
    } catch (...) {
      return 2;
    }
  }
} // namespace

int main() {
#ifdef __SANITIZE_ADDRESS__
  std::println("own-picture-limits: skipped under AddressSanitizer");
  return 0;
#else
  std::fflush(nullptr);
  const pid_t child = fork();
  TEST_CHECK(child >= 0);
  if (child == 0) {
    _exit(decodeUnderTheLimit());
  }
  int status = 0;
  TEST_CHECK(waitpid(child, &status, 0) == child);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    std::println(stderr, "the decode under the limit ended with status {}", status);
  }
  TEST_CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
  std::println("own-picture-limits: all checks passed");
  return 0;
#endif
}
