#pragma once

#include "formats/styled_text.h"
#include "imaging/text_document_loader.h"

#include <cstddef>
#include <gio/gio.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The external highlighter (bat) colors the text of a file whose language the built-in highlighter does not know, and
// how its eight ANSI colors and the fork's style roles stand for each other.
namespace luciole {
  // The role of upstream's ANSI slot (0 through 7). Throws std::out_of_range for a slot past 7.
  formats::StyleRole highlighterRole(unsigned slot);

  // The slot that draws the role in the color the Workbench gives it; none for roles drawn in the text color.
  std::optional<unsigned> highlighterSlot(formats::StyleRole role);

  // A text with each tab as four spaces, which the external highlighter is given, and the way back from offsets in
  // that text to offsets in the original.
  class TabMap {
  public:
    explicit TabMap(std::string_view shown);

    const std::string& expanded() const { return m_expanded; }

    enum class Edge : std::uint8_t { Begin, End };

    // The offset in the original text of `offset` in the expanded one. An edge inside an expanded tab snaps to the
    // tab's start for a Begin and to its end for an End.
    std::size_t shownOffset(std::size_t offset, Edge edge) const;

  private:
    struct Tab {
      std::size_t expanded = 0; // where its four spaces start
      std::size_t shown = 0;    // where the tab is
    };

    std::string m_expanded;
    std::vector<Tab> m_tabs;
  };

  // Worker-only. The colors the external highlighter gives the document's shownText, as byte offsets into it. None
  // when the document is not a Shown or Cut text of unknown language, the highlighter is not on PATH, fails, times
  // out or is cancelled.
  std::vector<formats::ColorSpan>
  highlighterSpans(const TextDocument& document, std::string_view name, GCancellable* cancel);

  // The document styled again with `colors`, byte offsets into its shownText, in the presentation and limits of
  // `request`: what highlighterColors makes of the external highlighter's spans.
  std::optional<TextDocument>
  coloredDocument(const TextDocument& document, const TextRequest& request, std::span<const formats::ColorSpan> colors);

  // Worker-only. The document colored by the external highlighter, in the presentation and limits of `request`. None
  // when the document is not a Shown or Cut text of unknown language, the highlighter is not on PATH, fails, times
  // out, is cancelled, or colors nothing. The text stays as it is in every such case.
  std::optional<TextDocument>
  highlighterColors(const TextDocument& document, const TextRequest& request, GCancellable* cancel);
} // namespace luciole
