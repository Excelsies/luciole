#include "thumbnail_cache_rig.h"
#include "thumbnails/preview_frames.h"
#include "thumbnails/thumbnail_codec.h"
#include "thumbnails/thumbnail_provider.h"
#include "thumbnails/thumbnail_service.h"
#include "thumbnails/thumbnail_worker.h"

#include <algorithm>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <print>
#include <span>
#include <string_view>
#include <thread>
#include <unistd.h>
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
    // The runs of one program.
    std::size_t runs(const std::string& name) const {
      std::ifstream in(log);
      std::size_t count = 0;
      for (std::string line; std::getline(in, line);) {
        count += line == name ? 1 : 0;
      }
      return count;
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
      const auto poster =
          service.request(entryNamed(folder, pump, "clip.mp4"), 1024, true, luciole::ThumbnailPurpose::Preview);
      TEST_CHECK(poster != nullptr);
      pump.until([&] { return poster->ready; });
      TEST_CHECK(luciole::previewFrameBytes() == 0); // before the service is gone, which clears it too
    }
    const auto made = helpers.runs();
    TEST_CHECK(made > 0);
    luciole::ThumbnailService again;
    const auto poster =
        again.request(entryNamed(folder, pump, "clip.mp4"), 1024, true, luciole::ThumbnailPurpose::Preview);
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

  // A 6 s VP8 clip of moving frames; `gop` frames (10 per second) between keyframes.
  void makeVp8(const fs::path& clip, int gop) {
    command(
        {"ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", "testsrc=s=96x48:r=10:d=6", "-threads", "1", "-c:v",
         "libvpx", "-g", std::to_string(gop), clip.native()}
    );
  }

  std::expected<LoadedImageFile, std::string>
  renderFile(const fs::path& file, luciole::ThumbnailPurpose purpose, GCancellable* cancel) {
    const int input = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
    TEST_CHECK(input >= 0);
    auto result = luciole::renderThumbnailProvider(input, "video/webm", 128, {}, cancel, purpose);
    ::close(input);
    return result;
  }

  // The first frame at or after `position` (the keyframe seek of the provider), made by ffmpeg directly.
  std::vector<std::uint8_t> referenceFrame(
      const fs::path& clip, const fs::path& scratch, const std::string& position, bool keyframesOnly = true
  ) {
    std::vector<std::string> args{"ffmpeg", "-nostdin", "-v", "error"};
    if (keyframesOnly) {
      args.insert(args.end(), {"-skip_frame:v", "nokey"});
    }
    if (position != "0") {
      args.insert(args.end(), {"-noaccurate_seek", "-ss", position});
    }
    args.insert(
        args.end(),
        {"-i", clip.native(), "-frames:v", "1", "-vf", "scale=128:128:force_original_aspect_ratio=decrease", "-y",
         scratch.native()}
    );
    command(args);
    std::ifstream in(scratch, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    auto png = luciole::readThumbnailPng(bytes, 128);
    TEST_CHECK(png.has_value());
    return png ? png->image.rgba : std::vector<std::uint8_t>{};
  }

  // A render cancelled after its first ffmpeg run leaves the probe behind: the next render of the file does not
  // run ffprobe again.
  void aCancelledVideoRenderKeepsItsProbe() {
    luciole::clearPreviewFrames();
    Folder folder;
    const auto clip = folder.root / "clip.webm";
    makeVp8(clip, 9999);
    const CountedHelpers helpers(folder.root);
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    std::thread canceller([&] {
      for (int i = 0; i < 5000 && helpers.runs("ffmpeg") == 0; ++i) {
        std::this_thread::sleep_for(1ms);
      }
      g_cancellable_cancel(cancel.get());
    });
    const auto first = renderFile(clip, luciole::ThumbnailPurpose::Preview, cancel.get());
    canceller.join();
    TEST_CHECK(!first);
    TEST_CHECK(helpers.runs("ffprobe") == 1);
    const luciole::GioPtr<GCancellable> again(g_cancellable_new());
    TEST_CHECK(renderFile(clip, luciole::ThumbnailPurpose::Preview, again.get()).has_value());
    TEST_CHECK(helpers.runs("ffprobe") == 1);
  }

  // The probe made for a browsing thumbnail serves the later preview of the same file.
  void aThumbnailsProbeServesThePreview() {
    luciole::clearPreviewFrames();
    Folder folder;
    const auto clip = folder.root / "clip.webm";
    makeVp8(clip, 5);
    const CountedHelpers helpers(folder.root);
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    (void)renderFile(clip, luciole::ThumbnailPurpose::Thumbnail, cancel.get());
    TEST_CHECK(renderFile(clip, luciole::ThumbnailPurpose::Preview, cancel.get()).has_value());
    TEST_CHECK(helpers.runs("ffprobe") == 1);
  }

  // A probe that failed is not kept: the next attempt probes again.
  void aFailedProbeIsNotKept() {
    luciole::clearPreviewFrames();
    Folder folder;
    const auto clip = folder.root / "broken.webm";
    std::ofstream(clip) << "this is not a video";
    const CountedHelpers helpers(folder.root);
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    TEST_CHECK(!renderFile(clip, luciole::ThumbnailPurpose::Preview, cancel.get()));
    TEST_CHECK(!renderFile(clip, luciole::ThumbnailPurpose::Preview, cancel.get()));
    TEST_CHECK(helpers.runs("ffprobe") == 2);
  }

  // No keyframe at the first sampled position means none at the later one: a clip with only its first frame as a
  // keyframe costs ffprobe and two ffmpeg runs, and the frame is the first one.
  void aClipWithOneKeyframeSkipsTheLaterSeek() {
    luciole::clearPreviewFrames();
    Folder folder;
    const auto clip = folder.root / "one.webm";
    makeVp8(clip, 9999);
    const auto expected = referenceFrame(clip, folder.root / "reference.png", "0");
    const CountedHelpers helpers(folder.root);
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    const auto frame = renderFile(clip, luciole::ThumbnailPurpose::Preview, cancel.get());
    TEST_CHECK(frame.has_value() && frame->rgba == expected);
    TEST_CHECK(helpers.runs("ffmpeg") == 2);
  }

  // A single-keyframe AV1 clip; false when no AV1 encoder of this ffmpeg works.
  bool makeAv1(const fs::path& clip) {
    for (const std::string encoder : {"libaom-av1", "libsvtav1"}) {
      const std::vector<std::string> args{"ffmpeg", "-nostdin",   "-v", "error",
                                          "-f",     "lavfi",      "-i", "testsrc=s=96x48:r=10:d=6",
                                          "-c:v",   encoder,      "-g", "9999",
                                          "-y",     clip.native()};
      std::vector<const char*> argv;
      argv.reserve(args.size() + 1);
      for (const auto& arg : args) {
        argv.push_back(arg.c_str());
      }
      argv.push_back(nullptr);
      const luciole::GioPtr<GSubprocess> process(g_subprocess_newv(
          argv.data(),
          static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE), nullptr
      ));
      if (process && g_subprocess_wait_check(process.get(), nullptr, nullptr)) {
        return true;
      }
    }
    return false;
  }

  // AV1 is decoded without the keyframe-only skip, so a clip with one keyframe is decoded at its first seek (one run,
  // not the skip path's two).
  void anAv1ClipIsNotSkippedAndKeepsItsFrame() {
    luciole::clearPreviewFrames();
    Folder folder;
    const auto clip = folder.root / "one.webm";
    if (!makeAv1(clip)) {
      std::println("skipped: no AV1 encoder in ffmpeg");
      return;
    }
    const auto expected = referenceFrame(clip, folder.root / "reference.png", "0.600000", false);
    const CountedHelpers helpers(folder.root);
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    const auto frame = renderFile(clip, luciole::ThumbnailPurpose::Preview, cancel.get());
    TEST_CHECK(frame.has_value() && frame->rgba == expected);
    TEST_CHECK(helpers.runs("ffmpeg") == 1);
  }

  // A clip with keyframes keeps its frame at a tenth of the duration.
  void aClipWithKeyframesStillSamplesATenth() {
    luciole::clearPreviewFrames();
    Folder folder;
    const auto clip = folder.root / "many.webm";
    makeVp8(clip, 5);
    const auto tenth = referenceFrame(clip, folder.root / "reference.png", "0.600000");
    const auto first = referenceFrame(clip, folder.root / "reference-first.png", "0");
    TEST_CHECK(tenth != first);
    const CountedHelpers helpers(folder.root);
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    const auto frame = renderFile(clip, luciole::ThumbnailPurpose::Preview, cancel.get());
    TEST_CHECK(frame.has_value() && frame->rgba == tenth);
    TEST_CHECK(helpers.runs("ffmpeg") == 1);
  }

  // Clearing the preview cache drops the kept probes: the next render of the file probes again.
  void clearingThePreviewCacheDropsTheProbes() {
    luciole::clearPreviewFrames();
    Folder folder;
    const auto clip = folder.root / "clip.webm";
    makeVp8(clip, 5);
    const CountedHelpers helpers(folder.root);
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    TEST_CHECK(renderFile(clip, luciole::ThumbnailPurpose::Thumbnail, cancel.get()).has_value());
    TEST_CHECK(helpers.runs("ffprobe") == 1);
    luciole::clearPreviewFrames();
    TEST_CHECK(renderFile(clip, luciole::ThumbnailPurpose::Thumbnail, cancel.get()).has_value());
    TEST_CHECK(helpers.runs("ffprobe") == 2);
  }

  // Only the last 8 probes are kept: the ninth file pushes out the first, which probes again.
  void theProbeListKeepsTheLastEight() {
    luciole::clearPreviewFrames();
    Folder folder;
    const auto first = folder.root / "clip0.webm";
    makeVp8(first, 5);
    std::vector<fs::path> clips{first};
    for (int i = 1; i < 9; ++i) {
      clips.push_back(folder.root / ("clip" + std::to_string(i) + ".webm"));
      fs::copy_file(first, clips.back());
    }
    const CountedHelpers helpers(folder.root);
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    for (const auto& clip : clips) {
      TEST_CHECK(renderFile(clip, luciole::ThumbnailPurpose::Thumbnail, cancel.get()).has_value());
    }
    TEST_CHECK(helpers.runs("ffprobe") == 9);
    TEST_CHECK(renderFile(clips.back(), luciole::ThumbnailPurpose::Thumbnail, cancel.get()).has_value());
    TEST_CHECK(helpers.runs("ffprobe") == 9);
    TEST_CHECK(renderFile(first, luciole::ThumbnailPurpose::Thumbnail, cancel.get()).has_value());
    TEST_CHECK(helpers.runs("ffprobe") == 10);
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
  aCancelledVideoRenderKeepsItsProbe();
  aThumbnailsProbeServesThePreview();
  aFailedProbeIsNotKept();
  aClipWithOneKeyframeSkipsTheLaterSeek();
  aClipWithKeyframesStillSamplesATenth();
  anAv1ClipIsNotSkippedAndKeepsItsFrame();
  clearingThePreviewCacheDropsTheProbes();
  theProbeListKeepsTheLastEight();
  aPictureThatStarvesTheHelperIsTooLarge("big.webp");
  aPictureThatStarvesTheHelperIsTooLarge("big.bmp");
  std::println("thumbnail-cache-media: all checks passed");
  return 0;
}
