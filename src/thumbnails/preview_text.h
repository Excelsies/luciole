#pragma once

#include "formats/styled_text.h"
#include "thumbnails/preview_highlight.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The side pane's text, made by the text engine: what the pane's label shows for a file's bytes.
namespace luciole {
  // The pane's widget limits: the label lays out every line, so the excerpt stays small.
  inline constexpr formats::StyledTextLimits kPreviewTextLimits{.bytes = 8192, .lines = 200, .columns = 240};

  struct PreviewText {
    std::string text; // line N of the file is line N; a tab is four spaces, a line cut at the column limit ends in "…"
    std::string message; // the status badge's sentence; empty when the text needs none
    bool error = false;
    bool shown = false; // the preview is ready: it has text, or the file is empty
    std::shared_ptr<const std::vector<PreviewHighlightSpan>> highlights;
  };

  // Worker-only. The pane's excerpt of the bytes it read: the engine's Source document flattened to text and colors.
  // `truncated` says the file holds more than the bytes. The content type is the system's, empty when it named none.
  PreviewText previewText(std::string bytes, bool truncated, std::string_view name, std::string_view contentType);
} // namespace luciole
