#include "fs/location.h"
#include "temp_folder.h"
#include "test_check.h"
#include "thumbnails/magick_picture.h"
#include "ui/workbench/column_preview_content.h"
#include "ui/workbench/column_preview_notice.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <print>
#include <string>
#include <thread>

// What the interface thread does to learn whether ImageMagick can show a picture: it looks the two programs up and
// starts none. Programs that record their start and then sleep stand in for the real ones, so a start is seen.
namespace {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;
  using luciole::ColumnPreviewKind;

  // Programs under this folder write one line to `started` when they run, then wait.
  struct Stubs {
    luciole::test::TempFolder folder{"luciole-magick-ui"};
    fs::path bin = folder.path() / "bin";
    fs::path started = folder.path() / "started";

    Stubs() {
      fs::create_directories(bin);
      for (const char* name : {"magick", "bwrap"}) {
        install(name);
      }
    }
    void install(const char* name) const {
      const auto path = bin / name;
      std::ofstream(path) << "#!/bin/sh\necho " << name << " >> " << started.native() << "\n/usr/bin/sleep 3\n";
      fs::permissions(path, fs::perms::owner_all);
    }
    bool ran() const { return fs::exists(started); }
  };

  class PathIs {
  public:
    explicit PathIs(const std::string& path) {
      const char* before = std::getenv("PATH");
      m_before = before ? before : "";
      TEST_CHECK(setenv("PATH", path.c_str(), 1) == 0);
    }
    ~PathIs() { (void)setenv("PATH", m_before.c_str(), 1); }
    PathIs(const PathIs&) = delete;
    PathIs& operator=(const PathIs&) = delete;

  private:
    std::string m_before;
  };

  luciole::Location file(std::string_view name) {
    return luciole::Location::fromPath("/srv/files/" + std::string(name));
  }

  void noProgramIsStarted() {
    const Stubs stubs;
    const PathIs path(stubs.bin.native());
    const auto before = Clock::now();
    const bool available = luciole::magickAvailable();
    // The kind and the notices a selection asks for, for every name of the ImageMagick rows.
    for (const auto* name : {"a.psd", "a.jng", "a.pcd", "a.pict", "a.pct", "a.pic", "a.miff"}) {
      (void)luciole::columnPreviewKind(file(name), "application/octet-stream", true, true, {});
      (void)luciole::namedFormatNeedsHead(name);
      (void)luciole::namedFormatNotice(name, "8BPS");
      (void)luciole::formatNoticeMayApply(name, "application/octet-stream");
    }
    const auto spent = Clock::now() - before;
    TEST_CHECK(available);
    // A start of a stub would take its 3 seconds; the bound only tells that from none.
    TEST_CHECK(spent < std::chrono::seconds(1));
    // A start that was going to write its line has had time to.
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    TEST_CHECK(!stubs.ran());
    TEST_CHECK(
        luciole::columnPreviewKind(file("a.psd"), "image/vnd.adobe.photoshop", true, true, {})
        == ColumnPreviewKind::Picture
    );
    TEST_CHECK(!luciole::namedFormatNotice("a.psd", "8BPS").has_value());
  }

  // The TIFF sentence is for a picture of the type ImageMagick is tried for: a file of another type that has the header
  // of a TIFF (a camera raw file) is told by the general sentence, whatever is installed.
  void theTiffSentenceIsForTheTiffType() {
    const std::string head("II*\0\x08\0\0\0", 8);
    const auto tiff = luciole::namedFormatNotice("a.tif", head, true, "image/tiff");
    TEST_CHECK(tiff.has_value());
    // The big variant is a TIFF too.
    TEST_CHECK(luciole::namedFormatNotice("a.tif", std::string("MM\0+\0\x08\0\0", 8), true, "image/tiff").has_value());
    for (const char* type : {"image/x-nikon-nef", "image/x-canon-cr2", "image/x-adobe-dng", "image/x-sony-arw", ""}) {
      const auto raw = luciole::namedFormatNotice("a.nef", head, true, type);
      if (raw) {
        std::println(stderr, "a TIFF header typed '{}' says: {}", type, raw->sentence);
      }
      TEST_CHECK(!raw.has_value());
    }
    // The other signatures are told by their bytes under any type.
    const auto psd = luciole::namedFormatNotice("a.bin", "8BPS", true, "application/octet-stream");
    TEST_CHECK(psd.has_value());
    // Bytes that are no TIFF header are none, typed image/tiff or not.
    TEST_CHECK(!luciole::namedFormatNotice("a.tif", "II*", true, "image/tiff").has_value());
  }

  void aFailedStartIsNotKept() {
    const Stubs stubs;
    {
      const PathIs path(stubs.bin.native());
      TEST_CHECK(luciole::magickAvailable());
    }
    {
      const PathIs none("/nonexistent");
      TEST_CHECK(!luciole::magickAvailable());
    }
    const PathIs again(stubs.bin.native());
    TEST_CHECK(luciole::magickAvailable());
    TEST_CHECK(!stubs.ran());
  }

  // The lookup is kept while PATH is the same string and made again when it changes.
  void theLookupIsKeptPerPath() {
    const Stubs stubs;
    const PathIs path(stubs.bin.native());
    TEST_CHECK(luciole::magickAvailable());
    fs::remove(stubs.bin / "magick");
    fs::remove(stubs.bin / "bwrap");
    TEST_CHECK(luciole::magickAvailable()); // the same PATH: the answer is not looked up again
    TEST_CHECK(setenv("PATH", (stubs.bin.native() + ":/nonexistent").c_str(), 1) == 0);
    TEST_CHECK(!luciole::magickAvailable()); // another string: looked up, and the programs are gone
    TEST_CHECK(setenv("PATH", stubs.bin.c_str(), 1) == 0);
    TEST_CHECK(!luciole::magickAvailable());
  }

  // Only a program that was found is kept: one installed while the application runs is seen on the next call, with
  // PATH the same string.
  void aProgramInstalledLaterIsFound() {
    const Stubs stubs;
    fs::remove(stubs.bin / "magick");
    fs::remove(stubs.bin / "bwrap");
    const PathIs path(stubs.bin.native());
    TEST_CHECK(!luciole::magickAvailable());
    stubs.install("magick");
    const auto half = luciole::findMagickTools();
    TEST_CHECK(!half.has_value() && half.error().contains("bwrap") && !half.error().contains("magick, bwrap"));
    stubs.install("bwrap");
    const auto both = luciole::findMagickTools();
    TEST_CHECK(both.has_value() && both->bwrap == (stubs.bin / "bwrap").native());
    TEST_CHECK(luciole::magickAvailable());
    TEST_CHECK(!stubs.ran());
  }

  void bothProgramsAreNeeded() {
    const Stubs stubs;
    fs::remove(stubs.bin / "bwrap");
    const PathIs onlyMagick(stubs.bin.native());
    TEST_CHECK(!luciole::magickAvailable());
    const auto tools = luciole::findMagickTools();
    TEST_CHECK(!tools.has_value());
    TEST_CHECK(tools.error().contains("bwrap") && !tools.error().contains("magick, bwrap"));
    TEST_CHECK(!stubs.ran());
  }

  // Programs in the working folder are no programs on the path, however the path is empty.
  void anEmptyPathFindsNothing() {
    const Stubs stubs;
    const auto here = fs::current_path();
    fs::current_path(stubs.bin);
    const PathIs nowhere("");
    TEST_CHECK(!luciole::magickAvailable());
    const auto tools = luciole::findMagickTools();
    TEST_CHECK(!tools.has_value());
    TEST_CHECK(tools.error().contains("magick, bwrap"));
    TEST_CHECK(tools.error().starts_with("unsupported: "));
    fs::current_path(here);
    TEST_CHECK(!stubs.ran());
  }
} // namespace

int main() {
  noProgramIsStarted();
  theTiffSentenceIsForTheTiffType();
  aFailedStartIsNotKept();
  theLookupIsKeptPerPath();
  aProgramInstalledLaterIsFound();
  bothProgramsAreNeeded();
  anEmptyPathFindsNothing();
  std::println("magick-ui-path: all checks passed");
  return 0;
}
