#pragma once

#include "model/details_columns.h"
#include "ui/controls/context_menu.h"

namespace luciole {
  // The columns menu's row for `column`, in the flat list and in the media submenus. A column that is chosen but that
  // a Workbench list leaves out for room says so, is shown as chosen and cannot be changed there.
  ContextMenuControlEntry columnMenuEntry(
      DetailsColumn column, ViewMode mode, const DetailsColumns& shown, const DetailsColumnVisibility& chosen
  );
} // namespace luciole
