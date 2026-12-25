#include "thumbnail_cache_rig.h"
#include "thumbnails/preview_frames.h"
#include "thumbnails/thumbnail_provider.h"
#include "thumbnails/thumbnail_service.h"
#include "thumbnails/thumbnail_worker.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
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

  // Counts the runs of the real ffmpeg and ffprobe: wrappers first on the PATH log each call, then run the program.
  struct CountedHelpers {
    fs::path log;
    std::string path = std::getenv("PATH") ? std::getenv("PATH") : "";
    // With `touched`, each run first changes that file, as a writer would while the preview is being made.
    explicit CountedHelpers(const fs::path& root, const fs::path& touched = {}) : log(root / "helper-runs.log") {
      const auto bin = root / "bin";
      fs::create_directory(bin);
      for (const std::string name : {"ffmpeg", "ffprobe"}) {
        const luciole::GString real(g_find_program_in_path(name.c_str()));
        TEST_CHECK(real != nullptr);
        const auto wrapper = bin / name;
        std::ofstream(wrapper)
            << "#!/bin/sh\necho "
            << name
            << " >> '"
            << log.native()
            << "'\n"
            << (touched.empty() ? "" : "touch '" + touched.native() + "'\n")
            << "exec '"
            << real.get()
            << "' \"$@\"\n";
        fs::permissions(wrapper, fs::perms::owner_all);
      }
      ::setenv("PATH", (bin.native() + ":" + path).c_str(), 1);
    }
    ~CountedHelpers() { ::setenv("PATH", path.c_str(), 1); }
    std::size_t runs() const {
      std::ifstream in(log);
      return static_cast<std::size_t>(std::count(std::istreambuf_iterator<char>(in), {}, '\n'));
    }
  };

  // The frame of a video preview, made once the view has let go of the earlier one.
  std::vector<std::uint8_t>
  previewFrame(luciole::ThumbnailService& service, Pump& pump, const luciole::DirectoryEntry& entry) {
    const auto poster = service.request(entry, 1024, true, luciole::ThumbnailPurpose::Preview);
    TEST_CHECK(poster != nullptr);
    pump.until([&] { return poster->ready; });
    TEST_CHECK(poster->pixels != nullptr);
    return poster->pixels->rgba;
  }

  // Selecting the same video again reuses its frame without running the helpers; a changed file makes it anew.
  void aVideoPreviewIsNotMadeAgainForAnUnchangedFile() {
    Folder folder;
    Pump pump;
    const auto clip = folder.root / "clip.mp4";
    makeClip(clip);
    const CountedHelpers helpers(folder.root);
    luciole::ThumbnailService service;
    const auto first = previewFrame(service, pump, entryNamed(folder, pump, "clip.mp4"));
    service.endFrame(); // the view let go: the service freed it
    const auto made = helpers.runs();
    TEST_CHECK(made > 0 && service.reservedBytes() == 0);
    const auto again = previewFrame(service, pump, entryNamed(folder, pump, "clip.mp4"));
    service.endFrame();
    TEST_CHECK(helpers.runs() == made && again == first);
    fs::last_write_time(clip, fs::last_write_time(clip) + 5s);
    (void)previewFrame(service, pump, entryNamed(folder, pump, "clip.mp4"));
    TEST_CHECK(helpers.runs() > made);
  }

  // A file that changed while its frame was made may not match the frame: nothing is kept, the next selection renders.
  void aFileChangedWhileRenderingIsNotStored() {
    Folder folder;
    Pump pump;
    const auto clip = folder.root / "clip.mp4";
    makeClip(clip);
    const CountedHelpers helpers(folder.root, clip);
    {
      luciole::ThumbnailService service;
      const auto poster = service.request(entryNamed(folder, pump, "clip.mp4"), 1024, true, luciole::ThumbnailPurpose::Preview);
      TEST_CHECK(poster != nullptr);
      pump.until([&] { return poster->ready; });
      TEST_CHECK(luciole::previewFrameBytes() == 0); // before the service is gone, which clears it too
    }
    const auto made = helpers.runs();
    TEST_CHECK(made > 0);
    luciole::ThumbnailService again;
    const auto poster = again.request(entryNamed(folder, pump, "clip.mp4"), 1024, true, luciole::ThumbnailPurpose::Preview);
    pump.until([&] { return poster->ready; });
    TEST_CHECK(helpers.runs() > made && luciole::previewFrameBytes() == 0);
  }

  // A file that grew (same name, new content) is made anew, and clearing the service's cache drops the kept frames.
  void aGrownFileMissesAndClearingTheCacheDropsFrames() {
    Folder folder;
    Pump pump;
    const auto clip = folder.root / "clip.mp4";
    makeClip(clip);
    const CountedHelpers helpers(folder.root);
    luciole::ThumbnailService service;
    (void)previewFrame(service, pump, entryNamed(folder, pump, "clip.mp4"));
    service.endFrame();
    TEST_CHECK(luciole::previewFrameBytes() > 0 && luciole::previewFrameBytes() <= luciole::PreviewFrames::kBytes);
    const auto made = helpers.runs();
    std::ofstream(clip, std::ios::app | std::ios::binary) << '\0';
    (void)previewFrame(service, pump, entryNamed(folder, pump, "clip.mp4"));
    service.endFrame();
    TEST_CHECK(helpers.runs() > made);
    service.clearCache();
    TEST_CHECK(luciole::previewFrameBytes() == 0);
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
  aVideoPreviewIsNotMadeAgainForAnUnchangedFile();
  aFileChangedWhileRenderingIsNotStored();
  aGrownFileMissesAndClearingTheCacheDropsFrames();
  aPictureThatStarvesTheHelperIsTooLarge("big.webp");
  aPictureThatStarvesTheHelperIsTooLarge("big.bmp");
  std::println("thumbnail-cache-media: all checks passed");
  return 0;
}
