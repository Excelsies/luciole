#include "test_check.h"
#include "thumbnails/highlighter_colors.h"
#include "thumbnails/preview_service.h"
#include "ui/controls/file_preview_view.h"
#include "ui/controls/label.h"
#include "ui/controls/text_tile_view_style.h"
#include "ui/palette_file.h"

#include <memory>
#include <print>
#include <string>
#include <vector>

// The pane draws each color slot in the color the Workbench gives the role that stands for the slot.
namespace {
  const Label* codeLabel(const Node& node) {
    if (const auto* label = dynamic_cast<const Label*>(&node); label && label->font().family == "monospace") {
      return label;
    }
    for (const auto& child : node.children()) {
      if (const auto* label = codeLabel(*child)) {
        return label;
      }
    }
    return nullptr;
  }

  // The values of foreground="..." in the markup, in order.
  std::vector<std::string> foregrounds(const std::string& markup) {
    std::vector<std::string> out;
    constexpr std::string_view key = "foreground=\"";
    for (auto at = markup.find(key); at != std::string::npos; at = markup.find(key, at + 1)) {
      const auto from = at + key.size();
      out.push_back(markup.substr(from, markup.find('"', from) - from));
    }
    return out;
  }

  void everySlot() {
    for (const auto scheme : {luciole::ColorScheme::Dark, luciole::ColorScheme::Light}) {
      setPalette(luciole::defaultPalette(scheme));
      luciole::PreviewSnapshot snapshot;
      snapshot.status = luciole::PreviewStatus::Ready;
      snapshot.text = "abcdefgh";
      auto spans = std::make_shared<std::vector<luciole::PreviewHighlightSpan>>();
      for (unsigned slot = 0; slot < 8; ++slot) {
        spans->push_back({.begin = slot, .end = slot + 1, .color = slot});
      }
      snapshot.highlights = spans;
      luciole::FileIconCache icons;
      FilePreviewView view(icons, false, [] {}, [] {}, [] {}, [] {});
      view.sync(snapshot, 500, 550);
      const auto* label = codeLabel(view);
      TEST_CHECK(label != nullptr);
      const auto colors = foregrounds(label->text());
      TEST_CHECK(colors.size() == 8);
      const auto theme = luciole::text_tile_view::paletteTheme();
      for (unsigned slot = 0; slot < 8; ++slot) {
        const auto& expected = theme.roles[static_cast<std::size_t>(luciole::highlighterRole(slot))];
        TEST_CHECK(colors[slot] == formatRgbHex(expected));
      }
    }
  }
} // namespace

int main() {
  everySlot();
  std::println("preview-slot-colors: all checks passed");
  return 0;
}
