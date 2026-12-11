#include "core/log.h"
#include "installed_helpers.h"
#include "magick_support.h"
#include "own_picture_support.h"
#include "thumbnail_cache_rig.h"
#include "thumbnails/thumbnail_service.h"
#include "thumbnails/thumbnail_worker.h"

#include <cstdlib>
#include <fstream>
#include <gio/gio.h>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Pictures whose bytes are text to the system, under the name of their own format: the system types them
// `text/plain`, and a thumbnail for a list or a grid is made all the same, since the name says what they are. A text
// file under the same name is no picture: it starts no helper and no ImageMagick, and gets a thumbnail only from an
// installed text thumbnailer. The files are typed by the real listing. A start of the thumbnail helper (this program
// with --thumbnail-worker) is seen in a log it appends to, and a sandbox started for ImageMagick in the log of a
// Bubblewrap wrapper that records each run naming `magick`.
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

  constexpr const char* kWorkerLog = "LUCIOLE_TEST_WORKER_LOG";

  std::size_t linesOf(const fs::path& path) {
    std::ifstream in(path);
    std::size_t lines = 0;
    for (std::string line; std::getline(in, line);) {
      ++lines;
    }
    return lines;
  }

  // Puts a Bubblewrap on PATH that records the runs that name `magick` and then runs the real one; false when there is
  // none to wrap.
  bool wrapBubblewrap(const Folder& folder) {
    const luciole::GString real(g_find_program_in_path("bwrap"));
    if (!real) {
      return false;
    }
    fs::create_directories(folder.root / "wrap");
    const auto script = folder.root / "wrap" / "bwrap";
    luciole::test::helpers::writeFile(
        script,
        "#!/bin/sh\ncase \"$*\" in *magick*) echo run >> '"
            + (folder.root / "magick-runs").native()
            + "';; esac\nexec "
            + std::string(real.get())
            + " \"$@\"\n",
        0755
    );
    const std::string path = std::getenv("PATH") != nullptr ? std::getenv("PATH") : "";
    return ::setenv("PATH", ((folder.root / "wrap").native() + ":" + path).c_str(), 1) == 0;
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

  // A FITS file of 2 x 2 samples, 'A' 'B' from the bottom row and 'C' 'D' above it; every byte is printable.
  std::string fits() {
    const auto card = [](std::string_view keyword, std::string_view value) {
      std::string out(keyword);
      out.resize(8, ' ');
      out += "= ";
      out.append(20 - value.size(), ' ');
      out += value;
      out.resize(80, ' ');
      return out;
    };
    std::string text = card("SIMPLE", "T")
        + card("BITPIX", "8")
        + card("NAXIS", "2")
        + card("NAXIS1", "2")
        + card("NAXIS2", "2")
        + std::string("END").append(77, ' ');
    text.resize(2880, ' ');
    return text + "ABCD" + std::string(2880 * 2 - text.size() - 4, ' ');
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

  void expectFitsTyped(const luciole::DirectoryEntry& entry) {
    if (entry.contentType.value_or("") != "application/fits") {
      std::println(stderr, "{} is typed {}", entry.name, entry.contentType.value_or(""));
    }
    TEST_CHECK(entry.contentType.value_or("") == "application/fits");
  }

  // Text under a picture name costs one small read: no helper and no sandbox, however often it is asked.
  void aTextFileStartsNoHelper(const Folder& folder, Pump& pump, luciole::ThumbnailService& service) {
    write(folder, "words.pam", "just some words\nin a file\n");
    write(folder, "words.miff", "just some words\nin a file\n");
    for (const char* name : {"words.pam", "words.miff"}) {
      const auto entry = typedEntry(folder, pump, name);
      expectTextTyped(entry);
      TEST_CHECK(!thumbnail(service, pump, entry)->pixels);
    }
    const auto workers = linesOf(folder.root / "workers");
    if (workers != 0) {
      std::println(stderr, "the thumbnail helper was started {} times for text files", workers);
    }
    TEST_CHECK(workers == 0);
    TEST_CHECK(linesOf(folder.root / "magick-runs") == 0);
  }

  void thePicturesGetThumbnails(const Folder& folder, Pump& pump, bool magick) {
    luciole::ThumbnailService service;
    aTextFileStartsNoHelper(folder, pump, service);
    write(folder, "pam.pam", kPam);
    const auto pam = typedEntry(folder, pump, "pam.pam");
    expectTextTyped(pam);
    const auto shown = thumbnail(service, pump, pam);
    if (!shown->pixels) {
      std::println(stderr, "pam.pam: no thumbnail, failure {}", static_cast<int>(shown->failure));
    }
    TEST_CHECK(shown->pixels && shown->pixels->width == 2 && shown->pixels->height == 2);
    TEST_CHECK(shown->pixels && shown->pixels->rgba[0] == 'A' && shown->pixels->rgba[1] == 'B');
    TEST_CHECK(linesOf(folder.root / "workers") == 1); // the log does see a start
    // The reader trims blanks after P7 on the first line, and so does the check of the signature.
    write(folder, "blanks.pam", std::string("P7 \t\n") + std::string(kPam.substr(3)));
    const auto blanks = typedEntry(folder, pump, "blanks.pam");
    expectTextTyped(blanks);
    const auto blankShown = thumbnail(service, pump, blanks);
    if (!blankShown->pixels) {
      std::println(stderr, "blanks.pam: no thumbnail, failure {}", static_cast<int>(blankShown->failure));
    }
    TEST_CHECK(blankShown->pixels && blankShown->pixels->width == 2 && blankShown->pixels->rgba[0] == 'A');
    write(folder, "sky.fits", fits());
    // This machine's type database knows the first bytes of a FITS file and names it application/fits; one without that
    // signature calls it text, which is what the entry says here.
    auto sky = typedEntry(folder, pump, "sky.fits");
    sky.contentType = "text/plain";
    const auto stars = thumbnail(service, pump, sky);
    // Stretched from 'A' (0) to 'D' (255); the first row of the file is the bottom row of the picture.
    TEST_CHECK(stars->pixels && stars->pixels->width == 2 && stars->pixels->height == 2);
    TEST_CHECK(stars->pixels && stars->pixels->rgba[0] == 170 && stars->pixels->rgba[4] == 255);
    TEST_CHECK(stars->pixels && stars->pixels->rgba[8] == 0 && stars->pixels->rgba[12] == 85);
    if (magick) {
      write(folder, "miff.miff", miff());
      const auto entry = typedEntry(folder, pump, "miff.miff");
      expectTextTyped(entry);
      const auto image = thumbnail(service, pump, entry);
      TEST_CHECK(image->pixels && image->pixels->width == 2 && image->pixels->rgba[0] == 'A');
      TEST_CHECK(linesOf(folder.root / "magick-runs") > 0); // the log does see a sandbox
    } else {
      std::println("skipped: the text MIFF thumbnail, because ImageMagick and a working Bubblewrap are not both here");
    }
  }

  // The header of a Garmin activity file: 14 bytes, the tag ".FIT", then records.
  constexpr std::string_view
      kGarmin("\x0E\x10\x43\x08\x40\x00\x00\x00.FIT\x12\x34\x40\x00\x01\x00\x00\x16\x04\x01\x04\x86\xFF\xFE\x80", 24);

  // .fit is a FITS name only where the first bytes say so: a FITS picture under it gets its thumbnail, an activity file
  // under it starts no helper. Both are typed application/fits by the real listing.
  void aFitNameNeedsTheSignature(const Folder& folder, Pump& pump) {
    luciole::ThumbnailService service;
    write(folder, "activity.fit", kGarmin);
    const auto activity = typedEntry(folder, pump, "activity.fit");
    expectFitsTyped(activity);
    const auto before = linesOf(folder.root / "workers"), sandboxes = linesOf(folder.root / "magick-runs");
    TEST_CHECK(!thumbnail(service, pump, activity)->pixels);
    TEST_CHECK(linesOf(folder.root / "workers") == before);
    TEST_CHECK(linesOf(folder.root / "magick-runs") == sandboxes);
    write(folder, "sky.fit", fits());
    const auto sky = typedEntry(folder, pump, "sky.fit");
    expectFitsTyped(sky);
    const auto stars = thumbnail(service, pump, sky);
    TEST_CHECK(stars->pixels && stars->pixels->width == 2 && stars->pixels->height == 2);
    TEST_CHECK(stars->pixels && stars->pixels->rgba[0] == 170 && stars->pixels->rgba[12] == 85);
    TEST_CHECK(linesOf(folder.root / "workers") == before + 1);
  }

  // A system with a text thumbnailer: a text file under a picture name is its file like any other text, and Luciole's
  // own helper is still not started for it.
  void anInstalledTextThumbnailerIsAskedAlone(const Folder& folder, Pump& pump) {
    if (!luciole::test::helpers::sandboxWorks()) {
      std::println("skipped: the installed text thumbnailer case, because Bubblewrap cannot run here");
      return;
    }
    luciole::test::helpers::install(
        folder.root / "data", "text-helper", "text/plain", luciole::test::helpers::picture(20, 10)
    );
    const auto before = linesOf(folder.root / "workers");
    luciole::ThumbnailService service;
    const auto entry = typedEntry(folder, pump, "words.pam");
    expectTextTyped(entry);
    const auto shown = thumbnail(service, pump, entry);
    TEST_CHECK(shown->pixels && shown->pixels->width == 20 && shown->pixels->height == 10);
    TEST_CHECK(linesOf(folder.root / "workers") == before);
  }
} // namespace

int main(int argc, char** argv) {
  std::vector<std::string_view> args;
  for (int i = 1; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    if (const char* log = std::getenv(kWorkerLog)) {
      std::ofstream(log, std::ios::app) << "started\n";
    }
    return luciole::runThumbnailWorker(std::span(args).subspan(1));
  }
  initLogLevelFromEnvironment();
  Folder folder;
  fs::create_directories(folder.root / "cache");
  Pump pump;
  TEST_CHECK(::setenv(kWorkerLog, (folder.root / "workers").c_str(), 1) == 0);
  const bool wrapped = wrapBubblewrap(folder);
  thePicturesGetThumbnails(folder, pump, wrapped && luciole::test::magick::toolsWork());
  aFitNameNeedsTheSignature(folder, pump);
  anInstalledTextThumbnailerIsAskedAlone(folder, pump);
  std::println("own-picture-text-typed: all checks passed");
  return 0;
}
