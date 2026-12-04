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
  // file raw, or (a Sniffed kind) hands the file to the page's own preview, or lists as a ZIP a file whose name says
  // nothing (a Word or Excel file is one to the system), the load reads the first kContentHeadBytes bytes once and
  // matches them with detectContent. A format other than the file's own that a loader here reads is then shown
  // through that loader, started on the entry with the format's type, and the note says "This file is named as
  // MPEG-4 video but holds a PDF document." (or, where the name says nothing, "This file holds a PDF document, which
  // its name does not say."). Text is a target only from a Picture, Animation, Media or Pdf kind, an archive only
  // from a Binary or Text kind whose name is no archive container's. A video or sound needs `request.playback`. With
  // no match, or the same format under another spelling of its type, the first load's own result stands and no
  // note is made; the look is never repeated for a file. Its status is Loading while the bytes are read. A result of
  // the look is never offered as a table to edit.
  std::unique_ptr<ColumnPreviewLoad> startLookLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
      std::function<void()> frameNeeded
  );
} // namespace luciole
