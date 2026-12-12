#pragma once

#include "png_writer.h"
#include "render/scene/image_node.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/file_icon_cache.h"
#include "thumbnails/preview_service.h"
#include "ui/browser/file_icon.h"
#include "ui/controls/animated_image_view.h"
#include "ui/controls/button.h"
#include "ui/controls/file_preview_view.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "ui/workbench/column_preview_card.h"
#include "ui/workbench/column_preview_page.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/status_badge.h"

#include <cstdlib>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

// The page's own preview as a column slot shows it, laid out with the toolkit's text shaping and drawn offscreen:
// all its text at the one size its owner gives, below the list's, and nothing the slot's header already shows.
namespace luciole::test::page {
  using luciole::ColumnPreviewPage;

  constexpr int kWidth = 260;
  constexpr int kHeight = 560;
  constexpr float kListTextSize = Style::fontSizeBody;

  inline luciole::DirectoryEntry pdfEntry() {
    luciole::DirectoryEntry entry{
        .id = 7,
        .place = luciole::Location::fromPath("/nowhere/page.pdf"),
        .name = "page.pdf",
        .size = 618,
        .modifiedSeconds = 1'700'000'000
    };
    entry.type = luciole::FileType::Regular;
    entry.contentType = "application/pdf";
    return entry;
  }

  // A blue picture 225 wide and 300 tall: the texture the page asks for in a slot 260 wide, for a page of that shape.
  inline std::shared_ptr<const luciole::FileIconImage> bluePage() {
    auto pixels = std::make_shared<LoadedImageFile>();
    pixels->width = 225;
    pixels->height = 300;
    pixels->sourceWidth = 225;
    pixels->sourceHeight = 300;
    pixels->rgba.resize(static_cast<std::size_t>(225 * 300 * 4));
    for (std::size_t i = 0; i < pixels->rgba.size(); i += 4) {
      pixels->rgba[i] = 0;
      pixels->rgba[i + 1] = 0;
      pixels->rgba[i + 2] = 255;
      pixels->rgba[i + 3] = 255;
    }
    auto image = std::make_shared<luciole::FileIconImage>();
    image->pixels = std::move(pixels);
    image->ready = true;
    image->sourceKey = "page";
    return image;
  }

  inline luciole::PreviewSnapshot pdfSnapshot() {
    return {
        .entry = pdfEntry(),
        .status = luciole::PreviewStatus::Ready,
        .text = {},
        .message = {},
        .highlights = {},
        .image = bluePage(),
        .imageUpgradeFailed = false,
        .metadata =
            {
                {.label = "Format", .value = "PDF 1.4"},
                {.label = "Pages", .value = "1"},
                {.label = "Producer", .value = "a writer", .preview = false},
            },
        .totals = {},
    };
  }

  inline void keepForViewing(const ::test::GlPixels& pixels, const std::string& name) {
    const char* dir = std::getenv("LUCIOLE_CAPTURE_DIR");
    if (dir == nullptr || dir[0] == '\0') {
      return;
    }
    const auto path = std::filesystem::path(dir) / name;
    TEST_CHECK(::test::writePng(pixels, path));
    std::println("wrote {}", path.string());
  }

  struct Shown {
    std::vector<const Label*> labels;
    std::vector<const Button*> buttons;
    const luciole::FileIcon* icon = nullptr;
    const AnimatedImageView* picture = nullptr;
    ::test::GlPixels pixels;

    // Every label, button and picture on screen.
    void collect(const Node& node) {
      if (!node.visible()) {
        return;
      }
      if (const auto* label = dynamic_cast<const Label*>(&node)) {
        labels.push_back(label);
      }
      if (const auto* button = dynamic_cast<const Button*>(&node)) {
        buttons.push_back(button);
      }
      if (const auto* shownIcon = dynamic_cast<const luciole::FileIcon*>(&node)) {
        icon = shownIcon;
      }
      if (const auto* shownPicture = dynamic_cast<const AnimatedImageView*>(&node)) {
        picture = shownPicture;
      }
      for (const auto& child : node.children()) {
        collect(*child);
      }
    }

    const Label* badge = nullptr; // the status badge's label, when its badge shows
    const Flex* badgePill = nullptr;

    const Label* find(std::string_view text) const {
      for (const auto* label : labels) {
        if (label->text() == text) {
          return label;
        }
      }
      return nullptr;
    }
  };

  inline Shown show(::test::SceneCapture& capture, ColumnPreviewPage& page, float scale, std::string_view name) {
    Shown shown;
    shown.pixels = capture.capture(page, kWidth, kHeight, scale);
    TEST_CHECK(shown.pixels.width > 0);
    if (!name.empty()) {
      keepForViewing(shown.pixels, std::format("column-preview-page-{}-{}x.png", name, scale));
    }
    shown.collect(page);
    if (page.statusBadge().pill->visible()) {
      shown.badge = page.statusBadge().label;
      shown.badgePill = page.statusBadge().pill;
    }
    return shown;
  }

  // The size the slot's header draws at beside a list of the default size.
  float slotTextSize() { return luciole::quietTextSize(kListTextSize, 0); }
} // namespace luciole::test::page
