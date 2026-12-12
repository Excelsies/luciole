#pragma once

#include "browser/browser_controller.h"
#include "fs/archive_container_types.h"
#include "fs/location.h"

#include <functional>
#include <string>

namespace luciole {
  // Whether a location handed over at start opens in the archive browser: a file named like a real archive, or an
  // archive-like file (.jar, .epub, the other container types) whose type `openAsArchive` lists. Only while
  // `browseArchives` is on; off, nothing opens there, as in every other way of opening a file. The name decides, so a
  // folder is never read.
  bool startsInArchiveBrowser(const Location& location, bool browseArchives, const ArchiveContainerSet& openAsArchive);

  struct StartFileActions {
    bool browseArchives = true;
    ArchiveContainerSet openAsArchive;
    std::function<void(const Location&)> browse; // a file that starts in the archive browser
    std::function<void(const Location&)> reveal; // any other file, once its folder is open
  };

  // Opens the path handed over at start. A path named like an archive or an archive container, whatever the settings,
  // takes the typed-path route: when it is a file, its folder opens and the file goes to `actions.browse` or
  // `actions.reveal`; a folder with such a name opens as a folder. Any other path opens at once, as a folder, so a
  // folder never waits for a background check. False when the text names no location.
  bool openStartPath(BrowserController& browser, const std::string& text, StartFileActions actions);
} // namespace luciole
