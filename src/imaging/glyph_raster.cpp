#include "imaging/glyph_raster.h"

#include <algorithm>
#include <cairo.h>
#include <cmath>
#include <cstddef>
#include <memory>

namespace luciole {
  namespace {
    struct SurfaceFree {
      void operator()(cairo_surface_t* surface) const { cairo_surface_destroy(surface); }
    };
    struct CairoFree {
      void operator()(cairo_t* cr) const { cairo_destroy(cr); }
    };

    // A character that one font has whole is not to be put together from two, as when the first one found for its
    // letter lacks its mark. The name of the language leads to a font for all of its script.
    void inOneFont(PangoLayout* layout, std::string_view character) {
      const auto* line = pango_layout_get_line_readonly(layout, 0);
      if (line == nullptr || line->runs == nullptr || line->runs->next == nullptr) {
        return;
      }
      auto* const language = pango_script_get_sample_language(
          static_cast<PangoScript>(g_unichar_get_script(g_utf8_get_char(character.data())))
      );
      if (language == nullptr) {
        return;
      }
      auto* const attributes = pango_attr_list_new();
      pango_attr_list_insert(attributes, pango_attr_language_new(language));
      pango_layout_set_attributes(layout, attributes);
      pango_attr_list_unref(attributes);
    }

    double points(int units) { return static_cast<double>(units) / PANGO_SCALE; }
  } // namespace

  GlyphRaster::GlyphRaster(double textSize, double scale, const std::string& family)
      : m_context(text_tiles::contextOf(pango_cairo_font_map_get_default())) {
    const double em =
        text_tiles::emOf(textSize, 12, text_tiles::clampOr(scale, text_tiles::kMinScale, text_tiles::kMaxScale, 1));
    m_font = text_tiles::fontOf(family, em, false);
    const auto zero = text_tiles::plainLayout(m_context.get(), m_font.get(), "0");
    PangoRectangle box{};
    pango_layout_get_extents(zero.get(), nullptr, &box);
    m_cellWidth = std::max(1, static_cast<int>(std::lround(points(box.width))));
    m_cellHeight = std::max(1, static_cast<int>(std::ceil(points(box.height))));
    m_baseline = static_cast<int>(std::lround(points(pango_layout_get_baseline(zero.get()))));
  }

  GlyphImage GlyphRaster::draw(std::string_view character, std::uint32_t cells, std::uint8_t face) const {
    // The cells stay those of the upright font; a face that is wider is made smaller to fit.
    text_tiles::FontPtr styled;
    if (face != 0) {
      styled.reset(pango_font_description_copy(m_font.get()));
      if ((face & GlyphFace::kBold) != 0) {
        pango_font_description_set_weight(styled.get(), PANGO_WEIGHT_BOLD);
      }
      if ((face & GlyphFace::kItalic) != 0) {
        pango_font_description_set_style(styled.get(), PANGO_STYLE_ITALIC);
      }
    }
    const auto* const font = styled ? styled.get() : m_font.get();
    const auto layout = text_tiles::plainLayout(m_context.get(), font, character);
    inOneFont(layout.get(), character);
    PangoRectangle ink{};
    PangoRectangle box{};
    pango_layout_get_extents(layout.get(), &ink, &box);
    if (ink.width <= 0 || ink.height <= 0) {
      return {};
    }
    const double room = static_cast<double>(cells) * m_cellWidth;
    const double advance = points(box.width);
    // A cell is the font's advance rounded, so its own characters may be up to half a pixel wider.
    const double shrink = advance > room + 0.5 ? room / advance : 1.0;
    const double x = std::max(0.0, std::round((room - (advance * shrink)) / 2));
    const double y = m_baseline - (points(pango_layout_get_baseline(layout.get())) * shrink);
    const auto edge = [&](double value, double low, double high) {
      return static_cast<int>(std::clamp(value, low, high));
    };
    const int left = edge(std::floor(x + (points(ink.x) * shrink)) - 1, -m_cellWidth, room);
    const int top = edge(std::floor(y + (points(ink.y) * shrink)) - 1, -m_cellHeight, m_cellHeight);
    const int right = edge(std::ceil(x + (points(ink.x + ink.width) * shrink)) + 1, left + 1, room + m_cellWidth);
    const int bottom = edge(std::ceil(y + (points(ink.y + ink.height) * shrink)) + 1, top + 1, 2.0 * m_cellHeight);

    GlyphImage out{
        .width = right - left, .height = bottom - top, .left = left, .top = top, .colored = false, .rgba = {}
    };
    const std::unique_ptr<cairo_surface_t, SurfaceFree> surface(
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, out.width, out.height)
    );
    const std::unique_ptr<cairo_t, CairoFree> cr(cairo_create(surface.get()));
    cairo_translate(cr.get(), x - left, y - top);
    cairo_scale(cr.get(), shrink, shrink);
    cairo_set_source_rgb(cr.get(), 1, 1, 1);
    pango_cairo_show_layout(cr.get(), layout.get());
    if (cairo_status(cr.get()) != CAIRO_STATUS_SUCCESS) {
      return {};
    }
    text_tiles::copyPixels(surface.get(), out.width, out.height, out.rgba);
    // White text has as much of each color as it covers.
    for (std::size_t i = 0; i < out.rgba.size() && !out.colored; i += 4) {
      const auto cover = out.rgba[i + 3];
      out.colored = out.rgba[i] != cover || out.rgba[i + 1] != cover || out.rgba[i + 2] != cover;
    }
    return out;
  }
} // namespace luciole
