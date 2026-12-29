#include "app/page/column_menu_entry.h"

#include "i18n/i18n.h"
#include "workbench/column_plan.h"

namespace luciole {
  ContextMenuControlEntry columnMenuEntry(
      DetailsColumn column, ViewMode mode, const DetailsColumns& shown, const DetailsColumnVisibility& chosen
  ) {
    const bool leftOut = workbench::columnLeftOut(mode, shown, chosen, column);
    const auto label = i18n::tr(detailsColumnLabelKey(column));
    return {
        .id = static_cast<int>(column) + 1,
        .label = leftOut ? i18n::tr("workbench.columns-menu.left-out", "label", label) : label,
        .enabled = !leftOut,
        .checkmark = true,
        .toggleState = detailsColumnVisible(chosen, column) ? 1 : 0,
        .glyph = std::string(detailsColumnGlyph(column))
    };
  }
} // namespace luciole
