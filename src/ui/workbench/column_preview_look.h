#pragma once

#include "ui/workbench/column_preview_loads.h"

#include <functional>
#include <memory>

namespace luciole {
  // Whether the load of `kind` takes the second look of startLookLoad: every kind that reads a file's own format
  // from its bytes. Still, Notice and Link do not; a Link's target and a Notice's fallback start their own.
  bool takesLook(ColumnPreviewKind kind);

  // The load of `request.kind` with a second look at the file's first bytes. The load of the name runs as it does
  // without the look, and a load that reads the file is never questioned. When it fails, or shows the bytes of a
  // file raw, or (a Sniffed kind) hands the file to the page's own preview, the load reads the first
  // kContentHeadBytes bytes once and matches them with detectContent. A format other than the file's own type that a
  // loader here reads is then shown through that loader, started on the entry with the format's type, and the note
  // says "This file is named as MPEG-4 video but holds a PDF document." (or, where the type says nothing, "This file
  // holds a PDF document, which its name does not say."). Text is a target only for a file that is not a table, a
  // model or text itself. A video or sound needs `request.playback`. With no match, or the type the file already had,
  // the first load's own result stands; the look is never repeated for a file. Its status is Loading while the bytes
  // are read. A result of the look is never offered as a table to edit.
  std::unique_ptr<ColumnPreviewLoad> startLookLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
      std::function<void()> frameNeeded
  );
} // namespace luciole
