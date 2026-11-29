#pragma once

#include "thumbnails/pdf_pages.h"

#include <cstddef>
#include <vector>

namespace luciole {
  // Margins of the page stack, in logical pixels.
  struct PdfPageSpacing {
    float side = 0; // left and right of a page that fits the width
    float gap = 0;  // between pages
    float edge = 0; // above the first page and below the last
  };

  // Where the pages of a document lie, in content coordinates: stacked at the pane's width times a zoom, each as tall
  // as its own shape asks. 100% is a page that fits the width between the side margins.
  class PdfPageLayout {
  public:
    // The most pages one band of the content holds; more tiny pages than this in a band are left out.
    static constexpr std::size_t kMostInBand = 32;
    // A page's height over width is kept between these, so no box is empty or infinite.
    static constexpr float kMinRatio = 1e-3F;
    static constexpr float kMaxRatio = 1e3F;

    explicit PdfPageLayout(PdfPageSpacing spacing);

    // The shapes' heights over widths replace the pages.
    void setShapes(const std::vector<PdfShape>& shapes);
    // The pane's width and the zoom factor; true when the layout changed.
    bool setWidth(float width);
    bool setZoom(float zoom);
    // Corrects page `page`'s height over width from what its render showed; true when it moved the page by `slack`
    // of its ratio or more, half a percent by default. A page that is not there and a ratio that is not positive and
    // finite change nothing.
    bool correct(std::size_t page, float ratio, float slack = 0.005F);

    std::size_t count() const noexcept { return m_ratios.size(); }
    float pageWidth() const noexcept { return m_pageWidth; }
    float pageHeight(std::size_t page) const { return m_pageWidth * m_ratios[page]; }
    float pageTop(std::size_t page) const { return m_tops[page]; }
    // Of the pages and their margins, to the bottom of the last.
    float height() const noexcept { return m_height; }
    // The pane's width, or more when the pages are wider than it.
    float contentWidth() const noexcept;
    // Where the pages start across: at the side margin, or centered when they are narrower than the pane.
    float pageLeft() const noexcept;

    // The pages in [first, last) cross the band from `top` to `bottom`, at most kMostInBand.
    struct Window {
      std::size_t first = 0;
      std::size_t last = 0;
    };
    Window visible(float top, float bottom) const;

    // A place in the content: a page, and how far down it, in fractions of its height.
    struct Place {
      std::size_t page = 0;
      float within = 0;
    };
    Place placeAt(float y) const;
    float yOf(const Place& place) const;

  private:
    void arrange();

    PdfPageSpacing m_spacing;
    std::vector<float> m_ratios;
    std::vector<float> m_tops;
    float m_width = 0;
    float m_zoom = 1;
    float m_pageWidth = 1;
    float m_height = 0;
  };
} // namespace luciole
