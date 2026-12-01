#include "formats/document_word.h"

#include "formats/document_word_parts.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace luciole::formats {
  namespace {
    constexpr std::string_view kDocumentPart = "word/document.xml";
    constexpr std::string_view kStylesPart = "word/styles.xml";
    constexpr std::string_view kNumberingPart = "word/numbering.xml";
    constexpr std::size_t kMaxLevel = 1000;

    // Elements whose content is not text of the body: pictures, shapes, the fallback of alternate content, and the
    // properties a tracked change replaced.
    bool skipped(std::string_view local) {
      return local == "drawing"
          || local == "pict"
          || local == "object"
          || local == "Fallback" // check-i18n:ignore-line
          || local == "txbxContent"
          || local.ends_with("PrChange"); // check-i18n:ignore-line
    }

    std::optional<std::size_t> countOf(std::string_view text) {
      std::size_t out = 0;
      const auto [end, status] = std::from_chars(text.data(), text.data() + text.size(), out);
      if (text.empty() || status != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
      }
      return std::min(out, kMaxLevel);
    }

    // A toggle property such as <w:b/> or <w:b w:val="0"/>.
    bool toggled(const XmlEvent& event) {
      const auto val = attributeValueByLocalName(event.attributes, "val");
      return !val || !(*val == "0" || *val == "false" || *val == "off");
    }

    int levelOf(std::string_view text) {
      return countOf(text).transform([](std::size_t level) { return static_cast<int>(level); }).value_or(-1);
    }

    // Reads word/document.xml event by event into the builder.
    class BodyReader {
    public:
      BodyReader(DocumentTextBuilder& builder, const word::Styles& styles, word::Numbering& numbering)
          : m_builder(builder), m_styles(styles), m_numbering(numbering) {}

      // False once the document is cut and the rest need not be read.
      bool visit(const XmlEvent& event, std::size_t depth) {
        if (event.kind == XmlEventKind::StartElement) {
          start(event, depth);
        } else if (event.kind == XmlEventKind::EndElement) {
          end(localName(event.name), depth);
        } else if (m_text && !m_skip && begin()) {
          m_builder.addText(event.text, face());
        }
        // A cut document is read on only to close the paragraph or table it is in, so that is not lost.
        return !m_builder.full() || m_paragraph || m_tables > 0;
      }

    private:
      void start(const XmlEvent& event, std::size_t depth) {
        if (m_skip) {
          return;
        }
        const auto local = localName(event.name);
        if (skipped(local)) {
          m_skip = depth;
        } else if (local == "tbl" || local == "tr" || local == "tc") {
          startTable(local);
        } else if (local == "gridSpan") {
          if (!m_paragraph && m_tables == 1 && m_rows == 1 && m_cells == 1) {
            const auto span = countOf(attributeValueByLocalName(event.attributes, "val").value_or(""));
            m_span = std::clamp<std::size_t>(span.value_or(1), 1, kMaxDocumentColumns);
          }
        } else if (local == "p") {
          startParagraph(depth);
        } else if (m_paragraph) {
          startInParagraph(local, event, depth);
        }
      }

      void startParagraph(std::size_t depth) {
        if (m_paragraph) {
          return; // a paragraph inside a paragraph reads as part of it
        }
        m_paragraph = depth;
        m_styleId.clear();
        m_numId.clear();
        m_level = -1;
        m_outline = -1;
        m_begun = false;
        m_active = false;
      }

      void startInParagraph(std::string_view local, const XmlEvent& event, std::size_t depth) {
        if (m_properties) {
          paragraphProperty(local, event);
        } else if (m_runProperties) {
          if (local == "b") {
            m_bold = toggled(event);
          } else if (local == "i") {
            m_italic = toggled(event);
          }
        } else if (local == "pPr" && !m_begun) {
          m_properties = depth;
        } else if (local == "hyperlink" && !m_link) {
          m_link = depth;
        } else if (local == "r" && !m_run) {
          m_run = depth;
          m_bold = false;
          m_italic = false;
        } else if (local == "rPr" && m_run) {
          m_runProperties = depth;
        } else if (m_run) {
          inRun(local, event, depth);
        }
      }

      void inRun(std::string_view local, const XmlEvent& event, std::size_t depth) {
        if (local == "t") {
          m_text = depth;
        } else if (local == "br") {
          const auto type = attributeValueByLocalName(event.attributes, "type");
          if (!type || *type == "textWrapping") {
            lineBreak();
          }
        } else if (local == "cr") {
          lineBreak();
        } else if (local == "tab" || local == "ptab") {
          literal("\t");
        } else if (local == "noBreakHyphen") {
          literal("-");
        }
      }

      void paragraphProperty(std::string_view local, const XmlEvent& event) {
        const auto val = attributeValueByLocalName(event.attributes, "val").value_or("");
        if (local == "pStyle") {
          m_styleId = std::string(val);
        } else if (local == "outlineLvl") {
          m_outline = levelOf(val);
        } else if (local == "numId") {
          m_numId = std::string(val);
        } else if (local == "ilvl") {
          m_level = levelOf(val);
        }
      }

      // Tables, rows and cells are counted at every nesting; only the outermost table's own rows and cells build a
      // table, and what a nested table holds reads as text of the cell around it.
      void startTable(std::string_view local) {
        if (local == "tbl") {
          if (m_tables++ == 0) {
            closeParagraph();
            m_paragraph.reset();
            m_builder.beginTable();
          }
        } else if (local == "tr") {
          ++m_rows;
        } else {
          if (m_tables == 1 && m_rows == 1 && m_cells == 0) {
            m_builder.beginCell();
            m_span = 1;
          }
          ++m_cells;
        }
      }

      void end(std::string_view local, std::size_t depth) {
        if (m_skip) {
          if (m_skip == depth) {
            m_skip.reset();
          }
          return;
        }
        if (local == "tbl" || local == "tr" || local == "tc") {
          endTable(local);
        } else if (m_text == depth) {
          m_text.reset();
        } else if (m_runProperties == depth) {
          m_runProperties.reset();
        } else if (m_run == depth) {
          m_run.reset();
        } else if (m_link == depth) {
          m_link.reset();
        } else if (m_properties == depth) {
          m_properties.reset();
        } else if (m_paragraph == depth) {
          begin();
          closeParagraph();
          m_paragraph.reset();
        }
      }

      void endTable(std::string_view local) {
        if (local == "tc") {
          if (m_tables == 1 && m_rows == 1 && m_cells == 1) {
            closeParagraph();
            m_builder.endCell(m_span - 1);
          }
          m_cells -= m_cells > 0 ? 1 : 0;
        } else if (local == "tr") {
          if (m_tables == 1 && m_rows == 1) {
            m_builder.endRow();
          }
          m_rows -= m_rows > 0 ? 1 : 0;
        } else {
          if (m_tables == 1) {
            m_builder.endTable();
          }
          m_tables -= m_tables > 0 ? 1 : 0;
        }
      }

      TextFace face() const { return {.bold = m_bold, .italic = m_italic, .link = m_link.has_value()}; }

      // Opens the builder's paragraph from what the paragraph's properties said; false where none can open, in a
      // table outside its cells.
      bool begin() {
        if (!m_paragraph) {
          return false;
        }
        if (m_begun) {
          return m_active;
        }
        m_begun = true;
        if (m_builder.tableOpen() && !m_builder.cellOpen()) {
          return false;
        }
        const auto style = m_styles.resolve(m_styleId);
        ParagraphSpec spec;
        spec.heading = m_outline >= 0 ? word::outlineHeading(m_outline) : style.heading;
        // The paragraph's own list wins over its style's, and numId 0 means no list.
        const bool own = !m_numId.empty();
        const std::string& numId = own ? m_numId : style.numId;
        if (!numId.empty() && numId != "0") {
          const auto level = m_level >= 0 ? static_cast<std::size_t>(m_level) : (own ? 0 : style.level);
          if (auto marker = m_numbering.nextMarker(numId, level)) {
            spec.marker = std::move(*marker);
            spec.indent = level + 1;
          }
        }
        m_builder.beginParagraph(spec);
        m_active = true;
        return true;
      }

      void closeParagraph() {
        if (m_active && m_builder.paragraphOpen()) {
          m_builder.endParagraph();
        }
        m_active = false;
        m_begun = false;
      }

      void lineBreak() {
        if (begin()) {
          m_builder.addBreak();
        }
      }

      void literal(std::string_view text) {
        if (begin()) {
          m_builder.addText(text, face());
        }
      }

      DocumentTextBuilder& m_builder;
      const word::Styles& m_styles;
      word::Numbering& m_numbering;
      std::optional<std::size_t> m_skip;
      std::optional<std::size_t> m_paragraph;
      std::optional<std::size_t> m_properties;
      std::optional<std::size_t> m_run;
      std::optional<std::size_t> m_runProperties;
      std::optional<std::size_t> m_text;
      std::optional<std::size_t> m_link;
      std::string m_styleId;
      std::string m_numId;
      int m_level = -1;
      int m_outline = -1;
      std::size_t m_tables = 0;
      std::size_t m_rows = 0;
      std::size_t m_cells = 0;
      std::size_t m_span = 1;
      bool m_begun = false;
      bool m_active = false;
      bool m_bold = false;
      bool m_italic = false;
    };
  } // namespace

  std::expected<StyledDocument, DocumentError> readWord(const MemberReader& members, const DocumentLimits& limits) {
    // Every part is read before any is parsed, so a reader that stops at a size limit stops the same way each time.
    const auto body = members(kDocumentPart);
    const auto stylesBytes = members(kStylesPart);
    const auto numberingBytes = members(kNumberingPart);
    if (!body) {
      return std::unexpected(DocumentError::MissingMember);
    }
    word::Styles styles;
    if (stylesBytes) {
      auto read = word::Styles::read(*stylesBytes, limits);
      if (!read) {
        return std::unexpected(read.error());
      }
      styles = std::move(*read);
    }
    word::Numbering numbering;
    if (numberingBytes) {
      auto read = word::Numbering::read(*numberingBytes, limits);
      if (!read) {
        return std::unexpected(read.error());
      }
      numbering = std::move(*read);
    }
    StyledDocument document;
    DocumentTextBuilder builder(document, limits);
    if (styles.capped() || numbering.capped()) {
      builder.markCapped();
    }
    BodyReader reader(builder, styles, numbering);
    const auto read = visitDocumentXml(*body, limits.xml, [&reader](const XmlEvent& event, std::size_t depth) {
      return reader.visit(event, depth);
    });
    if (!read) {
      return std::unexpected(read.error());
    }
    return document;
  }
} // namespace luciole::formats
