#pragma once

#include "formats/document_text.h"
#include "formats/sheet.h"
#include "formats/styled_text.h"

#include <expected>

namespace luciole::formats {
  // Reads the text of an OpenDocument text document from its archive members as styled blocks: content.xml for the
  // text, and styles.xml, optional, for named styles. Paragraphs, headings (text:h by outline level, and the
  // Title and Subtitle paragraph styles), bulleted and numbered lists with their nesting, tables, bold and italic
  // from the styles of spans and paragraphs, link text, spaces, tabs and line breaks are kept. Frames, drawings,
  // footnotes, annotations and tracked changes are left out. A table cell holds its paragraphs as one line, a table
  // inside a cell is flattened into it, a repeated cell is read as its first copy followed by empty cells and a
  // repeated row once. A list whose style is not found shows bullets, and a number format other than a bullet is
  // numbered in plain decimal. Element names are matched by prefix and local name.
  std::expected<StyledDocument, DocumentError> readOdt(const MemberReader& members, const DocumentLimits& limits = {});
} // namespace luciole::formats
