#include "core/log.h"
#include "thumbnail_cache_rig.h"
#include "thumbnails/thumbnail_codec.h"
#include "thumbnails/thumbnail_service.h"
#include "thumbnails/thumbnail_store.h"
#include "thumbnails/thumbnail_worker.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gio/gio.h>
#include <glib.h>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <vector>

// Installed thumbnailers (the helpers of the XDG `.thumbnailer` entries), through the real service and real helper
// programs under Bubblewrap: a browsing thumbnail asks one after a built-in decoder failed, a preview never does for
// a type a built-in decoder reads, and a stalled one is asked again once soon and then every thirty seconds.
namespace {
  using namespace luciole::test::thumbcache;
  using luciole::ThumbnailPurpose;

  constexpr int kSkipExitCode = 77;
  constexpr auto kOk = "application/x-luciole-helper-ok";
  constexpr auto kFail = "application/x-luciole-helper-fail";
  constexpr auto kSlow = "application/x-luciole-helper-slow";

  std::string pngBase64(int width, int height) {
    LoadedImageFile image{
        .rgba = std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height * 4, 180),
        .width = width,
        .height = height
    };
    const auto bytes = luciole::writeThumbnailPng({.image = image, .text = {}});
    TEST_CHECK(bytes.has_value());
    const luciole::GString encoded(g_base64_encode(bytes->data(), bytes->size()));
    return encoded.get();
  }

  void writeFile(const fs::path& path, const std::string& text, mode_t mode = 0644) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
    TEST_CHECK(::chmod(path.c_str(), mode) == 0);
  }

  // A helper program that writes the picture it carries, fails, or never ends, registered for `mime`.
  void install(const fs::path& data, const std::string& name, const std::string& mime, const std::string& body) {
    const auto programs = data / "helper-programs";
    fs::create_directories(programs);
    fs::create_directories(data / "thumbnailers");
    const auto program = programs / name;
    writeFile(program, "#!/bin/sh\n" + body, 0755);
    writeFile(
        data / "thumbnailers" / (name + ".thumbnailer"),
        std::format("[Thumbnailer Entry]\nTryExec={0}\nExec={0} %o %i\nMimeType={1};\n", program.native(), mime)
    );
  }

  std::string picture(int width, int height) {
    return "base64 -d > \"$1\" <<'EOF'\n" + pngBase64(width, height) + "\nEOF\n";
  }

  bool sandboxWorks() {
    const luciole::GString sandbox(g_find_program_in_path("bwrap"));
    const luciole::GString shell(g_find_program_in_path("sh"));
    const luciole::GioPtr<GSubprocess> probe(
        sandbox && shell ? g_subprocess_new(
                               G_SUBPROCESS_FLAGS_STDERR_SILENCE, nullptr, sandbox.get(), "--unshare-all", "--ro-bind",
                               "/", "/", "--", shell.get(), "-c", "exit 0", nullptr
                           )
                         : nullptr
    );
    return probe && g_subprocess_wait_check(probe.get(), nullptr, nullptr);
  }

  // Asks the way a view does each frame until the image is ready; the service is told the frame ended.
  std::shared_ptr<const luciole::FileIconImage> ready(
      luciole::ThumbnailService& service, Pump& pump, const luciole::DirectoryEntry& entry, int pixels,
      ThumbnailPurpose purpose
  ) {
    std::shared_ptr<const luciole::FileIconImage> held;
    pump.until([&] {
      held = service.request(entry, pixels, true, purpose);
      service.endFrame();
      return held && held->ready;
    });
    return held;
  }

  luciole::DirectoryEntry typed(const Folder& folder, Pump& pump, const std::string& name, const char* type) {
    auto entry = entryNamed(folder, pump, name);
    entry.contentType = type;
    return entry;
  }

  // A browsing thumbnail goes to a helper after the built-in decoder refuses; a preview keeps the decoder's answer.
  void aPreviewNeverFallsBackToAHelper(const Folder& folder, Pump& pump) {
    writeFile(folder.root / "broken.png", "not a picture at all, only a name");
    const auto broken = typed(folder, pump, "broken.png", "image/png");
    luciole::ThumbnailService service;
    const auto listed = ready(service, pump, broken, 128, ThumbnailPurpose::Thumbnail);
    TEST_CHECK(listed->pixels && listed->pixels->width == 20 && listed->pixels->height == 10);
    const auto previewed = ready(service, pump, broken, 128, ThumbnailPurpose::Preview);
    TEST_CHECK(!previewed->pixels);
    // A picture the decoder reads is its own in both, whatever helper is installed for the type.
    LoadedImageFile image{.rgba = std::vector<std::uint8_t>(64U * 48U * 4U, 90), .width = 64, .height = 48};
    const auto bytes = luciole::writeThumbnailPng({.image = image, .text = {}});
    TEST_CHECK(bytes.has_value());
    writeFile(folder.root / "fine.png", std::string(bytes->begin(), bytes->end()));
    const auto fine = typed(folder, pump, "fine.png", "image/png");
    for (const auto purpose : {ThumbnailPurpose::Thumbnail, ThumbnailPurpose::Preview}) {
      const auto shown = ready(service, pump, fine, 128, purpose);
      TEST_CHECK(shown->pixels && shown->pixels->width == 64 && shown->pixels->height == 48);
    }
  }

  // The images the service hands out for one request over `seconds`: a new one is made when a failure is asked again.
  int imagesOver(luciole::ThumbnailService& service, Pump& pump, const luciole::DirectoryEntry& entry, int seconds) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    std::shared_ptr<const luciole::FileIconImage> last;
    int distinct = 0;
    pump.until(
        [&] {
          auto held = service.request(entry, 128);
          service.endFrame();
          if (held && held != last) {
            ++distinct;
            last = held;
          }
          return std::chrono::steady_clock::now() >= end;
        },
        std::chrono::seconds(seconds + 10)
    );
    return distinct;
  }

  // A helper that makes its limit is told as a time-out, asked again once after a second, then at the pace of any
  // failure; one that fails is asked once.
  void aStalledHelperIsAskedAgainOnceSoon(const Folder& folder, Pump& pump) {
    writeFile(folder.root / "stalled.bin", "bytes");
    writeFile(folder.root / "failing.bin", "bytes");
    const auto stalled = typed(folder, pump, "stalled.bin", kSlow);
    const auto failing = typed(folder, pump, "failing.bin", kFail);
    ::setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", "300", 1);
    {
      luciole::ThumbnailService service;
      const auto first = ready(service, pump, stalled, 128, ThumbnailPurpose::Thumbnail);
      TEST_CHECK(!first->pixels && first->failure == luciole::ImageFailure::TimedOut);
      // The first image, and the one made when it is asked again a second after it failed; not a third in four seconds.
      TEST_CHECK(imagesOver(service, pump, stalled, 4) == 2);
    }
    {
      luciole::ThumbnailService service;
      const auto first = ready(service, pump, failing, 128, ThumbnailPurpose::Thumbnail);
      TEST_CHECK(!first->pixels && first->failure == luciole::ImageFailure::Unreadable);
      TEST_CHECK(imagesOver(service, pump, failing, 3) == 1); // asked again only after thirty seconds
    }
    ::unsetenv("LUCIOLE_PROVIDER_TIMEOUT_MS");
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
  initLogLevelFromEnvironment();
  Folder folder;
  if (!sandboxWorks()) {
    std::println("skipped: Bubblewrap isolation unavailable, so no installed thumbnailer runs");
    return kSkipExitCode;
  }
  const auto data = folder.root / "data";
  install(data, "png-helper", "image/png", picture(20, 10));
  install(data, "ok-helper", kOk, picture(64, 32));
  install(data, "fail-helper", kFail, "exit 1\n");
  install(data, "slow-helper", kSlow, "sleep 30\n");
  Pump pump;
  aPreviewNeverFallsBackToAHelper(folder, pump);
  aStalledHelperIsAskedAgainOnceSoon(folder, pump);
  std::println("thumbnail-helper: all checks passed");
  return 0;
}
