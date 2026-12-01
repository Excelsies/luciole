#include "formats/document_odf.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace luciole::formats {
  namespace {
    constexpr std::string_view kContentPart = "content.xml";
    constexpr std::string_view kStylesPart = "styles.xml";
    constexpr std::size_t kMaxSpaces = 256;
    constexpr std::size_t kListLevels = 10;

    struct StyleInfo {
      std::string parent;
      std::optional<bool> bold;
      std::optional<bool> italic;
    };

    struct ListLevel {
      bool number = false;
      NumberFormat format = NumberFormat::Decimal;
      LetterCount letters = LetterCount::Positional; // style:num-letter-sync="true" repeats the letter
      std::int64_t start = 1;
    };

    using ListLevels = std::array<ListLevel, kListLevels>;

    struct ListFrame {
      std::size_t depth = 0;
      std::string style;
      std::int64_t count = -1; // the last number shown; -1 before the first item
    };

    struct SpanFrame {
      std::size_t depth = 0;
      bool bold = false;
      bool italic = false;
    };

    std::optional<std::int64_t> integerOf(std::string_view text) {
      const auto count = parseSheetCount(text);
      if (!count) {
        return std::nullopt;
      }
      return static_cast<std::int64_t>(std::min<std::uint64_t>(*count, kMaxListStart));
    }

    std::string_view attribute(const XmlEvent& event, std::string_view name) {
      return attributeValue(event.attributes, name).value_or("");
    }

    // The key of a style: styles of different families may share a name.
    std::string styleKey(std::string_view family, std::string_view name) {
      std::string key(family);
      key += '/';
      key += name;
      return key;
    }

    NumberFormat numberFormatOf(std::string_view format) {
      if (format == "a") {
        return NumberFormat::LowerLetter;
      }
      if (format == "A") {
        return NumberFormat::UpperLetter;
      }
      if (format == "i") {
        return NumberFormat::LowerRoman;
      }
      return format == "I" ? NumberFormat::UpperRoman : NumberFormat::Decimal;
    }

    bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

    bool isBold(std::string_view weight) {
      return weight == "bold"
          || (weight.size() == 3 && weight[0] >= '6' && weight[0] <= '9' && weight.substr(1) == "00");
    }

    // Reads content.xml and styles.xml event by event into the builder. Styles are collected wherever they are
    // declared, and the body from office:text on.
    class Reader {
    public:
      Reader(DocumentTextBuilder& builder, const DocumentLimits& limits) : m_builder(builder), m_limits(limits) {}

      // False once the document is cut and the rest need not be read.
      bool visit(const XmlEvent& event, std::size_t depth) {
        if (event.kind == XmlEventKind::StartElement) {
          start(event, depth);
        } else if (event.kind == XmlEventKind::EndElement) {
          end(event.name, depth);
        } else if (m_paragraph && !m_skip && begin()) {
          collapse(event.text);
        }
        // A cut document is read on only to close the paragraph or table it is in, so that is not lost.
        return !m_builder.full() || m_paragraph || m_tables > 0;
      }

      bool capped() const noexcept { return m_capped; }
      // The next part starts outside any element.
      void startPart() { m_body.reset(); }

    private:
      void start(const XmlEvent& event, std::size_t depth) {
        if (m_skip) {
          return;
        }
        const auto local = localName(event.name);
        const auto space = prefix(event.name);
        if (m_style) {
          styleChild(local, event);
        } else if (m_listStyle) {
          listStyleChild(local, event);
        } else if (space == "style" && local == "style") {
          m_style = depth;
          m_styleName = styleKey(attribute(event, "style:family"), attribute(event, "style:name"));
          m_styleInfo = {.parent = std::string(attribute(event, "style:parent-style-name")), .bold = {}, .italic = {}};
        } else if (space == "text" && local == "list-style") {
          m_listStyle = depth;
          m_styleName = std::string(attribute(event, "style:name"));
          m_levels = {};
        } else if (m_body) {
          bodyStart(space, local, event, depth);
        } else if (space == "office" && local == "text") {
          m_body = depth;
        }
      }

      void styleChild(std::string_view local, const XmlEvent& event) {
        if (local != "text-properties") {
          return;
        }
        if (const auto weight = attributeValue(event.attributes, "fo:font-weight")) {
          m_styleInfo.bold = isBold(*weight);
        }
        if (const auto slant = attributeValue(event.attributes, "fo:font-style")) {
          m_styleInfo.italic = *slant == "italic" || *slant == "oblique";
        }
      }

      void listStyleChild(std::string_view local, const XmlEvent& event) {
        const bool number = local == "list-level-style-number";
        if (!number && local != "list-level-style-bullet" && local != "list-level-style-image") {
          return;
        }
        const auto level = integerOf(attribute(event, "text:level"));
        if (!level || *level < 1 || std::cmp_greater(*level, kListLevels)) {
          return;
        }
        m_levels[static_cast<std::size_t>(*level) - 1] = {
            .number = number,
            .format = numberFormatOf(attribute(event, "style:num-format")),
            .letters =
                attribute(event, "style:num-letter-sync") == "true" ? LetterCount::Repeated : LetterCount::Positional,
            .start = integerOf(attribute(event, "text:start-value")).value_or(1)
        };
      }

      void bodyStart(std::string_view space, std::string_view local, const XmlEvent& event, std::size_t depth) {
        if (space == "draw"
            || local == "annotation"
            || (space == "text" && (local == "note" || local == "tracked-changes" || local == "ruby-text"))) {
          m_skip = depth;
        } else if (space == "table") {
          startTable(local, event);
        } else if (space != "text") {
          return;
        } else if (local == "p" || local == "h") {
          startParagraph(local, event, depth);
        } else if (local == "list") {
          endEmptyItem();
          m_lists.push_back({.depth = depth, .style = listStyleOf(event), .count = -1});
        } else if (local == "list-item" || local == "list-header") {
          startItem(local == "list-header", event);
        } else if (m_paragraph) {
          inParagraph(local, event, depth);
        }
      }

      void inParagraph(std::string_view local, const XmlEvent& event, std::size_t depth) {
        if (local == "span") {
          const auto style = styleFace("text", attribute(event, "text:style-name"));
          m_spans.push_back(
              {.depth = depth, .bold = style.bold.value_or(face().bold), .italic = style.italic.value_or(face().italic)}
          );
        } else if (local == "a" && !m_link) {
          m_link = depth;
        } else if (local == "s") {
          const auto count = parseSheetCount(attribute(event, "text:c").empty() ? "1" : attribute(event, "text:c"));
          literal(std::string(std::min<std::size_t>(count.value_or(1), kMaxSpaces), ' '));
        } else if (local == "tab") {
          literal("\t");
        } else if (local == "line-break" && begin()) {
          m_builder.addBreak();
          m_spaceBefore = true;
        }
      }

      // The first of a style's own settings and those of the styles it is based on.
      StyleInfo styleFace(std::string_view family, std::string_view name) const {
        StyleInfo out;
        std::string current(name);
        // Each pass moves to the parent style; the bound ends a style that is its own ancestor.
        for (std::size_t step = 0; step < kMaxBasedOn; ++step) {
          const auto found = m_styles.find(styleKey(family, current));
          if (found == m_styles.end()) {
            break;
          }
          out.bold = out.bold ? out.bold : found->second.bold;
          out.italic = out.italic ? out.italic : found->second.italic;
          current = found->second.parent;
        }
        return out;
      }

      // 1 for Title and 2 for Subtitle, by the paragraph's style or one it is based on; else 0.
      std::uint8_t titleLevel(std::string_view name) const {
        std::string current(name);
        for (std::size_t step = 0; step < kMaxBasedOn && !current.empty(); ++step) {
          if (current == "Title") { // check-i18n:ignore-line
            return 1;
          }
          if (current == "Subtitle") { // check-i18n:ignore-line
            return 2;
          }
          const auto found = m_styles.find(styleKey("paragraph", current));
          if (found == m_styles.end()) {
            break;
          }
          current = found->second.parent;
        }
        return 0;
      }

      void startParagraph(std::string_view local, const XmlEvent& event, std::size_t depth) {
        if (m_paragraph) {
          return; // a paragraph inside a paragraph reads as part of it
        }
        m_paragraph = depth;
        m_begun = false;
        m_active = false;
        m_spaceBefore = true;
        const auto style = attribute(event, "text:style-name");
        m_heading = titleLevel(style);
        if (local == "h") {
          const auto level = integerOf(attribute(event, "text:outline-level")).value_or(1);
          m_heading = static_cast<std::uint8_t>(std::clamp<std::int64_t>(level, 1, 6));
        }
        const auto face = styleFace("paragraph", style);
        m_baseBold = face.bold.value_or(false);
        m_baseItalic = face.italic.value_or(false);
        m_spans.clear();
      }

      std::string listStyleOf(const XmlEvent& event) const {
        const auto name = attribute(event, "text:style-name");
        if (!name.empty()) {
          return std::string(name);
        }
        return m_lists.empty() ? std::string{} : m_lists.back().style;
      }

      // A new item takes the next number of its list, or the one it states; a header takes none.
      void startItem(bool header, const XmlEvent& event) {
        endEmptyItem();
        if (m_lists.empty()) {
          return;
        }
        auto& frame = m_lists.back();
        if (header) {
          return;
        }
        const auto found = m_listStyles.find(frame.style);
        const std::size_t level = std::min(m_lists.size(), kListLevels) - 1;
        const ListLevel format = found == m_listStyles.end() ? ListLevel{} : found->second[level];
        const auto stated = integerOf(attribute(event, "text:start-value"));
        frame.count = stated ? *stated : (frame.count < 0 ? format.start : std::min(frame.count + 1, kMaxListStart));
        m_marker = format.number ? numberMarker(format.format, frame.count, format.letters) : std::string(kBullet);
      }

      // An item that holds no paragraph still shows its marker.
      void endEmptyItem() {
        if (m_marker.empty() || m_paragraph) {
          return;
        }
        if (!m_builder.tableOpen() && !m_builder.paragraphOpen()) {
          m_builder.beginParagraph({.heading = 0, .indent = m_lists.size(), .marker = std::move(m_marker)});
          m_builder.endParagraph();
        }
        m_marker.clear();
      }

      void startTable(std::string_view local, const XmlEvent& event) {
        if (local == "table") {
          if (m_tables++ == 0) {
            closeParagraph();
            m_paragraph.reset();
            m_builder.beginTable();
          }
        } else if (local == "table-row") {
          ++m_rows;
        } else if (local == "table-cell" || local == "covered-table-cell") {
          if (m_tables == 1 && m_rows == 1 && m_cells == 0) {
            m_builder.beginCell();
            const auto repeat = parseSheetCount(
                attribute(event, "table:number-columns-repeated").empty()
                    ? "1"
                    : attribute(event, "table:number-columns-repeated")
            );
            m_repeat = std::max<std::uint64_t>(repeat.value_or(1), 1);
          }
          ++m_cells;
        }
      }

      void end(std::string_view name, std::size_t depth) {
        if (m_skip) {
          if (m_skip == depth) {
            m_skip.reset();
          }
          return;
        }
        const auto local = localName(name);
        if (m_style == depth) {
          m_style.reset();
          keep(
              [&] { m_styles.insert_or_assign(m_styleName, std::move(m_styleInfo)); },
              m_styles.size() + m_listStyles.size()
          );
        } else if (m_listStyle == depth) {
          m_listStyle.reset();
          keep([&] { m_listStyles.insert_or_assign(m_styleName, m_levels); }, m_styles.size() + m_listStyles.size());
        } else if (m_body && prefix(name) == "table") {
          endTable(local);
        } else if (m_paragraph == depth) {
          begin();
          closeParagraph();
          m_paragraph.reset();
        } else if (!m_spans.empty() && m_spans.back().depth == depth) {
          m_spans.pop_back();
        } else if (m_link == depth) {
          m_link.reset();
        } else if (local == "list-item" || local == "list-header") {
          endEmptyItem();
        } else if (local == "list" && !m_lists.empty() && m_lists.back().depth == depth) {
          m_lists.pop_back();
        } else if (m_body == depth) {
          m_body.reset();
        }
      }

      template <typename Store> void keep(Store&& store, std::size_t held) {
        if (held < m_limits.maxStyles) {
          store();
        } else {
          m_capped = true;
        }
      }

      void endTable(std::string_view local) {
        if (local == "table-cell" || local == "covered-table-cell") {
          if (m_tables == 1 && m_rows == 1 && m_cells == 1) {
            closeParagraph();
            if (m_repeat > kMaxDocumentColumns) {
              m_builder.markCapped();
            }
            m_builder.endCell(static_cast<std::size_t>(std::min<std::uint64_t>(m_repeat, kMaxDocumentColumns)) - 1);
          }
          m_cells -= m_cells > 0 ? 1 : 0;
        } else if (local == "table-row") {
          if (m_tables == 1 && m_rows == 1) {
            m_builder.endRow();
          }
          m_rows -= m_rows > 0 ? 1 : 0;
        } else if (local == "table") {
          if (m_tables == 1) {
            m_builder.endTable();
          }
          m_tables -= m_tables > 0 ? 1 : 0;
        }
      }

      TextFace face() const {
        const bool bold = m_spans.empty() ? m_baseBold : m_spans.back().bold;
        const bool italic = m_spans.empty() ? m_baseItalic : m_spans.back().italic;
        return {.bold = bold, .italic = italic, .link = m_link.has_value()};
      }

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
        ParagraphSpec spec{.heading = m_heading, .indent = m_lists.size(), .marker = std::move(m_marker)};
        m_marker.clear();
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

      void literal(const std::string& text) {
        if (begin()) {
          m_builder.addText(text, face());
          m_spaceBefore = false;
        }
      }

      // Character data under the format's white-space rule: runs of space, tab, CR and LF are one space, and none
      // starts a paragraph or follows a line break. Only text:s, text:tab and text:line-break make real ones.
      void collapse(std::string_view text) {
        std::string kept;
        for (const char c : text) {
          if (!isSpace(c)) {
            kept += c;
            m_spaceBefore = false;
          } else if (!m_spaceBefore) {
            kept += ' ';
            m_spaceBefore = true;
          }
        }
        m_builder.addText(kept, face());
      }

      DocumentTextBuilder& m_builder;
      DocumentLimits m_limits;
      std::map<std::string, StyleInfo, std::less<>> m_styles;
      std::map<std::string, ListLevels, std::less<>> m_listStyles;
      std::vector<ListFrame> m_lists;
      std::vector<SpanFrame> m_spans;
      std::optional<std::size_t> m_skip;
      std::optional<std::size_t> m_style;
      std::optional<std::size_t> m_listStyle;
      std::optional<std::size_t> m_body;
      std::optional<std::size_t> m_paragraph;
      std::optional<std::size_t> m_link;
      std::string m_styleName;
      StyleInfo m_styleInfo;
      ListLevels m_levels{};
      std::string m_marker; // of the item whose first paragraph has not begun
      std::size_t m_tables = 0;
      std::size_t m_rows = 0;
      std::size_t m_cells = 0;
      std::uint64_t m_repeat = 1;
      std::uint8_t m_heading = 0;
      bool m_baseBold = false;
      bool m_baseItalic = false;
      bool m_begun = false;
      bool m_spaceBefore = true; // the text so far ends in a space, or has not begun
      bool m_active = false;
      bool m_capped = false;
    };
  } // namespace

  std::expected<StyledDocument, DocumentError> readOdt(const MemberReader& members, const DocumentLimits& limits) {
    const auto content = members(kContentPart);
    if (!content) {
      return std::unexpected(DocumentError::MissingMember);
    }
    StyledDocument document;
    DocumentTextBuilder builder(document, limits);
    Reader reader(builder, limits);
    const auto visit = [&reader](const XmlEvent& event, std::size_t depth) { return reader.visit(event, depth); };
    // Named styles first, so the content finds them.
    if (const auto styles = members(kStylesPart)) {
      if (const auto read = visitDocumentXml(*styles, limits.xml, visit); !read) {
        return std::unexpected(read.error());
      }
    }
    reader.startPart();
    if (const auto read = visitDocumentXml(*content, limits.xml, visit); !read) {
      return std::unexpected(read.error());
    }
    if (reader.capped()) {
      builder.markCapped();
    }
    return document;
  }
} // namespace luciole::formats
