#pragma once

#include "fs/archive_container_types.h"
#include "fs/location.h"

namespace luciole {
  // Whether a location handed over at start opens in the archive browser: a file named like a real archive, or an
  // archive-like file (.jar, .epub, the other container types) whose type `openAsArchive` lists. Only while
  // `browseArchives` is on; off, nothing opens there, as in every other way of opening a file. The name decides, so a
  // folder is never read.
  bool startsInArchiveBrowser(const Location& location, bool browseArchives, const ArchiveContainerSet& openAsArchive);
} // namespace luciole
