#include "animation_files.h"
#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "picture_samples.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/thumbnail_worker.h"
#include "ui/controls/animated_image_view.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/status_badge.h"

#include <chrono>
#include <functional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Pictures in the Workbench preview: every picture a loader reads is shown, however large, and one that cannot be
// shown says why in a sentence and a badge.
namespace {
  using luciole::test::preview::Clock;
  using luciole::test::preview::Rig;
  using namespace luciole::test::pictures;

  constexpr int kWidth = 360;
  constexpr int kHeight = 420;

  void addFile(Rig& rig, std::string_view name, const Bytes& bytes) {
    luciole::test::preview::writeFile(rig.files.folder() / name, std::string(bytes.begin(), bytes.end()));
    const auto location = luciole::Location::fromPath((rig.files.folder() / name).native());
    for (int round = 0; round < 4000 && !luciole::rowOf(rig.browser.model(), location); ++round) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(luciole::rowOf(rig.browser.model(), location).has_value());
  }

  void until(Rig& rig, const std::function<bool()>& done) {
    const auto deadline = Clock::now() + std::chrono::seconds(20);
    while (!done() && Clock::now() < deadline) {
      (void)rig.frame(kWidth, kHeight, 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(done());
    (void)rig.frame(kWidth, kHeight, 1);
  }

  bool failed(const Rig& rig) {
    return rig.preview->load() != nullptr && rig.preview->load()->status() == luciole::ColumnPreviewStatus::Failed;
  }

  std::string badge(const Rig& rig) { return std::string(rig.view->statusBadge().label->text()); }

  const AnimatedImageView* picture(const Rig& rig) {
    return dynamic_cast<const AnimatedImageView*>(rig.view->content());
  }

  void showsPicture(Rig& rig, std::string_view name, std::string_view size) {
    rig.show(name);
    until(rig, [&] { return rig.shown() && picture(rig) != nullptr; });
    TEST_CHECK(rig.view->message().empty() && badge(rig).empty());
    TEST_CHECK(rig.view->factsLabel().text().contains(size));
  }

  void saysWhy(Rig& rig, std::string_view name, std::string_view sentence, std::string_view label) {
    rig.show(name);
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->message() == sentence);
    TEST_CHECK(badge(rig) == label && rig.view->content() == nullptr);
  }

  // A PNG of more than 16 megapixels is shown scaled down, as a JPEG of that size is.
  void largePictureIsShown(Rig& rig) {
    addFile(rig, "large.png", ::test::stillPng(4200, 4200, {40, 120, 200, 255}));
    showsPicture(rig, "large.png", "4200 × 4200");
  }

  void formatsOnlyTheSystemLoadersKnow(Rig& rig) {
    addFile(rig, "texture.dds", dds());
    showsPicture(rig, "texture.dds", "8 × 8");
    addFile(rig, "sky.hdr", radiance());
    showsPicture(rig, "sky.hdr", "2 × 2");
    addFile(rig, "scan.jp2", jp2());
    showsPicture(rig, "scan.jp2", "16 × 16");
    addFile(rig, "scan.j2k", codestream());
    showsPicture(rig, "scan.j2k", "16 × 16");
  }

  // An AVIF of several frames plays as a GIF does; one frame is a still.
  void animatedAvifPlays(Rig& rig) {
    addFile(rig, "spin.avif", animatedAvif());
    rig.show("spin.avif");
    until(rig, [&] { return picture(rig) != nullptr && picture(rig)->state() == luciole::AnimationState::Animated; });
    until(rig, [&] { return picture(rig)->frameIndex().value_or(0) > 0; });
    TEST_CHECK(rig.view->factsLabel().text().contains("16 × 16"));
  }

  void failuresAreSentences(Rig& rig) {
    addFile(rig, "plan.wmf", text(std::string_view("\xD7\xCD\xC6\x9A\x00\x00 a format no loader reads", 31)));
    saysWhy(rig, "plan.wmf", "This picture format is not supported.", "Unsupported");
    addFile(rig, "layers.ora", text("PK\x03\x04 a zip of layers"));
    // OpenRaster is read by the application: a file that is not a picture archive is a damaged one.
    saysWhy(rig, "layers.ora", "This picture is damaged or uses a variant this build does not decode.", "Read error");
    addFile(rig, "broken.jpg", text("\xFF\xD8\xFF\xE0 garbage after the marker"));
    saysWhy(rig, "broken.jpg", "This picture is damaged or uses a variant this build does not decode.", "Read error");
    addFile(rig, "broken.png", text("\x89PNG\r\n\x1a\n not a picture"));
    saysWhy(rig, "broken.png", "This picture is damaged or uses a variant this build does not decode.", "Read error");
    addFile(rig, "movie.mng", text("\x8aMNG\r\n\x1a\n"));
    saysWhy(rig, "movie.mng", "This is an MNG animation, which this build cannot show.", "Unsupported");
    // The sentence follows the size control.
    const float base = rig.view->messageLabel().fontSize();
    rig.preview->setPreviewSize(150);
    until(rig, [&] { return rig.view->messageLabel().fontSize() > base * 1.4F; });
    rig.preview->setPreviewSize(100);
  }
} // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    return luciole::runThumbnailWorker(std::span(args).subspan(1));
  }
  if (!args.empty()) {
    return 2; // never run the checks again from a helper call this test does not serve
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
  largePictureIsShown(rig);
  formatsOnlyTheSystemLoadersKnow(rig);
  animatedAvifPlays(rig);
  failuresAreSentences(rig);
  std::println("column-preview-picture: all checks passed");
  return 0;
}
