#include "ui/workbench/pdf_page_layout.h"

#include <algorithm>
#include <cmath>

namespace luciole {
  PdfPageLayout::PdfPageLayout(PdfPageSpacing spacing) : m_spacing(spacing) { arrange(); }

  void PdfPageLayout::setShapes(const std::vector<PdfShape>& shapes) {
    m_ratios.clear();
    m_ratios.reserve(shapes.size());
    // Bounded by the shapes, which a reader keeps to kMaxPdfPages.
    for (const auto& shape : shapes) {
      const float ratio = shape.height / shape.width;
      m_ratios.push_back(
          std::isfinite(shape.width)
                  && std::isfinite(shape.height)
                  && shape.width > 0
                  && shape.height > 0
                  && !std::isnan(ratio)
              ? std::clamp(ratio, kMinRatio, kMaxRatio)
              : 1.0F
      );
    }
    arrange();
  }

  bool PdfPageLayout::setWidth(float width) {
    if (!std::isfinite(width) || width < 0 || width == m_width) {
      return false;
    }
    m_width = width;
    arrange();
    return true;
  }

  bool PdfPageLayout::setZoom(float zoom) {
    if (!std::isfinite(zoom) || zoom <= 0 || zoom == m_zoom) {
      return false;
    }
    m_zoom = zoom;
    arrange();
    return true;
  }

  bool PdfPageLayout::correct(std::size_t page, float ratio, float slack) {
    if (page >= m_ratios.size() || !std::isfinite(ratio) || ratio <= 0) {
      return false;
    }
    const float clamped = std::clamp(ratio, kMinRatio, kMaxRatio);
    if (std::fabs(clamped - m_ratios[page]) < slack * m_ratios[page]) {
      return false;
    }
    m_ratios[page] = clamped;
    arrange();
    return true;
  }

  void PdfPageLayout::arrange() {
    m_pageWidth = std::max(1.0F, std::max(1.0F, m_width - (2 * m_spacing.side)) * m_zoom);
    m_tops.resize(m_ratios.size());
    float y = m_spacing.edge;
    // Bounded by the pages.
    for (std::size_t i = 0; i < m_ratios.size(); ++i) {
      m_tops[i] = y;
      y += (m_pageWidth * m_ratios[i]) + m_spacing.gap;
    }
    m_height = m_ratios.empty() ? 2 * m_spacing.edge : y - m_spacing.gap + m_spacing.edge;
  }

  float PdfPageLayout::contentWidth() const noexcept { return std::max(m_width, m_pageWidth + (2 * m_spacing.side)); }

  float PdfPageLayout::pageLeft() const noexcept {
    return m_pageWidth + (2 * m_spacing.side) >= m_width ? m_spacing.side : (m_width - m_pageWidth) / 2;
  }

  PdfPageLayout::Window PdfPageLayout::visible(float top, float bottom) const {
    if (m_ratios.empty() || !(bottom > top)) {
      return {};
    }
    // The first page that ends after `top`: the one `top` is in, or the one after it when `top` is in the gap.
    auto first = placeAt(top).page;
    if (m_tops[first] + pageHeight(first) <= top) {
      ++first;
    }
    // The first page that starts at or after `bottom`.
    auto last = static_cast<std::size_t>(std::lower_bound(m_tops.begin(), m_tops.end(), bottom) - m_tops.begin());
    last = std::min(last, first + kMostInBand);
    return {first, std::max(first, last)};
  }

  PdfPageLayout::Place PdfPageLayout::placeAt(float y) const {
    if (m_ratios.empty()) {
      return {};
    }
    const auto after = std::upper_bound(m_tops.begin(), m_tops.end(), y) - m_tops.begin();
    const auto page = static_cast<std::size_t>(std::max<std::ptrdiff_t>(after - 1, 0));
    return {page, (y - m_tops[page]) / pageHeight(page)};
  }

  float PdfPageLayout::yOf(const Place& place) const {
    if (m_ratios.empty()) {
      return 0;
    }
    const auto page = std::min(place.page, m_ratios.size() - 1);
    return m_tops[page] + (place.within * pageHeight(page));
  }
} // namespace luciole
