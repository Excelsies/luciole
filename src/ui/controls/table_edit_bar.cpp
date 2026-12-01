#include "ui/controls/table_edit_bar.h"

#include "i18n/i18n.h"
#include "ui/controls/button.h"
#include "ui/controls/table_view_cell.h"
#include "ui/style.h"

#include <cmath>
#include <memory>
#include <string_view>

namespace luciole {
  namespace {
    struct EditFace {
      std::string_view glyph;
      std::string_view tooltipKey;
    };

    constexpr std::array<EditFace, kTableEditCount> kFaces{{
        {.glyph = "row-insert-bottom", .tooltipKey = "ui.table-edit-bar.insert-row-below"},
        {.glyph = "row-remove", .tooltipKey = "ui.table-edit-bar.delete-row"},
        {.glyph = "column-insert-right", .tooltipKey = "ui.table-edit-bar.insert-column-to-right"},
        {.glyph = "column-remove", .tooltipKey = "ui.table-edit-bar.delete-column"},
        {.glyph = "arrow-back-up", .tooltipKey = "common.undo"},
        {.glyph = "arrow-forward-up", .tooltipKey = "common.redo"},
    }};
  } // namespace

  TableEditBar::TableEditBar() {
    setDirection(FlexDirection::Horizontal);
    setAlign(FlexAlign::Center);
    setPadding(0, Style::spaceXs);
    for (std::size_t index = 0; index < kTableEditCount; ++index) {
      auto button = std::make_unique<Button>();
      button->setVariant(ButtonVariant::Ghost);
      button->setGlyph(kFaces[index].glyph);
      button->setTooltip(i18n::tr(kFaces[index].tooltipKey));
      button->setOnClick([this, index] {
        if (m_buttons[index]->enabled() && onRequest) {
          onRequest(static_cast<TableEdit>(index));
        }
      });
      m_buttons[index] = static_cast<Button*>(addChild(std::move(button)));
    }
  }

  TableEditBar::~TableEditBar() = default;

  void TableEditBar::setTextSize(float size) {
    if (!std::isfinite(size) || size <= 0) {
      return;
    }
    const float row = std::ceil(size * kTableRowEm);
    for (Button* button : m_buttons) {
      button->setGlyphSize(size);
      button->setControlHeight(row);
      button->setMinWidth(row);
      button->setPadding((row - size) / 2);
    }
    setMinHeight(row);
  }

  void TableEditBar::setAvailable(TableEdit edit, bool available) { button(edit).setEnabled(available); }

  bool TableEditBar::available(TableEdit edit) const { return button(edit).enabled(); }

  Button& TableEditBar::button(TableEdit edit) const { return *m_buttons[static_cast<std::size_t>(edit)]; }
} // namespace luciole
