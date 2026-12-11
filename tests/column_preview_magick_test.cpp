#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "magick_support.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/magick_picture.h"
#include "thumbnails/thumbnail_worker.h"
#include "ui/controls/animated_image_view.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/status_badge.h"

#include <chrono>
#include <cstdlib>
#include <functional>
#include <gio/gio.h>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// The pictures ImageMagick reads, in the Workbench preview: shown when the programs are installed, else a sentence
// that names the format and what it needs.
namespace {
  using luciole::test::preview::Clock;
  using luciole::test::preview::Rig;
  namespace fs = std::filesystem;

  constexpr int kWidth = 360;
  constexpr int kHeight = 420;
  constexpr std::string_view kNeeds = ", which needs ImageMagick and a working Bubblewrap installed to show.";

  void addFile(Rig& rig, std::string_view name, const std::string& bytes) {
    luciole::test::preview::writeFile(rig.files.folder() / name, bytes);
    const auto location = luciole::Location::fromPath((rig.files.folder() / name).native());
    for (int round = 0; round < 4000 && !luciole::rowOf(rig.browser.model(), location); ++round) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(luciole::rowOf(rig.browser.model(), location).has_value());
    // The contents of a file whose name decides no type are read for it, as the listing of a window does.
    for (int round = 0; round < 4000 && rig.browser.model().snapshot().contentTypesPending; ++round) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(!rig.browser.model().snapshot().contentTypesPending);
  }

  std::string bytesOf(const luciole::test::own::Bytes& bytes) { return {bytes.begin(), bytes.end()}; }

  void until(Rig& rig, const std::function<bool()>& done) {
    const auto deadline = Clock::now() + std::chrono::seconds(20);
    while (!done() && Clock::now() < deadline) {
      (void)rig.frame(kWidth, kHeight, 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!done()) {
      const auto* load = rig.preview->load();
      std::println(
          stderr, "no result: status {} message '{}' badge '{}' note '{}' kind '{}'",
          load != nullptr ? static_cast<int>(load->status()) : -1, rig.view->message(),
          std::string(rig.view->statusBadge().label->text()), rig.view->noteLabel().text(), rig.view->kindLabel().text()
      );
    }
    TEST_CHECK(done());
    (void)rig.frame(kWidth, kHeight, 1);
  }

  bool failed(const Rig& rig) {
    return rig.preview->load() != nullptr && rig.preview->load()->status() == luciole::ColumnPreviewStatus::Failed;
  }

  std::string badge(const Rig& rig) { return std::string(rig.view->statusBadge().label->text()); }

  void saysWhy(Rig& rig, std::string_view name, std::string_view sentence, std::string_view label) {
    rig.show(name);
    until(rig, [&] { return failed(rig); });
    if (rig.view->message() != sentence) {
      std::println(stderr, "{}: {}", name, rig.view->message());
    }
    TEST_CHECK(rig.view->message() == sentence);
    TEST_CHECK(badge(rig) == label && rig.view->content() == nullptr);
  }

  void showsPicture(Rig& rig, std::string_view name, std::string_view size) {
    rig.show(name);
    until(rig, [&] { return rig.shown() && dynamic_cast<const AnimatedImageView*>(rig.view->content()) != nullptr; });
    TEST_CHECK(rig.view->message().empty() && badge(rig).empty());
    TEST_CHECK(rig.view->factsLabel().text().contains(size));
  }

  std::string sentence(std::string_view format) { return "This is " + std::string(format) + std::string(kNeeds); }

  void withoutTheProgramsEachFormatSaysWhatItNeeds(Rig& rig) {
    const luciole::test::preview::PathScope none("/nonexistent");
    TEST_CHECK(!luciole::magickAvailable());
    addFile(rig, "layers.psd", bytesOf(luciole::test::magick::flatPsd()));
    saysWhy(rig, "layers.psd", sentence("a Photoshop picture"), "Unsupported");
    addFile(rig, "anim.jng", "\x8bJNG\r\n\x1a\n and what follows");
    saysWhy(rig, "anim.jng", sentence("a JNG picture"), "Unsupported");
    addFile(rig, "paint.miff", bytesOf(luciole::test::magick::flatMiff()));
    saysWhy(rig, "paint.miff", sentence("an ImageMagick picture"), "Unsupported");
    addFile(rig, "photo.pcd", std::string(2048, '\xFF') + "PCD_IPI" + std::string(120, '\0'));
    saysWhy(rig, "photo.pcd", sentence("a Photo CD picture"), "Unsupported");
    addFile(rig, "scene.pict", std::string(512, '\0') + std::string(40, '\x11'));
    saysWhy(rig, "scene.pict", sentence("a Macintosh PICT picture"), "Unsupported");
    // The bytes of the format under another name: the same sentence, found by what the file holds.
    addFile(rig, "layers.bin", bytesOf(luciole::test::magick::flatPsd()));
    saysWhy(rig, "layers.bin", sentence("a Photoshop picture"), "Unsupported");
    addFile(rig, "paint.bin", bytesOf(luciole::test::magick::flatMiff()));
    saysWhy(rig, "paint.bin", sentence("an ImageMagick picture"), "Unsupported");
    // A name that only looks like the format says nothing of it.
    addFile(rig, "notes.psd", "just words");
    rig.show("notes.psd");
    until(rig, [&] { return rig.shown() || failed(rig); });
    TEST_CHECK(!rig.view->message().contains("Photoshop"));
  }

  // Bubblewrap alone on the path (the system loaders run in it): a TIFF they refuse for its form says what it needs,
  // and one they read is shown.
  void aTiffInAFormOnlyImageMagickReadsSaysWhatItNeeds(Rig& rig, const std::string& folder) {
    const auto only = fs::path(folder) / "only-bwrap";
    fs::create_directories(only);
    const luciole::GString bwrap(g_find_program_in_path("bwrap"));
    TEST_CHECK(bwrap != nullptr);
    fs::create_symlink(bwrap.get(), only / "bwrap");
    const luciole::test::preview::PathScope scope(only.native());
    TEST_CHECK(!luciole::magickAvailable());
    addFile(rig, "cmyk.tif", bytesOf(luciole::test::magick::flatTiff(true)));
    saysWhy(
        rig, "cmyk.tif",
        "This is a TIFF picture in a form that needs ImageMagick and a working Bubblewrap installed to show.",
        "Unsupported"
    );
    addFile(rig, "rgb.tif", bytesOf(luciole::test::magick::flatTiff(false)));
    showsPicture(rig, "rgb.tif", "4 × 3");
    // A TIFF-structured file of another type (a camera raw file): installing ImageMagick changes nothing for it, so it
    // never gets the sentence that says it needs it.
    for (const char* name : {"shot.nef", "shot.cr2"}) {
      addFile(rig, name, bytesOf(luciole::test::magick::flatTiff(true)));
      saysWhy(rig, name, "This picture is damaged or uses a variant this build does not decode.", "Read error");
    }
  }

  // The programs are found but the sandbox cannot run them: nothing is started to learn that, the file is a picture
  // for the interface until its load ends, and then it says what the missing piece is.
  void aSandboxThatCannotRunIsTheSameSentence(Rig& rig, const std::string& folder) {
    const auto broken = fs::path(folder) / "broken";
    fs::create_directories(broken);
    luciole::test::table::writeFile(broken / "magick", "#!/nonexistent/interpreter\n");
    TEST_CHECK(::chmod((broken / "magick").c_str(), 0755) == 0);
    luciole::test::table::writeFile(
        broken / "bwrap", "#!/bin/sh\necho 'bwrap: setting up uid map: Permission denied' >&2\nexit 1\n"
    );
    TEST_CHECK(::chmod((broken / "bwrap").c_str(), 0755) == 0);
    const luciole::test::preview::PathScope scope(broken.native());
    TEST_CHECK(luciole::magickAvailable());
    addFile(rig, "other.psd", bytesOf(luciole::test::magick::flatPsd()));
    saysWhy(rig, "other.psd", sentence("a Photoshop picture"), "Unsupported");
    addFile(rig, "other.pict", std::string(512, '\0') + std::string(40, '\x11'));
    saysWhy(rig, "other.pict", sentence("a Macintosh PICT picture"), "Unsupported");
    addFile(rig, "other.tif", bytesOf(luciole::test::magick::flatTiff(true)));
    saysWhy(
        rig, "other.tif",
        "This is a TIFF picture in a form that needs ImageMagick and a working Bubblewrap installed to show.",
        "Unsupported"
    );
  }

  // Nothing of the failure is kept: with a sandbox that runs, the next file is shown.
  void aWorkingSandboxShowsThePictureAfterwards(Rig& rig) {
    TEST_CHECK(luciole::magickAvailable());
    addFile(rig, "later.psd", bytesOf(luciole::test::magick::flatPsd()));
    showsPicture(rig, "later.psd", "4 × 3");
  }

  void withTheProgramsThePicturesAreShown(Rig& rig) {
    TEST_CHECK(luciole::magickAvailable());
    addFile(rig, "flat.psd", bytesOf(luciole::test::magick::flatPsd()));
    showsPicture(rig, "flat.psd", "4 × 3");
    addFile(rig, "flat.miff", bytesOf(luciole::test::magick::flatMiff()));
    showsPicture(rig, "flat.miff", "4 × 3");
    const std::string damaged = "This picture is damaged or uses a variant this build does not decode.";
    addFile(rig, "bad.psd", std::string("8BPS\0\1 and then nothing a reader knows", 38));
    saysWhy(rig, "bad.psd", damaged, "Read error");
  }
} // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    return luciole::runThumbnailWorker(std::span(args).subspan(1));
  }
  if (!args.empty()) {
    return 2;
  }
  if (!luciole::test::magick::toolsWork()) {
    std::println("column-preview-magick: skipped, ImageMagick and a working Bubblewrap are needed");
    return luciole::test::magick::kSkipped;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  static const luciole::test::preview::PreviewFiles files;
  Rig rig(*capture, files);
  withTheProgramsThePicturesAreShown(rig);
  withoutTheProgramsEachFormatSaysWhatItNeeds(rig);
  aTiffInAFormOnlyImageMagickReadsSaysWhatItNeeds(rig, files.folder().native());
  aSandboxThatCannotRunIsTheSameSentence(rig, files.folder().native());
  aWorkingSandboxShowsThePictureAfterwards(rig);
  std::println("column-preview-magick: all checks passed");
  return 0;
}
