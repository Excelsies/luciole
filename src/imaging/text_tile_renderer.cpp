#include "imaging/text_tile_renderer.h"

#include "imaging/text_tile_lines.h"
#include "imaging/text_tile_placement.h"

#include <algorithm>
#include <cairo.h>
#include <cmath>
#include <format>
#include <memory>
#include <tuple>
#include <utility>

namespace luciole {
  namespace {
    using text_tiles::clampOr;
    using text_tiles::kHeadingScale;
    using text_tiles::kMark;
    using text_tiles::Paint;
    using text_tiles::Piece;
    using text_tiles::pixels;

    constexpr double kMinWidth = 32.0;
    constexpr double kPlainContrast = 4.5; // WCAG AA for body text
    constexpr double kRoleContrast = 3.0;  // and for the rest

    double linear(float value) {
      const double v = std::clamp(static_cast<double>(value), 0.0, 1.0);
      return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    }

    double luminance(const Color& c) {
      return (0.2126 * linear(c.r)) + (0.7152 * linear(c.g)) + (0.0722 * linear(c.b));
    }

    double contrast(const Color& a, const Color& b) {
      const double la = luminance(a);
      const double lb = luminance(b);
      return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
    }

    // The theme the selected text is drawn with: the selection fill replaces the code pill behind inline code, as it
    // replaces a code block's ground, and a role under its contrast floor on the fill takes selectedText.
    TextTileTheme selectedThemeOf(TextTileTheme theme) {
      theme.codeBackground = theme.selection;
      if (!theme.selectedText) {
        return theme;
      }
      for (std::size_t role = 0; role < theme.roles.size(); ++role) {
        const bool plain = role == static_cast<std::size_t>(formats::StyleRole::Plain);
        theme.roles[role] = selectedTextColor(theme.roles[role], plain, theme.selection, *theme.selectedText);
      }
      return theme;
    }

    struct RegionFree {
      void operator()(cairo_region_t* region) const { cairo_region_destroy(region); }
    };

    using RegionPtr = std::unique_ptr<cairo_region_t, RegionFree>;

    void addRectangles(cairo_t* cr, const cairo_region_t* region) {
      for (int i = 0; i < cairo_region_num_rectangles(region); ++i) {
        cairo_rectangle_int_t r{};
        cairo_region_get_rectangle(region, i, &r);
        cairo_rectangle(cr, r.x, r.y, r.width, r.height);
      }
    }

    // Draws `draw` within `area`: with `inside` false where the selection is not, true where it is, so a stretch of
    // text or a mark is painted in the colors of the pixels it lies on. Without a selection it is drawn once, not
    // inside.
    template <class Draw>
    void paintBySelection(cairo_t* cr, const cairo_region_t* selected, const cairo_rectangle_int_t& area, Draw draw) {
      if (selected == nullptr) {
        draw(false);
        return;
      }
      const RegionPtr outside(cairo_region_create_rectangle(&area));
      cairo_region_subtract(outside.get(), selected);
      const RegionPtr inside(cairo_region_copy(selected));
      cairo_region_intersect_rectangle(inside.get(), &area);
      for (const auto& [region, isInside] : {std::pair{outside.get(), false}, std::pair{inside.get(), true}}) {
        cairo_save(cr);
        addRectangles(cr, region);
        cairo_clip(cr);
        draw(isInside);
        cairo_restore(cr);
      }
    }
  } // namespace

  void TextTileLayout::State::drawMarker(cairo_t* cr, const Piece& piece, const cairo_region_t* selected) const {
    const auto layout = text_tiles::plainLayout(context.get(), proseFont.get(), blockOf(piece).marker);
    const auto box = text_tiles::logicalBox(layout.get());
    const auto x = piece.textX - em(0.4) - box.width;
    const cairo_rectangle_int_t area{
        .x = static_cast<int>(std::floor(x)),
        .y = piece.y,
        .width = static_cast<int>(std::ceil(box.width)) + 1,
        .height = piece.height
    };
    paintBySelection(cr, selected, area, [&](bool inside) {
      const auto& color =
          (inside ? selectedTheme : theme).roles[static_cast<std::size_t>(formats::StyleRole::Punctuation)];
      cairo_set_source_rgba(cr, color.r, color.g, color.b, color.a);
      cairo_move_to(cr, x, piece.textY);
      pango_cairo_show_layout(cr, layout.get());
    });
  }

  void TextTileLayout::State::drawPiece(
      cairo_t* cr, const Piece& piece, TextTile& tile, const cairo_region_t* selected
  ) const {
    const auto& block = blockOf(piece);
    const auto line = lineOf(piece);
    const bool code = block.kind == BlockKind::Code;
    const int visible = piece.clipped ? piece.width - markWidth : piece.width;
    cairo_save(cr);
    if (code || block.kind == BlockKind::Table) {
      cairo_rectangle(cr, code ? piece.textX : piece.x, piece.y, visible, piece.height);
      cairo_clip(cr);
    }
    const cairo_rectangle_int_t bounds{.x = piece.x, .y = piece.y, .width = piece.width, .height = piece.height};
    if (selected != nullptr && cairo_region_contains_rectangle(selected, &bounds) != CAIRO_REGION_OVERLAP_OUT) {
      // The text outside the selection in its own colors, the text inside in the selected ones, on the same pixels the
      // selection fill covers, so no glyph edge is drawn twice.
      const RegionPtr outside(cairo_region_create_rectangle(&bounds));
      cairo_region_subtract(outside.get(), selected);
      cairo_save(cr);
      addRectangles(cr, outside.get());
      cairo_clip(cr);
      cairo_move_to(cr, piece.textX, piece.textY);
      pango_cairo_show_layout(cr, line.layout.get());
      cairo_restore(cr);
      const RegionPtr inside(cairo_region_copy(selected));
      cairo_region_intersect_rectangle(inside.get(), &bounds);
      cairo_save(cr);
      addRectangles(cr, inside.get());
      cairo_clip(cr);
      cairo_move_to(cr, piece.textX, piece.textY);
      pango_cairo_show_layout(cr, selectedLineOf(piece).layout.get());
      cairo_restore(cr);
    } else {
      cairo_move_to(cr, piece.textX, piece.textY);
      pango_cairo_show_layout(cr, line.layout.get());
    }
    cairo_restore(cr);
    if (piece.clipped) {
      const auto mark = text_tiles::plainLayout(context.get(), codeFont.get(), kMark);
      const cairo_rectangle_int_t area{
          .x = static_cast<int>(std::floor(piece.textX + visible)),
          .y = piece.y,
          .width = markWidth + 1,
          .height = piece.height
      };
      paintBySelection(cr, selected, area, [&](bool inside) {
        const auto& color =
            (inside ? selectedTheme : theme).roles[static_cast<std::size_t>(formats::StyleRole::Comment)];
        cairo_set_source_rgba(cr, color.r, color.g, color.b, color.a);
        cairo_move_to(cr, piece.textX + visible, piece.textY);
        pango_cairo_show_layout(cr, mark.get());
      });
    }
    const auto& swatches = block.lines[piece.line].swatches;
    for (std::size_t k = 0; k < line.swatchBytes.size() && k < swatches.size(); ++k) {
      const auto square = text_tiles::swatchSquare(line, k, piece.textX, piece.textY);
      if (code && square.x + square.size > piece.textX + visible) {
        break;
      }
      text_tiles::drawSwatch(cr, square, swatches[k].color, theme, std::min(rule(), square.size / 2));
      tile.swatches.push_back({.x = square.x, .y = square.y, .size = square.size, .color = swatches[k].color});
    }
    if (piece.line == 0 && !block.marker.empty()) {
      drawMarker(cr, piece, selected);
    }
  }

  Color selectedTextColor(const Color& own, bool plain, const Color& selection, const Color& selectedText) {
    return contrast(own, selection) < (plain ? kPlainContrast : kRoleContrast) ? selectedText : own;
  }

  TextTileLayout::TextTileLayout(
      std::shared_ptr<const formats::StyledDocument> document, const TextTileOptions& options
  )
      : m_state(std::make_unique<State>()) {
    auto& state = *m_state;
    state.document = document ? std::move(document) : std::make_shared<const formats::StyledDocument>();
    state.theme = options.theme;
    state.selectedTheme = selectedThemeOf(options.theme);
    state.codeFamily = options.fonts.code;
    state.scale = clampOr(options.scale, text_tiles::kMinScale, text_tiles::kMaxScale, 1.0);
    const double width = clampOr(options.width, kMinWidth, kMaxTextTileWidth, TextTileOptions{}.width);
    state.requested = std::clamp(pixels(width * state.scale), 1, kMaxTextTileWidth);
    state.codeEm = text_tiles::emOf(options.fonts.codeSize, TextTileFonts{}.codeSize, state.scale);
    state.proseEm = text_tiles::emOf(options.fonts.proseSize, TextTileFonts{}.proseSize, state.scale);
    state.codeFont = text_tiles::fontOf(options.fonts.code, state.codeEm, false);
    state.proseFont = text_tiles::fontOf(options.fonts.prose, state.proseEm, false);
    for (std::size_t level = 0; level < kHeadingScale.size(); ++level) {
      state.headingFonts[level] = text_tiles::fontOf(options.fonts.prose, state.proseEm * kHeadingScale[level], true);
    }
    state.fontMap.reset(pango_cairo_font_map_new());
    state.context = text_tiles::contextOf(state.fontMap.get());
    state.layoutDocument();
    state.selection = options.selection;
  }

  TextTileLayout::~TextTileLayout() = default;
  TextTileLayout::TextTileLayout(TextTileLayout&&) noexcept = default;
  TextTileLayout& TextTileLayout::operator=(TextTileLayout&&) noexcept = default;

  void TextTileLayout::setSelection(const std::optional<TextSelectionRange>& range) { m_state->selection = range; }

  int TextTileLayout::width() const { return m_state->width; }

  int TextTileLayout::height() const { return m_state->height; }

  std::size_t TextTileLayout::tileCount() const {
    return static_cast<std::size_t>((m_state->height + kTextTileHeight - 1) / kTextTileHeight);
  }

  bool TextTileLayout::truncated() const { return m_state->truncated; }

  std::expected<TextTile, std::string> TextTileLayout::renderTile(std::size_t index) {
    const auto& state = *m_state;
    if (index >= tileCount()) {
      return std::unexpected(
          std::format("tile {} is past the layout's {} tiles", index, tileCount()) // check-i18n:ignore-line
      );
    }
    TextTile tile;
    tile.top = static_cast<int>(index) * kTextTileHeight;
    tile.width = state.width;
    tile.height = std::min(kTextTileHeight, state.height - tile.top);
    cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, tile.width, tile.height);
    cairo_t* cr = cairo_create(surface);
    if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
      const std::string reason = cairo_status_to_string(cairo_status(cr));
      cairo_destroy(cr);
      cairo_surface_destroy(surface);
      return std::unexpected("cannot draw a text tile: " + reason);
    }
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    const auto& background = state.theme.background;
    cairo_set_source_rgba(cr, background.r, background.g, background.b, background.a);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_translate(cr, 0, -tile.top);
    const int bottom = tile.top + tile.height;
    for (const auto paint : {Paint::CodeBackground, Paint::Outline}) {
      const auto& color = paint == Paint::CodeBackground ? state.theme.codeBackground : state.theme.outline;
      for (const auto& d : state.decorations) {
        if (d.paint == paint && d.y < bottom && d.y + d.height > tile.top) {
          text_tiles::fillRect(cr, color, d.x, d.y, d.width, d.height);
        }
      }
    }
    RegionPtr selected;
    if (state.selection) {
      selected.reset(cairo_region_create());
      // Whole device pixels, so the edges stay flat.
      for (const auto& box : selectionBoxes(state.selection->first, state.selection->second, tile.top, bottom)) {
        const int left = static_cast<int>(std::floor(box.x));
        const int top = static_cast<int>(std::floor(box.y));
        const int width = static_cast<int>(std::ceil(box.x + box.width)) - left;
        const int height = static_cast<int>(std::ceil(box.y + box.height)) - top;
        text_tiles::fillRect(cr, state.theme.selection, left, top, width, height);
        const cairo_rectangle_int_t rectangle{.x = left, .y = top, .width = width, .height = height};
        cairo_region_union_rectangle(selected.get(), &rectangle);
      }
    }
    const auto first =
        std::ranges::partition_point(state.pieces, [&](const Piece& p) { return p.bottom() <= tile.top; });
    for (auto it = first; it != state.pieces.end() && it->y < bottom; ++it) {
      state.drawPiece(cr, *it, tile, selected.get());
    }
    cairo_destroy(cr);
    text_tiles::copyPixels(surface, tile.width, tile.height, tile.rgba);
    cairo_surface_destroy(surface);
    return tile;
  }

  std::optional<TextBox> TextTileLayout::characterBox(const TextPosition& position) {
    const auto& state = *m_state;
    if (position.block >= state.blockPieces.size() || position.line >= state.blockPieces[position.block].count) {
      return std::nullopt;
    }
    const auto& piece = state.pieces[state.blockPieces[position.block].first + position.line];
    if (piece.y >= state.height) {
      return std::nullopt;
    }
    return text_tiles::characterBox(state.lineOf(piece), position.column, piece.textX, piece.textY);
  }

  std::optional<TextPosition> TextTileLayout::positionAt(double x, double y) {
    const auto& state = *m_state;
    if (!std::isfinite(x) || !std::isfinite(y) || y < 0.0 || y >= state.height) {
      return std::nullopt;
    }
    const auto found = std::ranges::partition_point(state.pieces, [&](const Piece& p) { return p.bottom() <= y; });
    if (found == state.pieces.end() || found->y > y) {
      return std::nullopt;
    }
    // Cells of a table row share a top: take the cell under x, or the nearest one left of it.
    auto hit = found;
    for (auto it = found; it != state.pieces.end() && it->y == found->y; ++it) {
      if (x >= it->x) {
        hit = it;
      }
    }
    const auto line = state.lineOf(*hit);
    int index = 0;
    int trailing = 0;
    pango_layout_xy_to_index(
        line.layout.get(), pixels((x - hit->textX) * PANGO_SCALE), pixels((y - hit->textY) * PANGO_SCALE), &index,
        &trailing
    );
    return TextPosition{.block = hit->block, .line = hit->line, .column = text_tiles::columnAt(line, index, trailing)};
  }

  namespace {
    struct IterFree {
      void operator()(PangoLayoutIter* iter) const { pango_layout_iter_free(iter); }
    };

    // Pango's units of the x ranges of bytes [begin, end) of each row of the line's layout, as boxes in device pixels.
    void addRowBoxes(
        const text_tiles::LineLayout& line, int begin, int end, double originX, double originY,
        std::vector<TextBox>& out
    ) {
      const std::unique_ptr<PangoLayoutIter, IterFree> iter(pango_layout_get_iter(line.layout.get()));
      // One pass per row of the layout, which pango_layout_iter_next_line ends.
      do {
        PangoRectangle extents{};
        pango_layout_iter_get_line_extents(iter.get(), nullptr, &extents);
        int* ranges = nullptr;
        int count = 0;
        pango_layout_line_get_x_ranges(pango_layout_iter_get_line_readonly(iter.get()), begin, end, &ranges, &count);
        for (int i = 0; i < count; ++i) {
          const TextBox next{
              .x = originX + (static_cast<double>(ranges[2 * i]) / PANGO_SCALE),
              .y = originY + (static_cast<double>(extents.y) / PANGO_SCALE),
              .width = static_cast<double>(ranges[(2 * i) + 1] - ranges[2 * i]) / PANGO_SCALE,
              .height = static_cast<double>(extents.height) / PANGO_SCALE
          };
          // Pango gives a range per run of text; those that touch on a row are one box.
          if (!out.empty() && out.back().y == next.y && next.x <= out.back().x + out.back().width + 0.5) {
            out.back().width = std::max(out.back().width, next.x + next.width - out.back().x);
          } else {
            out.push_back(next);
          }
        }
        g_free(ranges);
      } while (pango_layout_iter_next_line(iter.get()));
    }
  } // namespace

  std::vector<TextBox>
  TextTileLayout::selectionBoxes(const TextPosition& from, const TextPosition& to, int top, int bottom) {
    const auto& state = *m_state;
    const auto order = [](const TextPosition& p) { return std::tuple(p.block, p.line, p.column); };
    const auto& first = order(to) < order(from) ? to : from;
    const auto& last = order(to) < order(from) ? from : to;
    if (order(first) == order(last)) {
      return {}; // an empty range selects nothing, a table's cells included
    }
    const auto indexOf = [&](const TextPosition& p) -> std::optional<std::size_t> {
      if (p.block >= state.blockPieces.size() || p.line >= state.blockPieces[p.block].count) {
        return std::nullopt;
      }
      return state.blockPieces[p.block].first + p.line;
    };
    std::vector<TextBox> boxes;
    const auto head = indexOf(first);
    const auto tail = indexOf(last);
    if (!head || !tail) {
      return boxes;
    }
    for (std::size_t index = *head; index <= *tail && index < state.pieces.size(); ++index) {
      const auto& piece = state.pieces[index];
      if (piece.y >= state.height || piece.y >= bottom) {
        break;
      }
      if (piece.bottom() <= top) {
        continue;
      }
      const auto line = state.lineOf(piece);
      const auto columns = line.columnBytes.size() - 1;
      const bool cell = state.blockOf(piece).kind == formats::BlockKind::Table;
      const auto begin = cell || index != *head ? 0 : std::min(first.column, columns);
      const auto end = cell || index != *tail ? columns : std::min(last.column, columns);
      if (begin < end) {
        addRowBoxes(line, line.columnBytes[begin], line.columnBytes[end], piece.textX, piece.textY, boxes);
      }
    }
    return boxes;
  }

  std::vector<int> TextTileLayout::lineTops() const {
    const auto& state = *m_state;
    std::vector<int> tops;
    tops.reserve(state.pieces.size());
    for (const auto& piece : state.pieces) { // in document order, by top
      if (piece.y >= state.height) {
        break;
      }
      tops.push_back(piece.y);
    }
    return tops;
  }
} // namespace luciole
