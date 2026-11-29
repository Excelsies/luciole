#pragma once

#include "ui/workbench/column_preview_loads.h"

#include <functional>
#include <memory>

namespace luciole {
  // A local symbolic link is previewed as its target: a ColumnPreviewKind::Link. A link the listing already knows leads
  // to a folder, a link on a location that is not a plain local path (trash, administrator, a remote or mounted
  // provider, an archive member) and an entry that is no link are not.
  bool previewsLinkTarget(const DirectoryEntry& entry);

  // The load for a ColumnPreviewKind::Link entry. It resolves the link once, on a worker, and starts the load the
  // target's own content type and name give, as if the target were selected, with the header's badge "Link" and the
  // target's path. The target's kind, loads, facts and zoom are the target's; nothing is read through the link.
  // Where the target is not a regular file, a folder, a missing or a looping link, the status is Still and the page's
  // own card stays; a sentence under the kind says why for the last two. The target is read by the same checked reads
  // as a file selected directly. Once the content has come, the target's path is compared with the stamp taken at
  // resolution; a difference replaces the content, already drawn by then, with a sentence. The stamp is of the path,
  // not of the file the reads opened. The load ends when the target's does.
  std::unique_ptr<ColumnPreviewLoad> startLinkLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
      std::function<void()> frameNeeded
  );
} // namespace luciole
