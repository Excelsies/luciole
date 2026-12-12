#include "core/log.h"
#include "installed_helpers.h"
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
#include <optional>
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
  using namespace luciole::test::helpers;

  constexpr int kSkipExitCode = 77;
  constexpr auto kOk = "application/x-luciole-helper-ok";
  constexpr auto kFail = "application/x-luciole-helper-fail";
  constexpr auto kSlow = "application/x-luciole-helper-slow";
  constexpr auto kNotice = "image/x-luciole-helper-notice";

  // Asks the way a view does each frame until the image is ready; the service is told the frame ended.
  std::shared_ptr<const luciole::FileIconImage> ready(
      luciole::ThumbnailService& service, Pump& pump, const luciole::DirectoryEntry& entry, int pixels,
      ThumbnailPurpose purpose, bool installed = false
  ) {
    std::shared_ptr<const luciole::FileIconImage> held;
    pump.until([&] {
      held = service.request(entry, pixels, true, purpose, installed);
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
            last = std::move(held);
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
    {
      ::setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", "300", 1);
      luciole::ThumbnailService service;
      const auto first = ready(service, pump, stalled, 128, ThumbnailPurpose::Thumbnail);
      TEST_CHECK(!first->pixels && first->failure == luciole::ImageFailure::TimedOut);
      // The first image, and the one made when it is asked again a second after it failed; not a third in four seconds.
      TEST_CHECK(imagesOver(service, pump, stalled, 4) == 2);
    }
    // A helper that fails is not given the short limit: a slow start would end it as a time-out instead.
    ::unsetenv("LUCIOLE_PROVIDER_TIMEOUT_MS");
    {
      luciole::ThumbnailService service;
      const auto first = ready(service, pump, failing, 128, ThumbnailPurpose::Thumbnail);
      TEST_CHECK(!first->pixels && first->failure == luciole::ImageFailure::Unreadable);
      TEST_CHECK(imagesOver(service, pump, failing, 3) == 1); // asked again only after thirty seconds
    }
  }

  // Whether a helper is registered for a type is answered once the discovery of them has finished, and the service's
  // callback is told then.
  void discoveryIsAnswered(Pump& pump) {
    luciole::ThumbnailService service;
    int told = 0;
    service.setChangedCallback([&] { ++told; });
    pump.until([&] { return service.installedThumbnailer(kOk).has_value(); });
    TEST_CHECK(service.installedThumbnailer(kOk) == std::optional(true));
    TEST_CHECK(service.installedThumbnailer("application/x-luciole-no-helper") == std::optional(false));
    TEST_CHECK(told >= 1);
  }

  // A type with no built-in decoder gets a preview from its helper: its picture, a failure, or a time-out, and a type
  // a decoder reads is asked of its decoder alone unless the caller says no decoder reads the file.
  void aHelperMakesTheHelperOnlyPreview(const Folder& folder, Pump& pump) {
    writeFile(folder.root / "sample.ok", "bytes");
    writeFile(folder.root / "sample.fail", "bytes");
    writeFile(folder.root / "sample.slow", "bytes");
    writeFile(folder.root / "sample.fits", "SIMPLE  =                    T");
    luciole::ThumbnailService service;
    const auto picture = ready(service, pump, typed(folder, pump, "sample.ok", kOk), 256, ThumbnailPurpose::Preview);
    TEST_CHECK(picture->pixels && picture->pixels->width == 64 && picture->pixels->height == 32);
    const auto failed = ready(service, pump, typed(folder, pump, "sample.fail", kFail), 256, ThumbnailPurpose::Preview);
    TEST_CHECK(!failed->pixels && failed->failure == luciole::ImageFailure::Unreadable);
    ::setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", "300", 1);
    const auto slow = ready(service, pump, typed(folder, pump, "sample.slow", kSlow), 256, ThumbnailPurpose::Preview);
    ::unsetenv("LUCIOLE_PROVIDER_TIMEOUT_MS");
    TEST_CHECK(!slow->pixels && slow->failure == luciole::ImageFailure::TimedOut);
    // A type the system calls a picture: its decoder alone, until the caller says none reads this file.
    const auto fits = typed(folder, pump, "sample.fits", "image/fits");
    TEST_CHECK(!ready(service, pump, fits, 256, ThumbnailPurpose::Preview)->pixels);
    const auto helped = ready(service, pump, fits, 256, ThumbnailPurpose::Preview, true);
    TEST_CHECK(helped->pixels && helped->pixels->width == 24 && helped->pixels->height == 12);
    // A type with no helper registered is not asked for at all.
    TEST_CHECK(!service.request(
        typed(folder, pump, "sample.ok", "application/x-luciole-no-helper"), 256, true, ThumbnailPurpose::Preview, true
    ));
  }

  // A font gets a list thumbnail from a font thumbnailer, kept in the shared cache; the Workbench's preview of it
  // stays the font sheet, never a helper's picture.
  void aFontFollowsItsHelperInLists(const Folder& folder, Pump& pump) {
    writeFile(folder.root / "face.ttf", "not a font, only a name\n");
    writeFile(folder.root / "face.otf", "not a font, only a name\n");
    luciole::ThumbnailService service;
    const auto listed = typed(folder, pump, "face.ttf", "font/ttf");
    const auto shown = ready(service, pump, listed, 128, ThumbnailPurpose::Thumbnail);
    TEST_CHECK(shown->pixels && shown->pixels->width == 48 && shown->pixels->height == 24);
    luciole::ThumbnailStore store;
    pump.until([&] {
      return store.read(listed.location().uri(), 128, *listed.modifiedSeconds, listed.size).has_value();
    });
    TEST_CHECK(!ready(service, pump, listed, 128, ThumbnailPurpose::Preview)->pixels);
    // No font thumbnailer for this type: the list keeps the type icon, and nothing is asked.
    const auto plain = typed(folder, pump, "face.otf", "font/otf");
    TEST_CHECK(!service.request(plain, 128, true, ThumbnailPurpose::Thumbnail));
    TEST_CHECK(ready(service, pump, plain, 128, ThumbnailPurpose::Preview) != nullptr);
  }

  // The disk cache holds a helper's list picture as the helper's: a preview of a type a decoder reads never takes it.
  void aHelperPictureInTheCacheNeverAnswersAPreview(const Folder& folder, Pump& pump) {
    writeFile(folder.root / "broken.pdf", "not a document at all, only a name");
    const auto broken = typed(folder, pump, "broken.pdf", "application/pdf");
    luciole::ThumbnailService service;
    const auto listed = ready(service, pump, broken, 128, ThumbnailPurpose::Thumbnail);
    TEST_CHECK(listed->pixels && listed->pixels->width == 30 && listed->pixels->height == 40);
    luciole::ThumbnailStore store;
    pump.until([&] {
      return store.read(broken.location().uri(), 128, *broken.modifiedSeconds, broken.size).has_value();
    });
    for (const int pixels : {128, 64}) {
      luciole::ThumbnailService fresh;
      const auto previewed = ready(fresh, pump, broken, pixels, ThumbnailPurpose::Preview);
      TEST_CHECK(!previewed->pixels);
    }
    // The list takes it from the cache the same way.
    luciole::ThumbnailService fresh;
    TEST_CHECK(ready(fresh, pump, broken, 128, ThumbnailPurpose::Thumbnail)->pixels != nullptr);
  }

  // A helper's picture of a notice type is kept in the cache and served again: the helper is not run a second time.
  void aHelperPictureOfANoticeTypeIsServedFromTheCache(const Folder& folder, Pump& pump) {
    writeFile(folder.root / "sample.notice", "bytes");
    const auto entry = typed(folder, pump, "sample.notice", kNotice);
    luciole::ThumbnailStore store;
    {
      luciole::ThumbnailService service;
      const auto first = ready(service, pump, entry, 256, ThumbnailPurpose::Preview, true);
      TEST_CHECK(first->pixels && first->pixels->width == 32 && first->pixels->height == 16);
      pump.until([&] {
        return store.read(entry.location().uri(), 256, *entry.modifiedSeconds, entry.size).has_value();
      });
    }
    // The helper now fails whenever it is run, so a picture can only come from the cache.
    writeFile(folder.root / "data" / "helper-programs" / "notice-helper", "#!/bin/sh\nexit 1\n", 0755);
    luciole::ThumbnailService service;
    const auto again = ready(service, pump, entry, 256, ThumbnailPurpose::Preview, true);
    TEST_CHECK(again->pixels && again->pixels->width == 32 && again->pixels->height == 16);
  }

  // With thumbnails set to Never no installed helper runs, not even for a preview of a type only a helper reads.
  void noHelperRunsWhenThumbnailsAreOff(const Folder& folder, Pump& pump, bool sandbox) {
    writeFile(folder.root / "off.ok", "bytes");
    const auto entry = typed(folder, pump, "off.ok", kOk);
    if (sandbox) { // the same request with thumbnails on makes a picture
      luciole::ThumbnailService service;
      TEST_CHECK(ready(service, pump, entry, 256, ThumbnailPurpose::Preview, true)->pixels != nullptr);
    }
    luciole::ThumbnailService off;
    off.setOptions({.policy = luciole::ThumbnailPolicy::Never});
    TEST_CHECK(!off.request(entry, 256, true, ThumbnailPurpose::Preview, true));
    // A helper obeys the policy whatever the purpose: a type with no built-in decoder is refused as a preview too.
    TEST_CHECK(!off.request(entry, 256, true, ThumbnailPurpose::Preview));
    TEST_CHECK(!off.request(entry, 128, true, ThumbnailPurpose::Thumbnail));
    // A decoder still reads a preview, as before.
    writeFile(folder.root / "off.png", "not a picture at all, only a name");
    TEST_CHECK(off.request(typed(folder, pump, "off.png", "image/png"), 256, true, ThumbnailPurpose::Preview));
  }

  // Without Bubblewrap a registered helper cannot run: the list keeps the type icon (no picture) and a preview of a
  // type only a helper reads is a failure.
  void aMissingSandboxMakesNoPicture(const Folder& folder, Pump& pump) {
    const std::string path = std::getenv("PATH") != nullptr ? std::getenv("PATH") : "";
    const auto empty = folder.root / "no-programs";
    fs::create_directories(empty);
    TEST_CHECK(::setenv("PATH", empty.c_str(), 1) == 0);
    luciole::ThumbnailService service;
    pump.until([&] { return service.installedThumbnailer(kOk).has_value(); });
    TEST_CHECK(::setenv("PATH", path.c_str(), 1) == 0);
    TEST_CHECK(service.installedThumbnailer(kOk) == std::optional(true));
    writeFile(folder.root / "nosandbox.ok", "bytes");
    const auto entry = typed(folder, pump, "nosandbox.ok", kOk);
    for (const auto purpose : {ThumbnailPurpose::Thumbnail, ThumbnailPurpose::Preview}) {
      const auto shown = ready(service, pump, entry, 128, purpose, purpose == ThumbnailPurpose::Preview);
      TEST_CHECK(!shown->pixels);
    }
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
  // The cases that run a helper need Bubblewrap; the rest run everywhere.
  const bool sandbox = sandboxWorks();
  fs::create_directories(folder.root / "cache"); // the shared cache is made below it, one level at a time
  const auto data = folder.root / "data";
  install(data, "png-helper", "image/png", picture(20, 10));
  install(data, "ok-helper", kOk, picture(64, 32));
  install(data, "fail-helper", kFail, "exit 1\n");
  install(data, "slow-helper", kSlow, "sleep 30\n");
  install(data, "fits-helper", "image/fits", picture(24, 12));
  install(data, "font-helper", "font/ttf", picture(48, 24));
  install(data, "pdf-helper", "application/pdf", picture(30, 40));
  install(data, "notice-helper", kNotice, picture(32, 16));
  Pump pump;
  discoveryIsAnswered(pump);
  noHelperRunsWhenThumbnailsAreOff(folder, pump, sandbox);
  aMissingSandboxMakesNoPicture(folder, pump);
  if (!sandbox) {
    std::println("skipped: Bubblewrap isolation unavailable, so the cases that run a helper did not run");
    return kSkipExitCode;
  }
  aPreviewNeverFallsBackToAHelper(folder, pump);
  aStalledHelperIsAskedAgainOnceSoon(folder, pump);
  aHelperMakesTheHelperOnlyPreview(folder, pump);
  aFontFollowsItsHelperInLists(folder, pump);
  aHelperPictureInTheCacheNeverAnswersAPreview(folder, pump);
  aHelperPictureOfANoticeTypeIsServedFromTheCache(folder, pump);
  std::println("thumbnail-helper: all checks passed");
  return 0;
}
