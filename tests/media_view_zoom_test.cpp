#include "media_clips.h"
#include "media_view_rig.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "ui/controls/audio_visual_view.h"
#include "ui/controls/media_view.h"
#include "ui/controls/preview_frame.h"
#include "ui/palette.h"

#include <cmath>
#include <memory>
#include <print>
#include <string>

// The picture of a video or sound file zooms with the preview size: larger past the stage with scrolling both ways,
// smaller and centered, around the point at the stage's center; a click still plays and a drag only pans.
namespace {
  using namespace test::media;

  bool near(float a, float b) { return std::fabs(a - b) < 0.6F; }

  // The 160 by 90 poster fits the stage's box, 296 wide at 16 by 9 in a view 320 wide with 12 pixels for the shadow on
  // each side: 296 by 166.5 while the stage is at least 190.5 high.
  void thePosterZoomsInPlace(::test::SceneCapture& capture) {
    ViewRig rig(capture);
    rig.view->setPoster(solidPoster(160, 90));
    TEST_CHECK(rig.until([&] { return rig.view->showsPoster(); }));
    const auto& frame = rig.view->frame();
    TEST_CHECK(near(frame.visible().width, 296) && rig.view->maxScrollX() == 0 && rig.view->maxScrollY() == 0);
    const float boxHeight = frame.height();
    // Twice as large: 592 by 333 in a box 296 wide, the picture scrolling both ways.
    rig.view->setPreviewScale(2);
    rig.frame();
    TEST_CHECK(near(rig.view->maxScrollX(), 296) && near(rig.view->maxScrollY(), 333 - boxHeight));
    TEST_CHECK(near(frame.visible().width, 296));
    // The point at the center stays: the center of the picture stays the center while nothing is scrolled to either
    // side, and a scrolled picture keeps what is at its middle. At scroll 100 the middle is at (100 + 148) / 592.
    rig.view->scrollTo(100, 0);
    rig.frame();
    TEST_CHECK(near(rig.view->scrollX(), 100));
    rig.view->setPreviewScale(3);
    rig.frame();
    TEST_CHECK(near(rig.view->scrollX(), (248.0F / 592.0F * 888.0F) - 148));
    TEST_CHECK(near(rig.view->maxScrollX(), 888 - 296));
    // Smaller: 0.5 is 148 by 83, centered in the box.
    rig.view->setPreviewScale(0.5F);
    rig.frame();
    TEST_CHECK(rig.view->maxScrollX() == 0 && rig.view->maxScrollY() == 0);
    TEST_CHECK(near(frame.visible().width, 148) && near(frame.visible().x, (296 - 148) / 2.0F));
    // Scales that are not finite and positive are ignored, the others kept within the limits.
    rig.view->setPreviewScale(0);
    rig.view->setPreviewScale(std::nanf(""));
    TEST_CHECK(rig.view->previewScale() == 0.5F);
    rig.view->setPreviewScale(100);
    TEST_CHECK(rig.view->previewScale() == MediaView::kMaxScale);
    rig.view->setPreviewScale(0.001F);
    TEST_CHECK(rig.view->previewScale() == MediaView::kMinScale);
  }

  // The wheel scrolls a picture larger than the stage, and passes on once it fits or is at its end.
  void theWheelScrollsAnEnlargedPicture(::test::SceneCapture& capture) {
    ViewRig rig(capture);
    rig.view->setPoster(solidPoster(160, 90));
    TEST_CHECK(rig.until([&] { return rig.view->showsPoster(); }));
    const float x = 160;
    const float y = 60;
    rig.dispatcher.pointerEnter(x, y, ++rig.serial);
    TEST_CHECK(!rig.dispatcher.pointerAxis(x, y, 0, 0, 50.0, 5, 600, 0)); // fits: nothing to scroll
    rig.view->setPreviewScale(2);
    rig.frame();
    TEST_CHECK(rig.dispatcher.pointerAxis(x, y, 0, 0, 50.0, 5, 600, 0));
    TEST_CHECK(rig.view->scrollY() > 0);
    rig.frame();
    // At the end the wheel is left for the view around.
    rig.view->scrollTo(0, rig.view->maxScrollY());
    TEST_CHECK(!rig.dispatcher.pointerAxis(x, y, 0, 0, 50.0, 5, 600, 0));
    TEST_CHECK(rig.dispatcher.pointerAxis(x, y, 1, 0, 50.0, 5, 600, 0));
    TEST_CHECK(rig.view->scrollX() > 0);
  }

  // A click on the picture plays it; a drag pans it and does not.
  void aDragPansAndAClickPlays(::test::SceneCapture& capture, const fs::path& tone) {
    ViewRig rig(capture);
    rig.view->setSource(tone.string());
    rig.view->setPoster(solidPoster(160, 90));
    TEST_CHECK(rig.until([&] { return rig.view->showsPoster() && rig.view->facts().seconds > 0; }));
    rig.view->setPreviewScale(3);
    rig.frame();
    const float x = 160;
    const float y = 60;
    rig.press(x, y);
    rig.dispatcher.pointerMotion(x - 40, y - 20, 1050);
    rig.release(x - 40, y - 20);
    TEST_CHECK(rig.view->scrollX() > 0 && rig.view->scrollY() > 0);
    TEST_CHECK(rig.view->player() == nullptr);
    rig.press(x, y);
    rig.release(x, y);
    TEST_CHECK(rig.view->player() != nullptr);
  }

  // The sound glyph follows the scale and stays inside the stage.
  void theGlyphScales(::test::SceneCapture& capture, const fs::path& tone) {
    ViewRig rig(capture);
    rig.view->setSource(tone.string());
    TEST_CHECK(rig.until([&] { return rig.view->showsSoundGlyph(); }));
    TEST_CHECK(rig.view->audioVisual().glyphScale() == 1.0F);
    rig.view->setPreviewScale(2);
    rig.frame();
    TEST_CHECK(rig.view->audioVisual().glyphScale() == 2.0F);
    rig.view->setPreviewScale(0.7F);
    rig.frame();
    TEST_CHECK(std::fabs(rig.view->audioVisual().glyphScale() - 0.7F) < 1e-6F);
  }
} // namespace

int main() {
  test::media::Scratch scratch;
  if (const auto missing = missingElements(
          {"audiotestsrc", "playbin", "appsink", "videoconvertscale", "fakesink", "wavenc", "filesink"}
      );
      !missing.empty()) {
    std::println("skipped: GStreamer lacks {}", missing);
    return ::test::kSkipExitCode;
  }
  if (!luciole::MediaPlayer::available()) {
    std::println("skipped: playback not built");
    return ::test::kSkipExitCode;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  const auto tone = scratch.path("tone.wav");
  writeTone(tone, 2);
  thePosterZoomsInPlace(*capture);
  theWheelScrollsAnEnlargedPicture(*capture);
  aDragPansAndAClickPlays(*capture, tone);
  theGlyphScales(*capture, tone);
  std::println("media-view-zoom: all checks passed");
  return 0;
}
