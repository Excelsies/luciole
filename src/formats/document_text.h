#pragma once

#include "formats/styled_markdown.h"
#include "formats/styled_text.h"
#include "formats/xml_reader.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The text of a word-processing document as styled blocks: what the Word and OpenDocument readers build.
namespace luciole::formats {
  // Table columns kept; a wider row is cut and the document marked parserCapped.
  inline constexpr std::size_t kMaxDocumentColumns = 32;
  // List nesting drawn; a deeper item is drawn at this level and the document marked parserCapped.
  inline constexpr std::uint8_t kMaxDocumentIndent = 8;
  inline constexpr std::size_t kMaxDocumentMarkerBytes = 16;
  inline constexpr std::string_view kBullet = "•";
  // Start values and counts are held to this, so a marker stays within kMaxDocumentMarkerBytes.
  inline constexpr std::int64_t kMaxListStart = 1'000'000'000;
  // Steps followed along a chain of styles, so a style that is its own ancestor ends.
  inline constexpr std::size_t kMaxBasedOn = 16;

  enum class NumberFormat : std::uint8_t { Decimal, LowerLetter, UpperLetter, LowerRoman, UpperRoman };

  // How letters count past z. Positional counts a ... z, aa, ab ... az, ba ...; Repeated, which is Word's, writes the
  // letter again: a ... z, aa, bb ... zz, aaa, bbb ....
  enum class LetterCount : std::uint8_t { Positional, Repeated };

  // The marker of a numbered list item: "3.", "c.", "C.", "iii." or "III.". Roman numerals reach 3999. A value a
  // format cannot express (below 1, or past 3999 in roman), and a letter marker that with its "." would pass
  // kMaxDocumentMarkerBytes (length worked out first, nothing long is built), are written in decimal.
  std::string numberMarker(NumberFormat format, std::int64_t value, LetterCount count = LetterCount::Positional);

  struct DocumentLimits {
    XmlLimits xml;
    std::size_t maxStyles = 10'000; // styles, list styles and numbering entries kept; later ones are left out
    std::size_t maxTextBytes = kStyledTextBytes; // text kept, in bytes
    std::size_t maxLines = kStyledTextLines;     // lines kept, table cells included
  };

  enum class DocumentError : std::uint8_t {
    MissingMember, // the archive has no member the document needs
    Xml,           // a member is not well-formed XML or passes an XML limit
  };

  // Calls `visit(event, elementDepth)` for each event until End, an error, or a visit that returns false. For a
  // start tag the depth is the element's own; for an end tag the depth the element had while open. The event limit
  // bounds the loop.
  template <typename Visit>
  std::expected<void, DocumentError> visitDocumentXml(std::string_view bytes, const XmlLimits& limits, Visit&& visit) {
    XmlReader reader(bytes, limits);
    for (std::size_t calls = 0; calls <= limits.maxEvents; ++calls) {
      const auto event = reader.next();
      if (!event) {
        return std::unexpected(DocumentError::Xml);
      }
      if (event->kind == XmlEventKind::End) {
        return {};
      }
      const std::size_t depth = event->kind == XmlEventKind::EndElement ? reader.depth() + 1 : reader.depth();
      if (!visit(*event, depth)) {
        return {};
      }
    }
    return std::unexpected(DocumentError::Xml);
  }

  // How a paragraph is set: a heading level from 1 to 6 (0 for body text), the list nesting that indents it, and the
  // marker of a list item ("•" or "3.").
  struct ParagraphSpec {
    std::uint8_t heading = 0;
    std::size_t indent = 0;
    std::string marker;
  };

  struct TextFace {
    bool bold = false;
    bool italic = false;
    bool link = false;
  };

  // Builds a StyledDocument from paragraphs and tables in reading order. Paragraphs become prose blocks; a table
  // becomes a table block whose first row is its first row, with one line per cell. Inside a table cell the
  // paragraphs and line breaks read as one line, joined by spaces. A paragraph with no text and no marker adds
  // nothing. Text is cleaned as styled text is: invalid UTF-8 and control characters are replaced, and line breaks
  // in text read as spaces. The text bytes and lines stay within DocumentLimits; the first text or line left out
  // marks the document bytesCapped or linesCapped, and full() turns true. Calls out of order throw std::logic_error.
  class DocumentTextBuilder {
  public:
    DocumentTextBuilder(StyledDocument& document, const DocumentLimits& limits);

    // Something was left out: the reader may stop.
    bool full() const;
    // Marks the document as cut at a limit of the reader's own, as the Markdown parser's limits do.
    void markCapped();

    void beginParagraph(const ParagraphSpec& spec);
    void addText(std::string_view text, const TextFace& face);
    void addBreak();
    void endParagraph();
    bool paragraphOpen() const noexcept { return m_paragraph.has_value(); }

    void beginTable();
    void beginCell();
    // Ends the cell and adds `extraColumns` empty cells after it, for a cell that spans columns.
    void endCell(std::size_t extraColumns = 0);
    void endRow();
    void endTable();
    bool cellOpen() const noexcept { return m_cell.has_value(); }
    bool tableOpen() const noexcept { return m_table.has_value(); }

  private:
    struct Paragraph {
      ParagraphSpec spec;
      std::vector<std::vector<StyledRun>> lines;
    };

    struct Table {
      std::vector<std::vector<StyledRun>> cells; // row by row
      std::vector<std::size_t> rowEnds;          // where each row ends in `cells`
      std::size_t rowCells = 0;                  // kept in the open row
    };

    void emit(Paragraph&& paragraph);
    void addCell(std::vector<StyledRun>&& runs);

    StyledDocument& m_document;
    styled::Builder m_styled;
    std::size_t m_bytesLeft;
    std::optional<Paragraph> m_paragraph;
    std::optional<Table> m_table;
    std::optional<std::vector<StyledRun>> m_cell;
  };
} // namespace luciole::formats
