#include "formats/styled_shape.h"
#include "formats/styled_text.h"
#include "ui/controls/text_tile_view.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace {
  namespace formats = luciole::formats;

  bool sameShape(const luciole::TextDocument& shown, const luciole::TextDocument& other) {
    const auto text = [](const luciole::TextDocument& document) {
      return (document.state == luciole::TextDocumentState::Shown || document.state == luciole::TextDocumentState::Cut)
          && document.document != nullptr;
    };
    return text(shown)
        && text(other)
        && shown.state == other.state
        && formats::sameLines(*shown.document, *other.document);
  }
} // namespace

bool TextTileView::recolor(const luciole::TextDocument& document) {
  if (!sameShape(m_source, document)) {
    return false;
  }
  m_recolored = document.document;
  openRecoloredWhenCovered();
  needFrame();
  return true;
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
