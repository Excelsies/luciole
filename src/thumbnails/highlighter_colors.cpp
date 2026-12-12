#include "thumbnails/highlighter_colors.h"

#include "core/log.h"
#include "editing/source_document.h"
#include "formats/styled_shape.h"
#include "fs/gio_ptr.h"
#include "thumbnails/preview_highlight.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace luciole {
  namespace {
    using formats::StyleRole;

    // The palette color each slot draws (the side pane's table) and the role that has that color: 0 on-surface
    // variant, 1 error, 2 tertiary, 3 secondary, 4 and 5 primary, 6 tertiary, 7 on-surface.
    constexpr std::array<StyleRole, 8> kSlotRoles{
        StyleRole::Comment, StyleRole::Removal, StyleRole::String,    StyleRole::Number,
        StyleRole::Keyword, StyleRole::Keyword, StyleRole::Attribute, StyleRole::Plain,
    };

    constexpr std::string_view kTabSpaces = "    ";
    // The external highlighter's output holds the text and some escapes per color change: the same ratio upstream
    // allows.
    constexpr std::size_t kOutputPerInputByte = 16;
    constexpr std::size_t kMaxOutputLimit = 4U * 1024U * 1024U;
  } // namespace

  StyleRole highlighterRole(unsigned slot) {
    if (slot >= kSlotRoles.size()) {
      throw std::out_of_range("a highlighter color slot is 0 through 7");
    }
    return kSlotRoles[slot];
  }

  std::optional<unsigned> highlighterSlot(StyleRole role) {
    switch (role) {
    case StyleRole::Keyword:
    case StyleRole::Key:
    case StyleRole::DiffHeader:
    case StyleRole::Heading:
      return 4;
    case StyleRole::Number:
    case StyleRole::Literal:
    case StyleRole::Tag:
    case StyleRole::Hunk:
    case StyleRole::Link:
      return 3;
    case StyleRole::String:
    case StyleRole::Attribute:
    case StyleRole::Addition:
      return 2;
    case StyleRole::Comment:
    case StyleRole::Punctuation:
    case StyleRole::Quote:
      return 0;
    case StyleRole::Removal:
      return 1;
    case StyleRole::Plain:
    case StyleRole::Emphasis:
    case StyleRole::Strong:
    case StyleRole::InlineCode:
      return std::nullopt;
    }
    return std::nullopt;
  }

  TabMap::TabMap(std::string_view shown) {
    m_expanded.reserve(shown.size());
    for (std::size_t at = 0; at < shown.size(); ++at) {
      if (shown[at] == '\t') {
        m_tabs.push_back({.expanded = m_expanded.size(), .shown = at});
        m_expanded += kTabSpaces;
      } else {
        m_expanded += shown[at];
      }
    }
  }

  std::size_t TabMap::shownOffset(std::size_t offset, Edge edge) const {
    const auto after = std::ranges::upper_bound(m_tabs, offset, {}, &Tab::expanded);
    if (after == m_tabs.begin()) {
      return offset;
    }
    const auto& tab = *std::prev(after);
    const auto past = tab.expanded + kTabSpaces.size();
    if (offset >= past) {
      return offset - past + tab.shown + 1;
    }
    return edge == Edge::End && offset > tab.expanded ? tab.shown + 1 : tab.shown;
  }

  std::vector<formats::ColorSpan>
  highlighterSpans(const TextDocument& document, std::string_view name, GCancellable* cancel) {
    const bool text = document.state == TextDocumentState::Shown || document.state == TextDocumentState::Cut;
    if (!text || !document.unknownLanguage || !document.shownText || document.shownText->empty()) {
      return {};
    }
    if (const GString bat(g_find_program_in_path("bat")); !bat) {
      return {};
    }
    const TabMap tabs(*document.shownText);
    const auto limit = std::clamp(kOutputPerInputByte * tabs.expanded().size(), kHighlightOutputLimit, kMaxOutputLimit);
    const auto spans = highlightPreview(tabs.expanded(), std::string(name), cancel, limit);
    std::vector<formats::ColorSpan> colors;
    colors.reserve(spans.size());
    for (const auto& span : spans) {
      const auto role = highlighterRole(span.color);
      if (role != formats::StyleRole::Plain) {
        colors.push_back(
            {.begin = tabs.shownOffset(span.begin, TabMap::Edge::Begin),
             .end = tabs.shownOffset(span.end, TabMap::Edge::End),
             .role = role}
        );
      }
    }
    return colors;
  }

  std::optional<TextDocument>
  highlighterColors(const TextDocument& document, const TextRequest& request, GCancellable* cancel) {
    const auto colors = highlighterSpans(document, request.name, cancel);
    if (colors.empty()) {
      return std::nullopt;
    }
    return coloredDocument(document, request, colors);
  }

  std::optional<TextDocument> coloredDocument(
      const TextDocument& document, const TextRequest& request, std::span<const formats::ColorSpan> colors
  ) {
    if (!document.shownText || !document.document) {
      return std::nullopt;
    }
    auto colored = document;
    const auto& shown = *document.shownText;
    // The shown text is cleaned and cut already: styling it must not cut it again, or it would differ from the text
    // on screen (control characters grew after the cut).
    auto limits = request.limits;
    limits.bytes = shown.size();
    auto styled = request.presentation == TextPresentation::Source
        ? editing::sourceDocument(shown, document.kind, limits, colors)
        : formats::styledText(shown, document.kind, limits, colors);
    // The shown text was already cut, so the caps are those of the first styling.
    styled.bytesCapped = document.document->bytesCapped;
    styled.linesCapped = document.document->linesCapped;
    styled.widthCapped = document.document->widthCapped;
    styled.parserCapped = document.document->parserCapped;
    if (!formats::sameLines(styled, *document.document)) {
      logDebug("[preview] the highlighter's text is not the shown text; colors dropped");
      return std::nullopt;
    }
    colored.document = std::make_shared<const formats::StyledDocument>(std::move(styled));
    return colored;
  }
} // namespace luciole
