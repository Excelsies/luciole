#include "test_check.h"
#include "thumbnails/pdf_pages.h"
#include "ui/workbench/pdf_page_layout.h"

#include <cmath>
#include <print>
#include <vector>

// Where the pages of a document lie in the preview: stacked at the pane's width, zoomed by a factor, found by the
// scroll position, and kept in place across a zoom. Every number is worked out by hand in the comment above it.
namespace {
  using luciole::PdfPageLayout;
  using luciole::PdfShape;

  bool near(float a, float b) { return std::fabs(a - b) < 0.01F; }

  // Pages of 200 by 300, 300 by 200 and 100 by 100 points in a pane 400 wide, 20 from each side, 10 between pages
  // and 10 above the first and below the last.
  PdfPageLayout threePages() {
    PdfPageLayout layout({.side = 20, .gap = 10, .edge = 10});
    layout.setShapes({{200, 300}, {300, 200}, {100, 100}});
    layout.setWidth(400);
    return layout;
  }

  // Fit width 400 - 40 = 360; heights 360 * 1.5 = 540, 360 * 2 / 3 = 240 and 360; tops 10, 10 + 540 + 10 = 560 and
  // 560 + 240 + 10 = 810; the total 810 + 360 + 10 = 1180.
  void pagesFitTheWidthOneUnderAnother() {
    const auto layout = threePages();
    TEST_CHECK(layout.count() == 3);
    TEST_CHECK(near(layout.pageWidth(), 360));
    TEST_CHECK(near(layout.pageHeight(0), 540) && near(layout.pageHeight(1), 240) && near(layout.pageHeight(2), 360));
    TEST_CHECK(near(layout.pageTop(0), 10) && near(layout.pageTop(1), 560) && near(layout.pageTop(2), 810));
    TEST_CHECK(near(layout.height(), 1180));
    TEST_CHECK(near(layout.contentWidth(), 400) && near(layout.pageLeft(), 20));
  }

  // Zoom 2: pages 720 wide, heights 1080, 480 and 720; tops 10, 1100 and 1590; the total 1590 + 720 + 10 = 2320; the
  // content is 720 + 40 = 760 wide and the pages start at the side margin.
  void aLargerZoomWidensTheContent() {
    auto layout = threePages();
    TEST_CHECK(layout.setZoom(2));
    TEST_CHECK(near(layout.pageWidth(), 720) && near(layout.pageHeight(0), 1080));
    TEST_CHECK(near(layout.pageTop(1), 1100) && near(layout.pageTop(2), 1590) && near(layout.height(), 2320));
    TEST_CHECK(near(layout.contentWidth(), 760) && near(layout.pageLeft(), 20));
    TEST_CHECK(!layout.setZoom(2));
  }

  // Zoom 0.5: pages 180 wide in a pane 400 wide: centered, (400 - 180) / 2 = 110 from the left.
  void aSmallerZoomCentersThePages() {
    auto layout = threePages();
    TEST_CHECK(layout.setZoom(0.5F));
    TEST_CHECK(near(layout.pageWidth(), 180) && near(layout.contentWidth(), 400) && near(layout.pageLeft(), 110));
    TEST_CHECK(near(layout.pageHeight(0), 270) && near(layout.height(), 10 + 270 + 10 + 120 + 10 + 180 + 10));
  }

  // The pages crossing a band of the content, by position: in 1180, page 0 covers 10 to 550, page 1 covers 560 to
  // 800 and page 2 covers 810 to 1170.
  void theVisiblePagesAreFoundByPosition() {
    const auto layout = threePages();
    auto window = layout.visible(0, 100);
    TEST_CHECK(window.first == 0 && window.last == 1);
    window = layout.visible(540, 570);
    TEST_CHECK(window.first == 0 && window.last == 2);
    window = layout.visible(551, 559); // in the gap between pages 0 and 1
    TEST_CHECK(window.first == window.last);
    window = layout.visible(700, 900);
    TEST_CHECK(window.first == 1 && window.last == 3);
    window = layout.visible(5000, 6000);
    TEST_CHECK(window.first == window.last);
    window = layout.visible(0, 5000);
    TEST_CHECK(window.first == 0 && window.last == 3);
  }

  // At 680 the viewport top is 120 into page 1 (top 560) of height 240: halfway, 0.5. At zoom 2 that page starts at
  // 1100 and is 480 high, so halfway is 1340.
  void aZoomKeepsThePlaceAtTheTop() {
    auto layout = threePages();
    const auto place = layout.placeAt(680);
    TEST_CHECK(place.page == 1 && near(place.within, 0.5F));
    TEST_CHECK(layout.setZoom(2));
    TEST_CHECK(near(layout.yOf(place), 1340));
    TEST_CHECK(layout.setZoom(1));
    TEST_CHECK(near(layout.yOf(place), 680));
    // Above the first page, and past the end.
    TEST_CHECK(layout.placeAt(0).page == 0 && near(layout.yOf(layout.placeAt(0)), 0));
    TEST_CHECK(layout.placeAt(5000).page == 2 && near(layout.yOf(layout.placeAt(5000)), 5000));
  }

  // A render that comes back with another shape corrects that page's box alone: page 2 at 360 wide, 1.0 tall, becomes
  // 0.5 tall, 180 high.
  void aCorrectedShapeMovesTheNextPages() {
    auto layout = threePages();
    TEST_CHECK(!layout.correct(2, 1.0F));
    TEST_CHECK(layout.correct(2, 0.5F));
    TEST_CHECK(near(layout.pageHeight(2), 180) && near(layout.pageTop(2), 810) && near(layout.height(), 1180 - 180));
    TEST_CHECK(near(layout.pageHeight(0), 540));
    TEST_CHECK(!layout.correct(7, 0.5F));
    TEST_CHECK(!layout.correct(0, 0.0F));
  }

  // A pane narrower than its margins keeps a page one pixel wide; a document without pages has no height beyond its
  // edges.
  void extremesStayFinite() {
    PdfPageLayout layout({.side = 20, .gap = 10, .edge = 10});
    TEST_CHECK(near(layout.height(), 20) && layout.count() == 0);
    layout.setShapes({{100, 100}});
    layout.setWidth(30);
    TEST_CHECK(near(layout.pageWidth(), 1));
    TEST_CHECK(layout.visible(0, 100).last == 1);
  }

  // The most pages one band holds, so a window of tiny pages is bounded.
  void aBandHoldsAtMostAFewPages() {
    PdfPageLayout layout({.side = 0, .gap = 0, .edge = 0});
    layout.setShapes(std::vector<PdfShape>(1000, PdfShape{100, 1}));
    layout.setWidth(10);
    const auto window = layout.visible(0, 1e6F);
    TEST_CHECK(window.last - window.first == PdfPageLayout::kMostInBand);
  }
} // namespace

int main() {
  pagesFitTheWidthOneUnderAnother();
  aLargerZoomWidensTheContent();
  aSmallerZoomCentersThePages();
  theVisiblePagesAreFoundByPosition();
  aZoomKeepsThePlaceAtTheTop();
  aCorrectedShapeMovesTheNextPages();
  extremesStayFinite();
  aBandHoldsAtMostAFewPages();
  std::println("pdf-page-layout: all checks passed");
  return 0;
}
