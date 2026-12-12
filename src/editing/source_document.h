#pragma once

#include "formats/file_kind.h"
#include "formats/styled_text.h"

#include <span>
#include <string_view>

// A text's lines as the source colors them, for a view that shows the file as it stands.
namespace luciole::editing {
  // One code block of the text's lines, colored by SourceStyles (Markdown and JSON as written), each cut at
  // limits.columns code points with `continues` set. A line break is LF, CRLF or a lone CR. The text is cut at
  // limits.bytes and after limits.lines lines, as styledShownText cuts it; the document says which cut applied. A
  // text with no line has no block. `colors`, as in styledText, replace the colors of the tokenizer.
  formats::StyledDocument sourceDocument(
      std::string_view text, const formats::FileKind& kind, const formats::StyledTextLimits& limits,
      std::span<const formats::ColorSpan> colors = {}
  );
} // namespace luciole::editing
