#include "app/page/initial_archive.h"

#include "fs/archive_container.h"
#include "fs/archive_type.h"

bool luciole::startsInArchiveBrowser(
    const Location& location, bool browseArchives, const ArchiveContainerSet& openAsArchive
) {
  return browseArchives && (isSupportedArchive(location, "") || opensAsArchive(location, "", openAsArchive));
}
