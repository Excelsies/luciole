#include "core/timer_manager.h"
#include "fs/cancel_token.h"
#include "pdf_fixture.h"
#include "pdf_pages_view_rig.h"
#include "png_writer.h"
#include "render/scene/input_dispatcher.h"
#include "scene_capture.h"
#include "temp_folder.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/pdf_pages.h"
#include "ui/controls/label.h"
#include "ui/controls/preview_frame.h"
#include "ui/controls/scrollbar.h"
#include "ui/palette.h"
#include "ui/workbench/pdf_pages_view.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <glib.h>
#include <memory>
#include <print>
#include <string>
#include <thread>

// The PDF page stack drawn offscreen over real documents and the real provider process: pages render when they come
// into view, a few stay, scrolling and zooming keep the reader's place, and the Details card follows the last page.
namespace {
  namespace fs = std::filesystem;
  using luciole::PdfPagesView;
  using luciole::test::tiles::bytesOf;
  using luciole::test::tiles::distance;
  using Clock = std::chrono::steady_clock;

  using luciole::test::pdfview::kHeight;
  using luciole::test::pdfview::kWidth;
  using luciole::test::pdfview::Rig;
  // The pages' side margin: the preview's shadow room.
  constexpr float kSide = 12;

  // The pixel size of the picture of the n-th page of luciole::test::pdf::plain.
  std::array<std::uint8_t, 4> shade(std::size_t page) {
    return {static_cast<std::uint8_t>((page % 200) + 40), 90, 160, 255};
  }

  void keep(const ::test::GlPixels& pixels, std::string_view name) {
    const char* dir = std::getenv("LUCIOLE_CAPTURE_DIR");
    if (dir != nullptr && dir[0] != '\0') {
      TEST_CHECK(::test::writePng(pixels, fs::path(dir) / std::format("pdf-pages-{}.png", name)));
    }
  }

  // A box for every page from the start, so the scroll extent is right; the first pages come once the layout settles.
  void pagesStartAsBoxesAndFill(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "start.pdf", luciole::test::pdf::plain(40));
    auto pixels = rig.frame();
    // 376 wide at 842 / 595, 12 above the first page and between pages: 40 pages, 39 gaps and 2 edges, then the card.
    const float page = 376.0F * 842.0F / 595.0F;
    TEST_CHECK(std::fabs(rig.view->layout().pageHeight(0) - page) < 0.5F);
    TEST_CHECK(std::fabs(rig.view->layout().height() - ((40 * page) + (41 * kSide))) < 1.0F);
    TEST_CHECK(rig.view->holding());
    TEST_CHECK(rig.view->residentPages().empty());
    // A box stands where the picture will come: not the pane's color.
    const auto background = bytesOf(palette.surfaceContainerLow);
    TEST_CHECK(distance(rig.middleOf(pixels, 0), background) > 10);
    pixels = rig.settle();
    TEST_CHECK(distance(rig.middleOf(pixels, 0), shade(0)) < 6);
    TEST_CHECK(std::ranges::contains(rig.view->residentPages(), 0));
    TEST_CHECK(rig.view->residentPages().size() <= PdfPagesView::kMostTextures);
    keep(pixels, "first-page");
  }

  // Scrolling to the middle of a long document renders those pages and lets the first ones go, within the budget.
  void scrollingKeepsTheTexturesWithinTheBudget(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "scroll.pdf", luciole::test::pdf::plain(300));
    rig.settle();
    std::size_t most = 0;
    // Bounded: 60 steps, the first thirty by the wheel and the rest by 500 pixels.
    for (int step = 0; step < 60; ++step) {
      if (step < 30) {
        TEST_CHECK(rig.wheel(200, 250, true, 3));
      } else {
        rig.view->scrollTo(0, rig.view->scrollY() + 500);
      }
      rig.frame();
      most = std::max(most, rig.view->residentPages().size());
      TEST_CHECK(rig.view->textureBytes() <= PdfPagesView::kMostTextures * 2048U * 2048U * 4U);
    }
    TEST_CHECK(rig.view->scrollY() > 0);
    const auto pixels = rig.settle();
    const auto top = rig.view->layout().placeAt(rig.view->scrollY()).page;
    TEST_CHECK(top > 3);
    TEST_CHECK(most <= PdfPagesView::kMostTextures);
    TEST_CHECK(!std::ranges::contains(rig.view->residentPages(), 0));
    TEST_CHECK(distance(rig.middleOf(pixels, top), shade(top)) < 6);
  }

  // A page that scrolled out of view before its turn is never rendered: a jump to the end asks for no page of the
  // start.
  void aJumpAsksOnlyForTheEnd(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "jump.pdf", luciole::test::pdf::plain(2100));
    TEST_CHECK(rig.view->layout().count() == luciole::kMaxPdfPages);
    rig.frame();
    rig.view->scrollTo(0, 1e7F);
    const auto pixels = rig.settle();
    TEST_CHECK(rig.view->scrollY() == rig.view->maxScrollY());
    const auto last = rig.view->layout().count() - 1;
    TEST_CHECK(std::ranges::contains(rig.view->residentPages(), last));
    TEST_CHECK(!std::ranges::contains(rig.view->residentPages(), std::size_t{0}));
    TEST_CHECK(rig.view->textureBytes() <= PdfPagesView::kMostTextures * 2048U * 2048U * 4U);
    // The Details card follows the last page.
    const auto& card = rig.view->details();
    TEST_CHECK(
        card.visible()
        && card.y() >= rig.view->layout().pageTop(last) + rig.view->layout().pageHeight(last) - rig.view->scrollY()
    );
    TEST_CHECK(card.y() + card.height() <= static_cast<float>(rig.height) + 1);
    keep(pixels, "last-page-and-details");
  }

  // A zoom step keeps the page and the fraction of it at the top of the viewport; above 100% the pages scroll sideways,
  // below they are centered.
  void zoomKeepsThePlace(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "zoom.pdf", luciole::test::pdf::plain(30));
    rig.settle();
    rig.view->scrollTo(0, rig.view->layout().pageTop(4) + (0.25F * rig.view->layout().pageHeight(4)));
    rig.settle();
    const auto before = rig.view->layout().placeAt(rig.view->scrollY());
    TEST_CHECK(before.page == 4 && std::fabs(before.within - 0.25F) < 0.01F);
    for (const float zoom : {1.5F, 3.0F, 0.7F, 1.0F}) {
      rig.view->setZoom(zoom);
      rig.frame();
      const auto after = rig.view->layout().placeAt(rig.view->scrollY());
      TEST_CHECK(after.page == 4 && std::fabs(after.within - 0.25F) < 0.01F);
      TEST_CHECK(std::fabs(rig.view->layout().pageWidth() - ((kWidth - (2 * kSide)) * zoom)) < 0.5F);
      TEST_CHECK(rig.view->holding());
      TEST_CHECK((rig.view->maxScrollX() > 0) == (zoom > 1.0F));
      if (zoom < 1.0F) {
        TEST_CHECK(rig.view->layout().pageLeft() > kSide);
      }
    }
    rig.view->setZoom(3.0F);
    rig.settle();
    // Sharp: the picture asked for is as wide as the page needs, up to the cap.
    TEST_CHECK(rig.view->textureBytes() > 0);
    const auto pixels = rig.settle();
    TEST_CHECK(distance(rig.middleOf(pixels, 4), shade(4)) < 6);
    keep(pixels, "zoom-300");
  }

  // A zoom or a resize asks nothing until it settles: no render starts while the layout holds.
  void requestsWaitForTheLayoutToSettle(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "settle.pdf", luciole::test::pdf::plain(10));
    rig.settle();
    rig.view->setZoom(2.0F);
    for (int i = 0; i < 3; ++i) {
      rig.frame();
      TEST_CHECK(rig.view->holding() && rig.view->rendering() == 0);
    }
    rig.settle();
    TEST_CHECK(!rig.view->holding());
    rig.width = 300;
    rig.frame();
    TEST_CHECK(rig.view->holding() && rig.view->rendering() == 0);
    const auto pixels = rig.settle();
    TEST_CHECK(std::fabs(rig.view->layout().pageWidth() - ((300 - (2 * kSide)) * 2.0F)) < 0.5F);
    TEST_CHECK(distance(rig.middleOf(pixels, 0), shade(0)) < 6);
  }

  // A page whose render fails says so in its box; the others still come, and the failure is not retried until the
  // layout changes.
  void aFailedPageSaysSo(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "gone.pdf", luciole::test::pdf::plain(3));
    fs::remove(folder / "gone.pdf");
    rig.until([&] { return rig.view->failure(0).has_value(); });
    TEST_CHECK(rig.view->failure(0) == luciole::PdfFailure::Unreadable);
    TEST_CHECK(!std::ranges::contains(rig.view->residentPages(), 0));
    for (int i = 0; i < 5; ++i) {
      rig.frame();
      TEST_CHECK(rig.view->rendering() == 0 || rig.view->failure(1).has_value() || !rig.view->failure(0).has_value());
    }
    const auto pixels = rig.frame();
    keep(pixels, "failed-page");
  }

  // A page of 6000 by 6000 points shows its content, not the empty box, at 100%, 200% and 300%.
  void aHugePageShowsItsContentAtEverySize(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(
        capture, folder / "huge.pdf",
        luciole::test::pdf::document({{.width = 6000, .height = 6000, .rgb = {200, 40, 40}}})
    );
    rig.width = 1200;
    for (const float zoom : {1.0F, 2.0F, 3.0F}) {
      rig.view->setZoom(zoom);
      const auto pixels = rig.until([&] {
        return !rig.view->holding()
            && rig.view->rendering() == 0
            && std::ranges::contains(rig.view->residentPages(), std::size_t{0});
      });
      TEST_CHECK(!rig.view->failure(0).has_value());
      TEST_CHECK(distance(pixels.at(60, 60), {200, 40, 40}) < 30);
    }
  }

  // At 300% in panes of 590, 2,000 and 3,000 pixels a page box ends up with its picture or a sentence, never neither.
  void aPageBoxNeverStaysEmpty(::test::SceneCapture& capture, const fs::path& folder) {
    const auto bytes = luciole::test::pdf::document({{.width = 6000, .height = 6000, .rgb = {200, 40, 40}}});
    for (const int pane : {590, 2000, 3000}) {
      Rig rig(capture, folder / std::format("never-empty-{}.pdf", pane), bytes);
      rig.width = pane;
      rig.view->setZoom(3.0F);
      const auto pixels = rig.until([&] {
        return !rig.view->holding()
            && rig.view->rendering() == 0
            && (rig.view->failure(0).has_value() || std::ranges::contains(rig.view->residentPages(), std::size_t{0}));
      });
      TEST_CHECK(!rig.view->failure(0).has_value());
      TEST_CHECK(distance(pixels.at(60, 60), {200, 40, 40}) < 30);
    }
  }

  // A page whose render keeps running out of time is asked three times, at the full size and at two halvings, and then
  // says so in its box.
  void aPageThatKeepsTimingOutIsAskedThreeTimes(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "never.pdf", luciole::test::pdf::ruled());
    rig.width = 1200;
    rig.height = 300;
    ::setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", "1", 1);
    rig.until([&] { return !rig.view->holding() && rig.view->rendering() == 0 && rig.view->failure(0).has_value(); });
    ::unsetenv("LUCIOLE_PROVIDER_TIMEOUT_MS");
    TEST_CHECK(rig.view->failure(0) == luciole::PdfFailure::TimedOut);
    for (int i = 0; i < 10; ++i) {
      rig.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    TEST_CHECK(rig.view->rendersStarted() == 3);
    TEST_CHECK(rig.view->noteOf(0) == "This page took too long to draw.");
    // The sentence is in the part of the box that is in view, not at the middle of a box taller than the view.
    const auto* note = rig.view->noteLabelOf(0);
    TEST_CHECK(note != nullptr && note->y() >= 0 && note->y() + note->height() <= static_cast<float>(rig.height));
  }

  // The sentence of a failed page lies inside its own box, also when only a sliver of the page is in view.
  void aSentenceStaysInsideItsPageBox(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "sliver.pdf", luciole::test::pdf::ruled(2));
    rig.width = 1200;
    ::setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", "1", 1);
    rig.until([&] { return !rig.view->holding() && rig.view->rendering() == 0 && rig.view->failure(0).has_value(); });
    ::unsetenv("LUCIOLE_PROVIDER_TIMEOUT_MS");
    const auto& layout = rig.view->layout();
    const float page = layout.pageHeight(0);
    // From a sliver of 5 pixels at the bottom of page 0 to 5 pixels at its top.
    for (const float shown : {5.0F, 12.0F, page - 5}) {
      rig.view->scrollTo(0, layout.pageTop(0) + page - shown);
      rig.frame();
      const auto* note = rig.view->noteLabelOf(0);
      TEST_CHECK(note != nullptr);
      const float top = layout.pageTop(0) - rig.view->scrollY();
      const float left = layout.pageLeft() - rig.view->scrollX();
      TEST_CHECK(note->y() >= top && note->y() + note->height() <= top + page);
      TEST_CHECK(note->x() >= left && note->x() + note->width() <= left + layout.pageWidth());
    }
  }

  // A listing that is wrong about a page's shape is corrected by the render, and the page at the top stays put.
  void aWrongShapeIsCorrectedWithoutJumping(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "shape.pdf", luciole::test::pdf::plain(6));
    // The document's pages are 595 by 842; the listing says they are square.
    auto square = rig.info;
    for (auto& shape : square.shapes) {
      shape = {100, 100};
    }
    rig.view->setDocument(square, {});
    rig.frame();
    TEST_CHECK(std::fabs(rig.view->layout().pageHeight(0) - 376.0F) < 0.5F);
    rig.view->scrollTo(0, rig.view->layout().pageTop(2) + (0.5F * rig.view->layout().pageHeight(2)));
    rig.settle();
    const float expected = 376.0F * 842.0F / 595.0F;
    // Pages in reach were corrected, to within what the first, small render can tell of the shape.
    TEST_CHECK(std::fabs(rig.view->layout().pageHeight(2) - expected) < 2.5F);
    const auto place = rig.view->layout().placeAt(rig.view->scrollY());
    TEST_CHECK(place.page == 2 && std::fabs(place.within - 0.5F) < 0.02F);
  }

  // Every page's listing is wrong, so every page is corrected as it comes: that moves the pages but cancels and
  // restarts nothing. Each page is rendered once, or twice when its corrected box needs a larger step of pixels.
  void correctionsDoNotRestartRenders(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "churn.pdf", luciole::test::pdf::plain(12));
    auto square = rig.info;
    for (auto& shape : square.shapes) {
      shape = {100, 100};
    }
    rig.view->setDocument(square, {});
    rig.height = 500;
    (void)rig.settle();
    const auto resident = rig.view->residentPages().size();
    TEST_CHECK(resident >= 2);
    TEST_CHECK(rig.view->rendersStarted() <= resident + 2);
  }

  // Pages above 1,024 pixels really arrive: on an output of scale 2, and at 200% and 300% zoom at scale 1; their
  // pictures are as large as asked, and the texture budget holds with such pictures resident.
  void largePagesArrive(::test::SceneCapture& capture, const fs::path& folder) {
    const std::size_t cap = PdfPagesView::kMostTextures * 2048U * 2048U * 4U;
    struct Case {
      float scale;
      float zoom;
    };
    for (const auto [scale, zoom] : {Case{2.0F, 1.0F}, Case{1.0F, 2.0F}, Case{1.0F, 3.0F}, Case{2.0F, 3.0F}}) {
      Rig rig(capture, folder / "large.pdf", luciole::test::pdf::plain(30));
      rig.scale = scale;
      rig.view->setZoom(zoom);
      auto pixels = rig.settle();
      TEST_CHECK(!rig.view->failure(0).has_value());
      TEST_CHECK(std::ranges::contains(rig.view->residentPages(), 0));
      // Most of an A4 page's width at this size: 1,024 pixels or more on the longer side.
      const float longer = std::max(rig.view->layout().pageWidth(), rig.view->layout().pageHeight(0)) * scale;
      TEST_CHECK(longer > 1024);
      TEST_CHECK(rig.view->textureBytes() >= 1024U * 700U * 4U);
      TEST_CHECK(distance(rig.middleOf(pixels, 0), shade(0)) < 8);
      // Scroll through a few pages: the bound holds with the large pictures resident.
      for (int step = 0; step < 12; ++step) {
        rig.view->scrollTo(rig.view->scrollX(), rig.view->scrollY() + 700);
        rig.frame();
        TEST_CHECK(rig.view->residentPages().size() <= PdfPagesView::kMostTextures);
        TEST_CHECK(rig.view->textureBytes() <= cap);
      }
      pixels = rig.settle();
      TEST_CHECK(rig.view->textureBytes() >= 1024U * 700U * 4U);
      TEST_CHECK(!rig.view->failure(rig.view->layout().placeAt(rig.view->scrollY()).page).has_value());
      if (scale == 2.0F && zoom == 3.0F) {
        keep(pixels, "large-scale2-zoom3");
      }
    }
  }

  // Very tall pages in a narrow pane arrive with their own proportions, whole or with only a part in view.
  void veryTallPagesArrive(::test::SceneCapture& capture, const fs::path& folder) {
    struct Case {
      int width;
      int height;
    };
    for (const auto [width, height] : {Case{300, 5000}, Case{200, 1500}, Case{300, 3000}, Case{300, 4200}}) {
      Rig rig(
          capture, folder / "tall.pdf",
          luciole::test::pdf::document({{.width = width, .height = height, .rgb = {200, 40, 40}}})
      );
      rig.width = 240;
      auto pixels = rig.settle();
      TEST_CHECK(!rig.view->failure(0).has_value());
      TEST_CHECK(std::ranges::contains(rig.view->residentPages(), 0));
      const auto [pictureWidth, pictureHeight] = rig.view->pictureSize(0);
      TEST_CHECK(
          pictureHeight <= 2048
          && static_cast<float>(pictureHeight) >= std::min(2048.0F, rig.view->layout().pageHeight(0)) - 1
      );
      TEST_CHECK(
          std::fabs(
              (static_cast<float>(pictureWidth) / static_cast<float>(pictureHeight))
              - (static_cast<float>(width) / static_cast<float>(height))
          )
          < 0.01F
      );
      // The box is far taller than the viewport; the part in view is the page's color, also halfway down.
      TEST_CHECK(rig.view->layout().pageHeight(0) > static_cast<float>(rig.height) || height < 2000);
      TEST_CHECK(distance(rig.middleOf(pixels, 0), {200, 40, 40, 255}) < 8);
      rig.view->scrollTo(0, rig.view->layout().pageHeight(0) / 2);
      pixels = rig.settle();
      TEST_CHECK(!rig.view->failure(0).has_value());
      TEST_CHECK(distance(rig.middleOf(pixels, 0), {200, 40, 40, 255}) < 8);
    }
  }

  // The wheel scrolls up and down, and sideways with the other axis once zoomed; the bars follow.
  void theWheelAndTheBarsScroll(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "wheel.pdf", luciole::test::pdf::plain(12));
    rig.settle();
    TEST_CHECK(rig.view->verticalBar().visible());
    TEST_CHECK(!rig.view->horizontalBar().visible());
    TEST_CHECK(rig.wheel(200, 250, true, 2));
    rig.frame();
    TEST_CHECK(rig.view->scrollY() > 0);
    TEST_CHECK(!rig.wheel(200, 250, false, 2)); // nothing to scroll sideways at 100%
    rig.view->setZoom(2.0F);
    rig.frame();
    TEST_CHECK(rig.view->horizontalBar().visible());
    const float before = rig.view->scrollX();
    TEST_CHECK(rig.wheel(200, 250, false, 2));
    rig.frame();
    TEST_CHECK(rig.view->scrollX() > before);
    rig.view->scrollTo(-50, -50);
    TEST_CHECK(rig.view->scrollX() == 0 && rig.view->scrollY() == 0);
  }

  // Hidden, the view holds no picture and no render; shown again, the pages come back.
  void aHiddenViewHoldsNothing(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "hidden.pdf", luciole::test::pdf::plain(5));
    rig.settle();
    TEST_CHECK(!rig.view->residentPages().empty());
    rig.view->setShown(false);
    rig.frame();
    TEST_CHECK(rig.view->residentPages().empty() && rig.view->textureBytes() == 0 && rig.view->rendering() == 0);
    rig.view->setShown(true);
    rig.settle();
    TEST_CHECK(!rig.view->residentPages().empty());
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  const luciole::test::TempFolder folder("pdf-pages-view");
  pagesStartAsBoxesAndFill(*capture, folder.path());
  scrollingKeepsTheTexturesWithinTheBudget(*capture, folder.path());
  aJumpAsksOnlyForTheEnd(*capture, folder.path());
  zoomKeepsThePlace(*capture, folder.path());
  requestsWaitForTheLayoutToSettle(*capture, folder.path());
  aFailedPageSaysSo(*capture, folder.path());
  aHugePageShowsItsContentAtEverySize(*capture, folder.path());
  aPageThatKeepsTimingOutIsAskedThreeTimes(*capture, folder.path());
  aPageBoxNeverStaysEmpty(*capture, folder.path());
  aSentenceStaysInsideItsPageBox(*capture, folder.path());
  aWrongShapeIsCorrectedWithoutJumping(*capture, folder.path());
  veryTallPagesArrive(*capture, folder.path());
  largePagesArrive(*capture, folder.path());
  correctionsDoNotRestartRenders(*capture, folder.path());
  theWheelAndTheBarsScroll(*capture, folder.path());
  aHiddenViewHoldsNothing(*capture, folder.path());
  std::println("pdf-pages-view: all checks passed");
  return 0;
}
