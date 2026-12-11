#include "core/log.h"
#include "magick_support.h"
#include "own_picture_support.h"
#include "thumbnail_cache_rig.h"
#include "thumbnails/thumbnail_service.h"
#include "thumbnails/thumbnail_worker.h"

#include <cstdlib>
#include <fstream>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Pictures whose bytes are text to the system, under the name of their own format: the system types them
// `text/plain`, and a thumbnail for a list or a grid is made all the same, since the name says what they are. A text
// file under the same name is no picture and gets none. The files are typed by the real listing.
namespace {
  using namespace luciole::test::thumbcache;
  using luciole::ThumbnailPurpose;
  using luciole::test::own::Bytes;

  void write(const Folder& folder, const std::string& name, std::string_view text) {
    std::ofstream out(folder.root / name, std::ios::binary | std::ios::trunc);
    out << text;
    TEST_CHECK(out.good());
  }

  std::shared_ptr<const luciole::FileIconImage>
  thumbnail(luciole::ThumbnailService& service, Pump& pump, const luciole::DirectoryEntry& entry) {
    std::shared_ptr<const luciole::FileIconImage> held;
    pump.until([&] {
      held = service.request(entry, 64, true, ThumbnailPurpose::Thumbnail);
      service.endFrame();
      return held && held->ready;
    });
    return held;
  }

  // Printable bytes only, so that the system calls the whole file text: 2 x 2 pixels of three samples, 'A' to 'L'.
  constexpr std::string_view kPam = "P7\nWIDTH 2\nHEIGHT 2\nDEPTH 3\nMAXVAL 255\nTUPLTYPE RGB\nENDHDR\nABCDEFGHIJKL";
  // A MIFF file is called text when the first 4 KiB are: a comment longer than that keeps the control characters that
  // end its header out of the system's sight.
  std::string miff() {
    return "id=ImageMagick  version=1.0\nclass=DirectClass colors=0 alpha-trait=Undefined\ncolumns=2 rows=2 "
           "depth=8\ncomment={"
        + std::string(5000, 'x')
        + "}\n\f\n:\x1a"
        + "ABCDEFGHIJKL";
  }

  // The entry as the listing has it once the types of the files whose names decide nothing are read.
  luciole::DirectoryEntry typedEntry(const Folder& folder, Pump& pump, const std::string& name) {
    luciole::DirectorySession session;
    session.open(luciole::Location::fromPath(folder.root.native()));
    pump.until([&] {
      return session.snapshot().status != luciole::DirectoryStatus::Loading && !session.snapshot().contentTypesPending;
    });
    for (const auto& entry : session.snapshot().entries) {
      if (entry.name == name) {
        return entry;
      }
    }
    throw std::runtime_error("missing fixture file");
  }

  void expectTextTyped(const luciole::DirectoryEntry& entry) {
    if (entry.contentType.value_or("") != "text/plain") {
      std::println(stderr, "{} is typed {}", entry.name, entry.contentType.value_or(""));
    }
    TEST_CHECK(entry.contentType.value_or("") == "text/plain");
  }

  void thePicturesGetThumbnails(const Folder& folder, Pump& pump) {
    write(folder, "pam.pam", kPam);
    write(folder, "words.pam", "just some words\nin a file\n");
    write(folder, "words.miff", "just some words\nin a file\n");
    luciole::ThumbnailService service;
    const auto pam = typedEntry(folder, pump, "pam.pam");
    expectTextTyped(pam);
    const auto shown = thumbnail(service, pump, pam);
    if (!shown->pixels) {
      std::println(stderr, "pam.pam: no thumbnail, failure {}", static_cast<int>(shown->failure));
    }
    TEST_CHECK(shown->pixels && shown->pixels->width == 2 && shown->pixels->height == 2);
    TEST_CHECK(shown->pixels && shown->pixels->rgba[0] == 'A' && shown->pixels->rgba[1] == 'B');
    for (const char* name : {"words.pam", "words.miff"}) {
      const auto entry = typedEntry(folder, pump, name);
      expectTextTyped(entry);
      TEST_CHECK(!thumbnail(service, pump, entry)->pixels);
    }
    if (luciole::test::magick::toolsWork()) {
      write(folder, "miff.miff", miff());
      const auto miff = typedEntry(folder, pump, "miff.miff");
      expectTextTyped(miff);
      const auto image = thumbnail(service, pump, miff);
      TEST_CHECK(image->pixels && image->pixels->width == 2 && image->pixels->rgba[0] == 'A');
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
  fs::create_directories(folder.root / "cache");
  Pump pump;
  thePicturesGetThumbnails(folder, pump);
  std::println("own-picture-text-typed: all checks passed");
  return 0;
}
