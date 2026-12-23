#include "desktop_palette_fixtures.h"
#include "formats/styled_text.h"
#include "imaging/text_tile_renderer.h"
#include "text_tile_view_select_rig.h"
#include "ui/controls/text_tile_view_style.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <map>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// How the selection looks on the palettes derived from desktop themes, measured on rendered pixels, and how soon a drag
// shows in the tiles.
namespace {
  using namespace luciole;
  using namespace luciole::test::tiles;
  namespace fixtures = desktop_palette_fixtures;
  using Clock = std::chrono::steady_clock;

  constexpr TextPosition at(std::size_t line, std::size_t column) {
    return {.block = 0, .line = line, .column = column};
  }

  Color colorOfPixel(const Pixel& pixel) { return rgbHex((pixel[0] << 16U) | (pixel[1] << 8U) | pixel[2]); }

  // The most frequent pixel color in a frame's rectangle.
  Pixel commonest(const ::test::GlPixels& pixels, int left, int right, int top, int bottom) {
    std::map<std::uint32_t, std::size_t> seen;
    for (int y = top; y < bottom; ++y) {
      for (int x = left; x < right; ++x) {
        const auto p = pixels.at(x, y);
        ++seen[(static_cast<std::uint32_t>(p[0]) << 16U) | (static_cast<std::uint32_t>(p[1]) << 8U) | p[2]];
      }
    }
    const auto best = std::ranges::max_element(seen, {}, [](const auto& entry) { return entry.second; });
    return {
        static_cast<std::uint8_t>(best->first >> 16U), static_cast<std::uint8_t>(best->first >> 8U),
        static_cast<std::uint8_t>(best->first), 255
    };
  }

  // The darkest or lightest pixel of the rectangle against `ground`: the core of a glyph, in its own color.
  Pixel farthest(const ::test::GlPixels& pixels, int left, int right, int top, int bottom, const Color& ground) {
    Pixel best = bytesOf(ground);
    double most = 1.0;
    for (int y = top; y < bottom; ++y) {
      for (int x = left; x < right; ++x) {
        const double r = fixtures::ratio(colorOfPixel(pixels.at(x, y)), ground);
        if (r > most) {
          most = r;
          best = pixels.at(x, y);
        }
      }
    }
    return best;
  }

  // Text selected on a palette derived from a desktop theme keeps its own contrast: the selection is the container
  // color behind it, as upstream's selectable text draws it, and nothing mixes into the glyphs.
  void selectedTextKeepsItsContrast(::test::SceneCapture& capture) {
    for (const auto& fixture : fixtures::fixtures()) {
      setPalette(fixture.palette);
      SelectRig rig(capture);
      rig.show(textOf("// a note about alpha\nint alpha = 1; // and another\n", "a.cpp"));
      rig.click(rig.point(at(0, 0)));
      rig.key(XKB_KEY_a, KeyMod::Ctrl);
      const auto pixels = rig.rig.frame();
      const auto first = rig.layout()->selectionBoxes(at(0, 0), at(1, 30), 0, 1000);
      TEST_CHECK(first.size() == 2);
      const int top = static_cast<int>(first[0].y);
      const int bottom = static_cast<int>(first[1].y + first[1].height);
      const int left = static_cast<int>(first[0].x);
      const int right = static_cast<int>(first[0].x + first[0].width);
      // The selection as rendered, and the card beside it.
      const auto selection = commonest(pixels, left, right, top, bottom);
      const auto card = commonest(pixels, right + 12, rig.rig.width - 12, top, bottom);
      TEST_CHECK(distance(selection, bytesOf(fixture.palette.primaryContainer)) <= 3);
      TEST_CHECK(distance(card, bytesOf(fixture.palette.surfaceContainerLow)) <= 3);
      const double ownRatio = fixtures::ratio(colorOfPixel(selection), colorOfPixel(card));
      const double upstream = fixtures::ratio(fixture.palette.primaryContainer, fixture.palette.surfaceContainerLow);
      TEST_NEAR(ownRatio, upstream, 0.03); // the same container color as upstream's opaque selection
      // The glyphs of the comment on the first row, and the plain text of the second.
      const auto comment =
          farthest(pixels, left, right, top, static_cast<int>(first[0].y + first[0].height), colorOfPixel(selection));
      const auto code = farthest(pixels, left, right, static_cast<int>(first[1].y), bottom, colorOfPixel(selection));
      const double commentRatio = fixtures::ratio(colorOfPixel(comment), colorOfPixel(selection));
      const double codeRatio = fixtures::ratio(colorOfPixel(code), colorOfPixel(selection));
      const double commentOnCard = fixtures::ratio(colorOfPixel(comment), colorOfPixel(card));
      std::println(
          "{}: selection against the card {:.2f} (upstream's container {:.2f}); comment text against the selection "
          "{:.2f} "
          "(against the card {:.2f}), code text against the selection {:.2f}",
          fixture.name, ownRatio, upstream, commentRatio, commentOnCard, codeRatio
      );
      TEST_CHECK(codeRatio >= 4.5);
      // The dimmer comment color is the palette's own: it keeps at least 3, the floor for text that is not body text.
      TEST_CHECK(commentRatio >= 3.0);
    }
  }

  // The pixel of a document laid out in tiles, in document pixels.
  Pixel pixelOf(const std::vector<TextTile>& tiles, int x, int y) {
    const auto& tile = tiles[static_cast<std::size_t>(y / kTextTileHeight)];
    const auto index =
        ((static_cast<std::size_t>(y - tile.top) * static_cast<std::size_t>(tile.width)) + static_cast<std::size_t>(x))
        * 4;
    return {tile.rgba[index], tile.rgba[index + 1], tile.rgba[index + 2], 255};
  }

  // Every text color of the theme, as painted while selected: one code line per role in heavy glyphs, all selected, the
  // darkest or lightest pixel of each line against the selection fill. Plain text must keep 4.5, every other role 3.0.
  void everyRoleKeepsItsContrastOnTheSelection() {
    constexpr std::array<std::string_view, formats::kStyleRoleCount> names = {
        "plain",   "keyword",  "string",    "number",     "literal", "comment", "punctuation",
        "key",     "tag",      "attribute", "addition",   "removal", "hunk",    "diffHeader",
        "heading", "emphasis", "strong",    "inlineCode", "link",    "quote"
    };
    auto document = std::make_shared<formats::StyledDocument>();
    auto& block = document->blocks.emplace_back();
    block.kind = formats::BlockKind::Code;
    for (std::size_t role = 0; role < names.size(); ++role) {
      auto& run = block.lines.emplace_back().runs.emplace_back();
      run.text = "MMMMMM";
      run.role = static_cast<formats::StyleRole>(role);
    }
    std::vector<std::pair<std::string, Palette>> palettes;
    palettes.emplace_back("built-in dark", defaultPalette(ColorScheme::Dark));
    palettes.emplace_back("built-in light", defaultPalette(ColorScheme::Light));
    for (const auto& fixture : fixtures::fixtures()) {
      palettes.emplace_back(fixture.name, fixture.palette);
    }
    std::size_t keptAnywhere = 0;
    std::size_t keptApart = 0;
    for (const auto& [name, palette] : palettes) {
      setPalette(palette);
      TextTileOptions options;
      options.theme = text_tile_view::paletteTheme();
      options.fonts.codeSize = 30.0;
      options.selection = TextSelectionRange{at(0, 0), at(names.size() - 1, 6)};
      TextTileLayout layout(document, options);
      std::vector<TextTile> tiles;
      for (std::size_t i = 0; i < layout.tileCount(); ++i) {
        auto tile = layout.renderTile(i);
        TEST_CHECK(tile.has_value());
        tiles.push_back(std::move(*tile));
      }
      const auto boxes = layout.selectionBoxes(at(0, 0), at(names.size() - 1, 6), 0, layout.height());
      TEST_CHECK(boxes.size() == names.size());
      const Color fill = options.theme.selection;
      double lowest = 100.0;
      std::string_view lowestRole;
      std::string row;
      for (std::size_t role = 0; role < names.size() && role < boxes.size(); ++role) {
        const auto& box = boxes[role];
        double r = 1.0;
        Color painted = fill;
        for (int y = static_cast<int>(box.y); y < static_cast<int>(box.y + box.height); ++y) {
          for (int x = static_cast<int>(box.x); x < static_cast<int>(box.x + box.width); ++x) {
            const auto color = colorOfPixel(pixelOf(tiles, x, y));
            const double ratio = fixtures::ratio(color, fill);
            if (ratio > r) {
              r = ratio;
              painted = color;
            }
          }
        }
        const double floor = role == static_cast<std::size_t>(formats::StyleRole::Plain) ? 4.5 : 3.0;
        // A role that already clears its floor keeps its own color while selected: only the roles under it switch.
        const Color own = options.theme.roles[role];
        if (fixtures::ratio(own, fill) >= floor) {
          ++keptAnywhere;
          const auto near = [](float a, float b) { return std::abs(a - b) < 0.02F; };
          const bool same = near(painted.r, own.r) && near(painted.g, own.g) && near(painted.b, own.b);
          if (!same) {
            std::println("{}: {} passes its floor but is painted in another color", name, names[role]);
          }
          TEST_CHECK(same);
          // A kept role whose own color differs from selectedText proves it was not painted in selectedText.
          TEST_CHECK(options.theme.selectedText.has_value());
          const Color selected = options.theme.selectedText.value_or(own);
          const bool distinct = std::abs(selected.r - own.r) >= 0.02F
              || std::abs(selected.g - own.g) >= 0.02F
              || std::abs(selected.b - own.b) >= 0.02F;
          keptApart += distinct ? 1 : 0;
        }
        row += std::format(" {}={:.2f}", names[role], r);
        if (r < lowest) {
          lowest = r;
          lowestRole = names[role];
        }
        if (r < floor) {
          std::println("{}: {} paints {:.2f} against the selection, floor {:.1f}", name, names[role], r, floor);
        }
        TEST_CHECK(r >= floor);
      }
      std::println("{}: lowest painted role {} {:.2f}; all:{}", name, lowestRole, lowest, row);
    }
    TEST_CHECK(keptApart > 0);    // some kept role has a color of its own, told apart from selectedText
    TEST_CHECK(keptAnywhere > 0); // the palettes do have roles that pass, so the check above is not empty
  }

  // The most frequent color of a rectangle of document pixels, and the highest contrast any pixel of it has against it.
  struct Ground {
    Pixel pixel;
    double reach;
  };

  Ground groundOf(const std::vector<TextTile>& tiles, int left, int right, int top, int bottom) {
    std::map<std::uint32_t, std::size_t> seen;
    for (int y = top; y < bottom; ++y) {
      for (int x = left; x < right; ++x) {
        const auto p = pixelOf(tiles, x, y);
        ++seen[(static_cast<std::uint32_t>(p[0]) << 16U) | (static_cast<std::uint32_t>(p[1]) << 8U) | p[2]];
      }
    }
    const auto behind = std::ranges::max_element(seen, {}, [](const auto& entry) { return entry.second; });
    const Color ground = rgbHex(behind->first);
    double reach = 1.0;
    for (int y = top; y < bottom; ++y) {
      for (int x = left; x < right; ++x) {
        reach = std::max(reach, fixtures::ratio(colorOfPixel(pixelOf(tiles, x, y)), ground));
      }
    }
    return {bytesOf(ground), reach};
  }

  // Inline code in prose, selected: the glyphs are measured against the pixels actually behind them, which are the
  // selection fill as for plain text, not the light pill the unselected code sits on. A run selected in part has the
  // fill inside the selection and its own pill beyond the cut, with no other color between them.
  void selectedInlineCodeReadsOnEveryPalette() {
    auto document = std::make_shared<formats::StyledDocument>();
    auto& block = document->blocks.emplace_back();
    block.kind = formats::BlockKind::Prose;
    auto& runs = block.lines.emplace_back().runs;
    runs.emplace_back().text = "MMMMMM ";
    runs.emplace_back().text = "MMMMMM";
    runs.back().role = formats::StyleRole::InlineCode;
    std::vector<std::pair<std::string, Palette>> palettes;
    palettes.emplace_back("built-in dark", defaultPalette(ColorScheme::Dark));
    palettes.emplace_back("built-in light", defaultPalette(ColorScheme::Light));
    for (const auto& fixture : fixtures::fixtures()) {
      palettes.emplace_back(fixture.name, fixture.palette);
    }
    // Failures are counted and named per palette, and asserted once after the loop, so a run lists every palette that
    // fails.
    std::size_t wrong = 0;
    for (const auto& [name, palette] : palettes) {
      setPalette(palette);
      const auto expect = [&](bool held, std::string_view what, std::size_t end) {
        if (!held) {
          std::println("{} (selected 7..{}): {}", name, end, what);
          ++wrong;
        }
      };
      for (const std::size_t end : {std::size_t{13}, std::size_t{10}}) {
        TextTileOptions options;
        options.theme = text_tile_view::paletteTheme();
        options.fonts.proseSize = 30.0;
        options.fonts.codeSize = 30.0;
        options.selection = TextSelectionRange{at(0, 7), at(0, end)};
        TextTileLayout layout(document, options);
        std::vector<TextTile> tiles;
        for (std::size_t i = 0; i < layout.tileCount(); ++i) {
          auto tile = layout.renderTile(i);
          TEST_CHECK(tile.has_value());
          tiles.push_back(std::move(*tile));
        }
        const auto from = layout.characterBox(at(0, 7));
        const auto last = layout.characterBox(at(0, end - 1));
        const auto tail = layout.characterBox(at(0, 12));
        TEST_CHECK(from.has_value() && last.has_value() && tail.has_value());
        if (!from || !last || !tail) {
          continue;
        }
        const Pixel fill = bytesOf(options.theme.selection);
        const Pixel pill = bytesOf(options.theme.codeBackground);
        TEST_CHECK(distance(fill, pill) > 3); // the two grounds can be told apart
        const int top = static_cast<int>(from->y);
        const int bottom = static_cast<int>(from->y + from->height);
        const auto inside =
            groundOf(tiles, static_cast<int>(from->x), static_cast<int>(last->x + last->width), top, bottom);
        std::println(
            "{} (selected 7..{}): selected inline code glyph core {:.2f} against what is behind it", name, end,
            inside.reach
        );
        expect(distance(inside.pixel, fill) <= 3, "the ground behind the selection is not the selection fill", end);
        expect(inside.reach >= 3.0, "glyphs under 3.0 against the selection", end);
        if (end < 13) {
          // Right of the cut, the unselected rest of the run keeps its pill.
          const int cut = static_cast<int>(last->x + last->width);
          const auto beyond = groundOf(tiles, cut + 2, static_cast<int>(tail->x + tail->width), top, bottom);
          expect(distance(beyond.pixel, pill) <= 3, "the ground right of the cut is not the code pill", end);
          // Across the cut, above and below the glyphs, every pixel is the fill or the pill, never a gap of another
          // color.
          for (const int y : {top + 1, bottom - 2}) {
            for (int x = cut - 3; x < cut + 3; ++x) {
              const auto p = pixelOf(tiles, x, y);
              const bool known = distance(p, fill) <= 3 || distance(p, pill) <= 3;
              expect(known, std::format("pixel ({}, {}) at the cut is neither the fill nor the pill", x, y), end);
            }
          }
        }
      }
    }
    TEST_CHECK(wrong == 0);
  }

  // The mark of a line clipped at the tile's edge, drawn inside a selection, is painted like the text it belongs to: on
  // a palette whose comment color is the selection's own, it still shows. The text ends at the clip, so ink to the
  // right of where the upper half of the line's rows end is the mark's.
  void aClippedLineMarkShowsOnTheSelection() {
    setPalette(defaultPalette(ColorScheme::Dark));
    auto document = std::make_shared<formats::StyledDocument>();
    auto& block = document->blocks.emplace_back();
    block.kind = formats::BlockKind::Code;
    auto& run = block.lines.emplace_back().runs.emplace_back();
    run.text = std::string(600, 'M');
    run.role = formats::StyleRole::Plain;
    TextTileOptions options;
    options.theme = text_tile_view::paletteTheme();
    options.theme.roles[static_cast<std::size_t>(formats::StyleRole::Comment)] = options.theme.selection;
    options.width = kMaxTextTileWidth;
    options.fonts.codeSize = 20.0;
    options.selection = TextSelectionRange{at(0, 0), at(0, 600)};
    const Color fill = options.theme.selection;
    TextTileLayout layout(document, options);
    auto tile = layout.renderTile(0);
    TEST_CHECK(tile.has_value());
    const auto inked = [&](int x, int y) {
      const auto index =
          ((static_cast<std::size_t>(y) * static_cast<std::size_t>(tile->width)) + static_cast<std::size_t>(x)) * 4;
      const Pixel pixel{tile->rgba[index], tile->rgba[index + 1], tile->rgba[index + 2], 255};
      return fixtures::ratio(colorOfPixel(pixel), fill) > 1.5;
    };
    const auto boxes = layout.selectionBoxes(at(0, 0), at(0, 600), 0, layout.height());
    TEST_CHECK(boxes.size() == 1);
    const int top = static_cast<int>(boxes[0].y);
    const int bottom = static_cast<int>(boxes[0].y + boxes[0].height) - 1;
    const int right = std::min(tile->width, static_cast<int>(boxes[0].x + boxes[0].width));
    TEST_CHECK(bottom > top);
    const int middle = (top + bottom) / 2;
    int upperEdge = -1;
    int lowerEdge = -1;
    for (int y = top; y <= bottom; ++y) {
      for (int x = right - 1; x >= 0; --x) {
        if (inked(x, y)) {
          (y <= middle ? upperEdge : lowerEdge) = std::max(y <= middle ? upperEdge : lowerEdge, x);
          break;
        }
      }
    }
    std::println("clipped mark: text ends at {}, ink reaches {}", upperEdge, lowerEdge);
    TEST_CHECK(lowerEdge > upperEdge + 2);
  }

  // Frames from a pointer motion until the tiles drawn for the selection are on screen, for steps of a drag over a
  // 2,000 line document. The numbers are printed, not asserted: they depend on the machine and the build.
  constexpr std::size_t kFirstLine = 3;
  constexpr std::size_t kLastLine = 15;

  void aDragShowsInTheTiles(::test::SceneCapture& capture) {
    setPalette(testPalette());
    SelectRig rig(capture);
    rig.show(textOf(cssLines(2000), "style.css"));
    // The pointer stays inside the view: past its bottom edge a drag autoscrolls on a timer, and how far the selection
    // then reaches depends on how long the frames took.
    TEST_CHECK(rig.point(at(kLastLine, 5)).second < static_cast<float>(rig.rig.height));
    rig.press(rig.point(at(1, 3)));
    rig.rig.settle();
    std::vector<double> millis;
    std::vector<std::size_t> frames;
    for (std::size_t line = kFirstLine; line <= kLastLine; ++line) {
      const auto to = rig.point(at(line, 5));
      const auto begin = Clock::now();
      rig.moveTo(to);
      std::size_t count = 0;
      do {
        rig.rig.frame();
        ++count;
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      } while (!rig.rig.view->settled());
      millis.push_back(std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
      frames.push_back(count);
    }
    rig.release(rig.point(at(kLastLine, 5)));
    rig.rig.settle();
    TEST_CHECK(rig.rig.view->scrollY() == 0.0F);
    rig.expectDrawn(at(1, 3), at(kLastLine, 5));
    std::ranges::sort(millis);
    std::println(
        "a drag step to its tiles on screen, 2000 lines, {} steps: median {:.1f} ms, worst {:.1f} ms, up to {} frames",
        millis.size(), millis[millis.size() / 2], millis.back(), *std::ranges::max_element(frames)
    );
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  everyRoleKeepsItsContrastOnTheSelection();
  selectedInlineCodeReadsOnEveryPalette();
  aClippedLineMarkShowsOnTheSelection();
  selectedTextKeepsItsContrast(*capture);
  aDragShowsInTheTiles(*capture);
  std::println("text-tile-view-select-look: all checks passed");
  return 0;
}
