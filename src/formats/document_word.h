#pragma once

#include "formats/document_text.h"
#include "formats/sheet.h"
#include "formats/styled_text.h"

#include <expected>

namespace luciole::formats {
  // Reads the text of a Word document from its archive members as styled blocks: word/document.xml for the text,
  // and word/styles.xml and word/numbering.xml, both optional, for headings and lists. Paragraphs, headings (by
  // outline level or style name), bulleted and numbered lists with their nesting, tables, bold and italic runs,
  // hyperlink text, line breaks and tabs are kept. Pictures, drawings and text boxes, headers and footers, notes,
  // fields' instructions and deleted text are left out; formatting from character styles is not read; a table cell
  // holds its paragraphs as one line, and a table inside a cell is flattened into it. Element names are matched by
  // local name.
  std::expected<StyledDocument, DocumentError> readWord(const MemberReader& members, const DocumentLimits& limits = {});
} // namespace luciole::formats
