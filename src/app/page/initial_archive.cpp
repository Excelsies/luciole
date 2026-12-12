#include "app/page/initial_archive.h"

#include "fs/archive_container.h"
#include "fs/archive_type.h"

bool luciole::startsInArchiveBrowser(
    const Location& location, bool browseArchives, const ArchiveContainerSet& openAsArchive
) {
  return browseArchives && (isSupportedArchive(location, "") || opensAsArchive(location, "", openAsArchive));
}

bool luciole::openStartPath(BrowserController& browser, const std::string& text, StartFileActions actions) {
  if (!isBrowsableArchive(Location::fromUri(text), "")) {
    return browser.openText(text);
  }
  return browser.openTypedText(text, [actions = std::move(actions)](const Location& file) {
    if (startsInArchiveBrowser(file, actions.browseArchives, actions.openAsArchive)) {
      actions.browse(file);
    } else {
      actions.reveal(file);
    }
  });
}
