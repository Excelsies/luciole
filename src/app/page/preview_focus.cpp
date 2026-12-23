#include "app/page/preview_focus.h"

#include "app/page/workbench_preview.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/select.h"
#include "ui/controls/text_tile_view.h"
#include "ui/workbench/column_preview_view.h"

#include <utility>

namespace luciole {
  namespace {
    // `node` is `ancestor` or lies below it; the walk is bounded by the depth of the scene.
    bool inside(const Node* node, const Node* ancestor) {
      for (; ancestor != nullptr && node != nullptr; node = node->parent()) {
        if (node == ancestor) {
          return true;
        }
      }
      return false;
    }
  } // namespace

  PreviewFocus::PreviewFocus(
      InputDispatcher& dispatcher, const ColumnPreviewView& view, const WorkbenchPreview& preview,
      std::function<void()> focusList
  )
      : m_dispatcher(dispatcher), m_view(view), m_preview(preview), m_focusList(std::move(focusList)) {}

  void PreviewFocus::update() {
    const auto& row = m_view.encodingRow();
    const bool open = row.candidateSelect().open() || row.otherSelect().open();
    if (m_dropdownOpen && !open) {
      // The dropdown closed, chosen from or dismissed: a keyboard that was on it goes back to the text.
      if (auto* text = dynamic_cast<TextTileView*>(m_view.content());
          text != nullptr && inside(m_dispatcher.focusedArea(), &row)) {
        m_dispatcher.setFocus(&text->inputArea());
      }
    }
    m_dropdownOpen = open;
    const auto loads = m_preview.loadsStarted();
    if (const auto* focused = m_dispatcher.focusedArea(); focused != nullptr) {
      m_heldLoad = inside(focused, m_view.content()) ? std::optional(loads) : std::nullopt;
      return;
    }
    // No focus now: the content that had it is gone when another load made its own, or none is shown.
    if (m_heldLoad && (*m_heldLoad != loads || m_view.content() == nullptr)) {
      m_focusList();
    }
    m_heldLoad.reset();
  }
} // namespace luciole
