#include "thumbnail_cache_rig.h"
#include "thumbnails/thumbnail_service.h"
#include "thumbnails/thumbnail_worker.h"

#include <print>
#include <span>
#include <string_view>
#include <vector>

// Pictures and clips made with ffmpeg and read by the real helpers; without ffmpeg the program is skipped.
namespace {
  using namespace luciole::test::thumbcache;
  // The exit status meson reads as a skipped test.
  constexpr int kSkipExitCode = 77;

  // The poster of a file played by its name is kept under the entry as listed, so a lookup with that entry finds it,
  // and a sync of the folder that changed nothing keeps it.
  void aNamedVideosPosterIsKeptUnderItsRealEntry() {
    Folder folder;
    Pump pump;
    const auto clip = folder.root / "clip.mp4";
    command(
        {"ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", "color=c=red:s=96x48:d=0.2", "-threads", "1", "-c:v",
         "mpeg4", clip.native()}
    );
    fs::rename(clip, folder.root / "clip.mxf");
    luciole::DirectorySession session;
    session.open(luciole::Location::fromPath(folder.root.native()));
    pump.until([&] { return session.snapshot().status != luciole::DirectoryStatus::Loading; });
    const luciole::DirectoryEntry* entry = nullptr;
    for (const auto& candidate : session.snapshot().entries) {
      entry = candidate.name == "clip.mxf" ? &candidate : entry;
    }
    TEST_CHECK(entry != nullptr && entry->contentType && entry->contentType->starts_with("application/"));
    luciole::ThumbnailService service;
    const auto poster = service.request(*entry, 256, true, luciole::ThumbnailPurpose::Preview);
    TEST_CHECK(poster != nullptr);
    pump.until([&] { return poster->ready; });
    TEST_CHECK(poster->pixels != nullptr);
    TEST_CHECK(service.prepared(*entry) == poster);
    service.synchronizeSources(session.snapshot());
    TEST_CHECK(service.prepared(*entry) == poster);
  }

  void makeClip(const fs::path& clip) {
    command(
        {"ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", "color=c=red:s=96x48:d=0.2", "-threads", "1", "-c:v",
         "mpeg4", clip.native()}
    );
  }

  // A video preview frame is a clean, uncached picture: once the view lets go of it, the service frees it at the next
  // frame instead of keeping it for the idle period.
  void aReleasedVideoPreviewFrameIsFreedAtOnce() {
    Folder folder;
    Pump pump;
    makeClip(folder.root / "clip.mp4");
    const auto entry = entryNamed(folder, pump, "clip.mp4");
    luciole::ThumbnailService service;
    {
      const auto poster = service.request(entry, 1024, true, luciole::ThumbnailPurpose::Preview);
      TEST_CHECK(poster != nullptr);
      pump.until([&] { return poster->ready; });
      TEST_CHECK(poster->pixels != nullptr);
      service.endFrame();
      TEST_CHECK(service.reservedBytes() > 0); // still shown: still held
    }
    service.endFrame();
    TEST_CHECK(service.reservedBytes() == 0);
  }

  // A picture whose pixels do not fit the helper's memory is told as too large, not as damaged: the helper dies
  // reading it, and how the loader words that is not what the verdict may rest on. WebP's loader says "i/o error",
  // BMP's "out of memory".
  void aPictureThatStarvesTheHelperIsTooLarge(const std::string& name) {
    Folder folder;
    Pump pump;
    const auto big = folder.root / name;
    command(
        {"ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", "color=c=gray:s=14000x14000", "-frames:v", "1",
         big.native()}
    );
    const auto entry = entryNamed(folder, pump, name);
    luciole::ThumbnailService service;
    // The BMP is larger than the default encoded-size cap, which would refuse it before any loader runs.
    auto options = luciole::ThumbnailOptions{};
    options.maxFileMiB = 1024;
    service.setOptions(options);
    const auto picture = service.request(entry, 1024, true, luciole::ThumbnailPurpose::Preview);
    TEST_CHECK(picture != nullptr);
    pump.until([&] { return picture->ready; }, 60s);
    TEST_CHECK(picture->pixels == nullptr);
    TEST_CHECK(picture->failure == luciole::ImageFailure::TooLarge);
  }
} // namespace

int main(int argc, char** argv) {
  std::vector<std::string_view> args;
  for (int i = 1; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    return luciole::runThumbnailWorker(std::span(args).subspan(1));
  }
  if (!hasFfmpeg()) {
    std::println("skipped: ffmpeg is not installed");
    return kSkipExitCode;
  }
  aNamedVideosPosterIsKeptUnderItsRealEntry();
  aReleasedVideoPreviewFrameIsFreedAtOnce();
  aPictureThatStarvesTheHelperIsTooLarge("big.webp");
  aPictureThatStarvesTheHelperIsTooLarge("big.bmp");
  std::println("thumbnail-cache-media: all checks passed");
  return 0;
}
