#include "formats/document_text.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <utility>

namespace luciole::formats {
  namespace {
    constexpr FileKind kPlainKind{};

    bool isContinuation(char byte) { return (static_cast<unsigned char>(byte) & 0xC0U) == 0x80U; }

    // The longest prefix of well-formed text that is at most `limit` bytes and ends between characters.
    std::size_t wholePrefix(std::string_view text, std::size_t limit) {
      if (limit >= text.size()) {
        return text.size();
      }
      // A character is at most 4 bytes, so at most 3 steps back reach its first byte.
      for (std::size_t step = 0; step < 3 && limit > 0 && isContinuation(text[limit]); ++step) {
        --limit;
      }
      return limit;
    }

    StyleRole roleOf(const TextFace& face, bool heading) {
      if (face.link) {
        return StyleRole::Link;
      }
      if (heading) {
        return StyleRole::Heading;
      }
      return face.bold ? StyleRole::Strong : (face.italic ? StyleRole::Emphasis : StyleRole::Plain);
    }

    // Letters in the positional count, or empty when the marker would pass kMaxDocumentMarkerBytes with its ".".
    std::string positionalLetters(std::int64_t value, char first) {
      constexpr std::size_t kMostLetters = kMaxDocumentMarkerBytes - 1;
      constexpr std::int64_t kLargest = 1'000'000'000'000'000'000; // keeps the counts below from overflowing
      if (value > kLargest) {
        return {};
      }
      // The letters it takes: 26 values of one letter, then 26 * 26 of two, and so on; at most kMostLetters passes.
      std::size_t length = 1;
      std::int64_t span = 26;
      std::int64_t rest = value;
      for (; rest > span && length <= kMostLetters; rest -= span, span *= 26) {
        ++length;
      }
      if (length > kMostLetters) {
        return {};
      }
      std::string out;
      // Each pass writes one letter and divides the value by 26.
      for (; value > 0; value /= 26) {
        --value;
        out += static_cast<char>(first + (value % 26));
      }
      return std::string(out.rbegin(), out.rend());
    }

    // Letters in Word's count, or empty when the marker would pass kMaxDocumentMarkerBytes with its ".".
    std::string repeatedLetters(std::int64_t value, char first) {
      const std::int64_t times = ((value - 1) / 26) + 1;
      if (std::cmp_greater(times, kMaxDocumentMarkerBytes - 1)) {
        return {};
      }
      return std::string(static_cast<std::size_t>(times), static_cast<char>(first + ((value - 1) % 26)));
    }

    std::string roman(std::int64_t value, bool upper) {
      constexpr std::array<std::pair<std::int64_t, std::string_view>, 13> kNumerals{{
          {1000, "m"},
          {900, "cm"},
          {500, "d"},
          {400, "cd"},
          {100, "c"},
          {90, "xc"},
          {50, "l"},
          {40, "xl"},
          {10, "x"},
          {9, "ix"},
          {5, "v"},
          {4, "iv"},
          {1, "i"},
      }};
      std::string out;
      for (const auto& [size, text] : kNumerals) {
        for (; value >= size; value -= size) {
          out += text;
        }
      }
      if (upper) {
        std::ranges::transform(out, out.begin(), [](char c) { return static_cast<char>(c - 'a' + 'A'); });
      }
      return out;
    }

    constexpr std::int64_t kMaxRoman = 3999;

    [[noreturn]] void misuse(const char* what) { throw std::logic_error(what); }
  } // namespace

  std::string numberMarker(NumberFormat format, std::int64_t value, LetterCount count) {
    std::string out;
    if (value >= 1) {
      switch (format) {
      case NumberFormat::LowerLetter:
      case NumberFormat::UpperLetter: {
        const char first = format == NumberFormat::LowerLetter ? 'a' : 'A';
        out = count == LetterCount::Repeated ? repeatedLetters(value, first) : positionalLetters(value, first);
        break;
      }
      case NumberFormat::LowerRoman:
      case NumberFormat::UpperRoman:
        out = value <= kMaxRoman ? roman(value, format == NumberFormat::UpperRoman) : std::string{};
        break;
      case NumberFormat::Decimal:
        break;
      }
    }
    return (out.empty() ? std::to_string(value) : out) + ".";
  }

  DocumentTextBuilder::DocumentTextBuilder(StyledDocument& document, const DocumentLimits& limits)
      : m_document(document),
        m_styled{.document = document, .columns = kStyledLineColumns, .linesLeft = limits.maxLines, .colorsLeft = 0},
        m_bytesLeft(limits.maxTextBytes) {}

  bool DocumentTextBuilder::full() const { return m_document.bytesCapped || m_document.linesCapped; }

  void DocumentTextBuilder::markCapped() { m_document.parserCapped = true; }

  void DocumentTextBuilder::beginParagraph(const ParagraphSpec& spec) {
    if (m_paragraph) {
      misuse("a paragraph is already open");
    }
    if (m_table && !m_cell) {
      misuse("a paragraph inside a table needs a cell");
    }
    Paragraph paragraph{.spec = spec, .lines = {}};
    paragraph.spec.indent = std::min<std::size_t>(spec.indent, kMaxDocumentIndent);
    if (spec.indent > kMaxDocumentIndent) {
      markCapped();
    }
    paragraph.spec.marker.resize(wholePrefix(spec.marker, kMaxDocumentMarkerBytes));
    paragraph.lines.emplace_back();
    m_paragraph = std::move(paragraph);
  }

  void DocumentTextBuilder::addText(std::string_view text, const TextFace& face) {
    if (!m_paragraph) {
      misuse("text needs an open paragraph");
    }
    auto clean = styled::cleanedText(text);
    std::ranges::replace_if(clean, [](char c) { return c == '\n' || c == '\r'; }, ' ');
    const std::size_t kept = wholePrefix(clean, m_bytesLeft);
    if (kept < clean.size()) {
      m_document.bytesCapped = true;
      m_bytesLeft = 0; // after a cut no more text is kept
    } else {
      m_bytesLeft -= kept;
    }
    styled::appendRun(
        m_paragraph->lines.back(), std::string_view(clean).substr(0, kept), roleOf(face, m_paragraph->spec.heading > 0),
        face.italic, face.bold
    );
  }

  void DocumentTextBuilder::addBreak() {
    if (!m_paragraph) {
      misuse("a break needs an open paragraph");
    }
    // Lines past the limit would be refused later; holding one more is enough to mark the document.
    if (m_paragraph->lines.size() > m_styled.linesLeft) {
      m_document.linesCapped = true;
      return;
    }
    m_paragraph->lines.emplace_back();
  }

  void DocumentTextBuilder::endParagraph() {
    if (!m_paragraph) {
      misuse("no paragraph is open");
    }
    Paragraph paragraph = std::move(*m_paragraph);
    m_paragraph.reset();
    emit(std::move(paragraph));
  }

  void DocumentTextBuilder::emit(Paragraph&& paragraph) {
    if (m_cell) {
      // Lines and paragraphs of a cell read as one line.
      for (auto& line : paragraph.lines) {
        if (line.empty()) {
          continue;
        }
        if (!m_cell->empty()) {
          // The separator is text like any other: it counts toward the limit.
          if (m_bytesLeft == 0) {
            m_document.bytesCapped = true;
            return;
          }
          --m_bytesLeft;
          styled::appendRun(*m_cell, " ", StyleRole::Plain, false, false);
        }
        for (const auto& run : line) {
          styled::appendRun(*m_cell, run.text, run.role, run.italic, run.bold);
        }
      }
      return;
    }
    const bool empty = std::ranges::all_of(paragraph.lines, [](const auto& line) { return line.empty(); });
    if (empty && paragraph.spec.marker.empty()) {
      return;
    }
    StyledBlock block;
    block.kind = BlockKind::Prose;
    block.heading = paragraph.spec.heading;
    block.indent = static_cast<std::uint8_t>(paragraph.spec.indent);
    block.marker = std::move(paragraph.spec.marker);
    for (auto& line : paragraph.lines) {
      if (!styled::addLine(m_styled, block, std::move(line), kPlainKind)) {
        break;
      }
    }
    if (!block.lines.empty()) {
      m_document.blocks.push_back(std::move(block));
    }
  }

  void DocumentTextBuilder::beginTable() {
    if (m_table || m_paragraph) {
      misuse("a table cannot start here");
    }
    m_table.emplace();
  }

  void DocumentTextBuilder::beginCell() {
    if (!m_table || m_cell || m_paragraph) {
      misuse("a cell cannot start here");
    }
    m_cell.emplace();
  }

  void DocumentTextBuilder::addCell(std::vector<StyledRun>&& runs) {
    auto& table = *m_table;
    if (table.rowCells >= kMaxDocumentColumns) {
      markCapped();
      return;
    }
    if (table.cells.size() >= m_styled.linesLeft) {
      m_document.linesCapped = true;
      return;
    }
    table.cells.push_back(std::move(runs));
    ++table.rowCells;
  }

  void DocumentTextBuilder::endCell(std::size_t extraColumns) {
    if (!m_cell || m_paragraph) {
      misuse("no cell is open");
    }
    auto runs = std::move(*m_cell);
    m_cell.reset();
    addCell(std::move(runs));
    // A span past the column limit adds no more than the limit holds.
    for (std::size_t k = 0; k < std::min(extraColumns, kMaxDocumentColumns); ++k) {
      addCell({});
    }
  }

  void DocumentTextBuilder::endRow() {
    if (!m_table || m_cell) {
      misuse("no row can end here");
    }
    auto& table = *m_table;
    if (table.rowCells > 0) {
      table.rowEnds.push_back(table.cells.size());
    }
    table.rowCells = 0;
  }

  void DocumentTextBuilder::endTable() {
    if (!m_table || m_cell) {
      misuse("no table can end here");
    }
    Table table = std::move(*m_table);
    m_table.reset();
    if (table.rowCells > 0) {
      table.rowEnds.push_back(table.cells.size());
    }
    std::size_t columns = 0;
    std::size_t begin = 0;
    for (const auto end : table.rowEnds) {
      columns = std::max(columns, end - begin);
      begin = end;
    }
    if (columns == 0) {
      return;
    }
    StyledBlock block;
    block.kind = BlockKind::Table;
    block.columns = columns;
    block.alignments.assign(columns, CellAlign::Start);
    begin = 0;
    // Whole rows only, each padded to the widest row.
    for (const auto end : table.rowEnds) {
      if (m_styled.linesLeft < columns) {
        m_document.linesCapped = true;
        break;
      }
      for (std::size_t column = 0; column < columns; ++column) {
        std::vector<StyledRun> runs;
        if (begin + column < end) {
          runs = std::move(table.cells[begin + column]);
        }
        // Never refused: the row's room was checked above.
        styled::addLine(m_styled, block, std::move(runs), kPlainKind);
      }
      begin = end;
    }
    if (!block.lines.empty()) {
      m_document.blocks.push_back(std::move(block));
    }
  }
} // namespace luciole::formats
