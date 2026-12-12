#include "formats/styled_text.h"
#include "ui/controls/text_tile_view.h"

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <utility>

namespace {
  namespace formats = luciole::formats;

  bool sameText(const formats::StyledLine& a, const formats::StyledLine& b) {
    return formats::joinedText(a) == formats::joinedText(b);
  }

  bool sameBlock(const formats::StyledBlock& a, const formats::StyledBlock& b) {
    return a.kind == b.kind && a.lines.size() == b.lines.size() && std::ranges::equal(a.lines, b.lines, sameText);
  }

  bool sameShape(const luciole::TextDocument& shown, const luciole::TextDocument& other) {
    const auto text = [](const luciole::TextDocument& document) {
      return (document.state == luciole::TextDocumentState::Shown || document.state == luciole::TextDocumentState::Cut)
          && document.document != nullptr;
    };
    return text(shown)
        && text(other)
        && shown.state == other.state
        && std::ranges::equal(shown.document->blocks, other.document->blocks, sameBlock);
  }
} // namespace

void TextTileView::recolor(const luciole::TextDocument& document) {
  if (!sameShape(m_source, document)) {
    throw std::invalid_argument("recolor needs the text it is shown, in the same blocks and lines");
  }
  m_recolored = document.document;
  openRecoloredWhenCovered();
  needFrame();
}

void TextTileView::openRecoloredWhenCovered() {
  if (!m_recolored || !shownCovered()) {
    return;
  }
  m_source.document = std::move(m_recolored);
  m_recolored.reset();
  if (!m_handle.valid()) {
    return; // nothing is laid out yet: the layout to come is of this document
  }
  m_revisionBase = latestRevision();
  m_handle.close();
  m_target = m_shown;
  m_arrived.clear();
  m_asked.clear();
  m_broken.clear();
  open(m_requested.value_or(desiredKey()));
}
