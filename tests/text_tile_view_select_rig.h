#pragma once

#include "code_editor_rig.h"
#include "core/input/key_modifiers.h"
#include "imaging/text_tile_renderer.h"
#include "seat_input.h"
#include "text_tile_view_rig.h"
#include "ui/controls/input.h"
#include "ui/controls/text_tile_view_style.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <linux/input-event-codes.h>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

// A text tile view whose selection is driven the way the seat drives it: pointer events through the dispatcher, key
// presses with their modifiers, and a clipboard in memory (the process boundary) behind Input::textClipboard().
namespace luciole::test::tiles {
  inline const std::string kCode = "int alpha = 1;\nint beta = 2;\nint gamma = 3;\nint delta = 4;\n";

  struct SelectRig {
    PointerLast pointerLast; // first: destroyed after the view, so the modality ends at the pointer
    editor::MemoryClipboard clipboard;
    Rig rig;
    std::uint32_t held = 0; // modifiers the view reads for a press
    std::uint32_t time = 0;
    std::optional<TextDocument> shown;

    explicit SelectRig(::test::SceneCapture& capture) : rig(capture) {
      Input::setTextClipboard(&clipboard);
      rig.view->modifiers = [this] { return held; };
    }
    ~SelectRig() { Input::setTextClipboard(nullptr); }
    SelectRig(const SelectRig&) = delete;
    SelectRig& operator=(const SelectRig&) = delete;

    void show(TextDocument document) {
      shown = std::move(document);
      rig.view->show(*shown);
      rig.settle();
    }

    // The layout the view makes for this document at its width, scale and text size, for the boxes it should show.
    std::unique_ptr<TextTileLayout> layout() const {
      const bool wraps = text_tile_view::wraps(*shown->document);
      const TextTileOptions options{
          .width = wraps ? static_cast<double>(rig.width) : 0.0,
          .scale = rig.scale,
          .theme = text_tile_view::paletteTheme(),
          .fonts = {.proseSize = rig.view->textSize(), .codeSize = rig.view->textSize() * 0.95},
      };
      return std::make_unique<TextTileLayout>(shown->document, options);
    }

    // Scene point at the left edge of the character at `at`, or just in from the end of its line.
    std::pair<float, float> point(const TextPosition& at, bool trailing = false) const {
      const auto box = layout()->characterBox(at);
      TEST_CHECK(box.has_value());
      const double inset = trailing ? 0.0 : box->width * 0.25;
      const auto s = static_cast<double>(rig.scale);
      return {static_cast<float>((box->x + inset) / s), static_cast<float>((box->y + (box->height / 2)) / s)};
    }

    // The seat tells the modality of a button press before the scene sees it.
    void press(std::pair<float, float> at) {
      rig.dispatcher.pointerEnter(at.first, at.second, ++rig.serial);
      InputDispatcher::notePointerPress();
      rig.dispatcher.pointerButton(at.first, at.second, BTN_LEFT, true, ++rig.serial, ++time, false);
    }
    void release(std::pair<float, float> at) {
      rig.dispatcher.pointerButton(at.first, at.second, BTN_LEFT, false, ++rig.serial, ++time, false);
    }
    void moveTo(std::pair<float, float> at) { rig.dispatcher.pointerMotion(at.first, at.second, ++rig.serial); }

    // A press, a motion to `to` and a release, with a frame between each, as the seat would deliver them.
    void drag(std::pair<float, float> from, std::pair<float, float> to) {
      press(from);
      rig.settle();
      moveTo(to);
      rig.settle();
      release(to);
      rig.settle();
    }
    void click(std::pair<float, float> at) {
      press(at);
      rig.settle();
      release(at);
      rig.settle();
    }

    // What the frame draws of a selection: the pixels in the selection's flat color against the boxes the layout gives
    // for the range, in the frame's device pixels.
    struct Drawn {
      std::size_t boxes = 0;   // the layout's boxes for the whole range
      std::size_t visible = 0; // those that lie in the frame
      bool filled = true;      // each visible one is mostly the selection color, the rest being glyphs
      std::size_t outside = 0; // flat pixels beyond every box and one pixel around it
      std::size_t flat = 0;    // flat pixels in all
    };

    Drawn drawn(const TextPosition& from, const TextPosition& to) {
      Drawn out;
      const auto pixels = rig.frame();
      const auto all = layout();
      const auto boxes = all->selectionBoxes(from, to, 0, all->height());
      out.boxes = boxes.size();
      const double s = rig.scale;
      const int offsetX = static_cast<int>(std::lround(rig.view->scrollX() * s));
      const int offsetY = static_cast<int>(std::lround(rig.view->scrollY() * s));
      const auto flat = bytesOf(palette.primaryContainer);
      std::vector<char> inside(static_cast<std::size_t>(pixels.width) * static_cast<std::size_t>(pixels.height), 0);
      const auto index = [&](int x, int y) {
        return (static_cast<std::size_t>(y) * static_cast<std::size_t>(pixels.width)) + static_cast<std::size_t>(x);
      };
      for (const auto& box : boxes) {
        const int x0 = std::max(0, static_cast<int>(std::floor(box.x)) - offsetX);
        const int x1 = std::min(pixels.width, static_cast<int>(std::ceil(box.x + box.width)) - offsetX);
        const int y0 = std::max(0, static_cast<int>(std::floor(box.y)) - offsetY);
        const int y1 = std::min(pixels.height, static_cast<int>(std::ceil(box.y + box.height)) - offsetY);
        if (x0 >= x1 || y0 >= y1) {
          continue;
        }
        ++out.visible;
        std::size_t hits = 0;
        for (int y = y0; y < y1; ++y) {
          for (int x = x0; x < x1; ++x) {
            hits += distance(pixels.at(x, y), flat) < 3 ? 1 : 0;
          }
        }
        out.filled = out.filled && hits * 10 >= static_cast<std::size_t>((x1 - x0) * (y1 - y0)) * 3;
        for (int y = std::max(0, y0 - 1); y < std::min(pixels.height, y1 + 1); ++y) {
          for (int x = std::max(0, x0 - 1); x < std::min(pixels.width, x1 + 1); ++x) {
            inside[index(x, y)] = 1;
          }
        }
      }
      for (int y = 0; y < pixels.height; ++y) {
        for (int x = 0; x < pixels.width; ++x) {
          if (distance(pixels.at(x, y), flat) < 3) {
            ++out.flat;
            out.outside += inside[index(x, y)] == 0 ? 1 : 0;
          }
        }
      }
      return out;
    }

    // The range is drawn behind its text, in `boxes` boxes when given, and nothing else is.
    void expectDrawn(const TextPosition& from, const TextPosition& to, std::size_t boxes = 0) {
      const auto d = drawn(from, to);
      TEST_CHECK(d.boxes > 0 && d.visible > 0);
      TEST_CHECK(boxes == 0 || d.boxes == boxes);
      TEST_CHECK(d.filled);
      TEST_CHECK(d.outside == 0);
    }

    void expectNothingDrawn() { TEST_CHECK(drawn({}, {}).flat == 0); }

    void key(std::uint32_t sym, std::uint32_t modifiers = 0) {
      pressKey(rig.dispatcher, rig.view->inputArea(), sym, 0, modifiers);
      rig.settle();
    }
    void copy() { key(XKB_KEY_c, KeyMod::Ctrl); }
    std::string copied() const { return clipboard.text.value_or("<nothing>"); }
  };
} // namespace luciole::test::tiles
