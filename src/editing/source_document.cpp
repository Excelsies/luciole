#include "editing/source_document.h"

#include "editing/source_lines.h"
#include "formats/styled_markdown.h"
#include "formats/text_lines.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace luciole::editing {
  namespace {
    // The lines of clean text: LF, CRLF and CR end a line, a final break does not start another.
    std::vector<std::string_view> linesOf(std::string_view text) {
      std::vector<std::string_view> lines;
      std::size_t pos = 0;
      // Each pass moves pos past one line break.
      while (pos < text.size()) {
        const auto lineBreak = text.find_first_of("\r\n", pos);
        if (lineBreak == std::string_view::npos) {
          lines.push_back(text.substr(pos));
          break;
        }
        lines.push_back(text.substr(pos, lineBreak - pos));
        const bool crlf = text[lineBreak] == '\r' && lineBreak + 1 < text.size() && text[lineBreak + 1] == '\n';
        pos = lineBreak + (crlf ? 2 : 1);
      }
      return lines;
    }

    // Keeps the first `columns` code points of the line's runs and the swatches before them; true when it cut.
    bool cutColumns(formats::StyledLine& line, std::size_t columns) {
      auto room = columns;
      for (std::size_t k = 0; k < line.runs.size(); ++k) {
        const auto width = formats::tokenize::codePoints(line.runs[k].text, room + 1);
        if (width <= room) {
          room -= width;
          continue;
        }
        line.runs[k].text.resize(formats::tokenize::prefixBytes(line.runs[k].text, room));
        line.runs.resize(room > 0 ? k + 1 : k);
        std::erase_if(line.swatches, [&](const formats::ColorSwatch& swatch) { return swatch.column >= columns; });
        return true;
      }
      return false;
    }
  } // namespace

  formats::StyledDocument sourceDocument(
      std::string_view text, const formats::FileKind& kind, const formats::StyledTextLimits& limits,
      std::span<const formats::ColorSpan> colors
  ) {
    formats::StyledDocument document;
    document.bytesCapped = std::min(limits.bytes, text.size()) < text.size();
    const auto clean =
        formats::styledShownText(text, {.bytes = limits.bytes, .lines = std::numeric_limits<std::size_t>::max()});
    auto lines = linesOf(clean);
    if (lines.empty()) {
      return document;
    }
    document.linesCapped = lines.size() > limits.lines;
    lines.resize(std::min(lines.size(), limits.lines));
    SourceStyles styles(kind, lines.size(), [&lines](std::size_t index) { return lines[index]; });
    formats::StyledBlock block;
    block.kind = formats::BlockKind::Code;
    block.lines.reserve(lines.size());
    std::size_t next = 0;
    for (std::size_t index = 0; index < lines.size(); ++index) {
      auto line = styles.line(index);
      if (!line) {
        throw std::logic_error("a line of cleaned text could not be styled");
      }
      if (!colors.empty()) {
        const auto begin = static_cast<std::size_t>(lines[index].data() - clean.data());
        line->runs = formats::styled::colorRuns(clean, begin, begin + lines[index].size(), colors, next);
      }
      block.lines.push_back(std::move(*line));
      if (cutColumns(block.lines.back(), limits.columns)) {
        block.lines.back().continues = true;
        document.widthCapped = true;
      }
    }
    document.blocks.push_back(std::move(block));
    return document;
  }
} // namespace luciole::editing
