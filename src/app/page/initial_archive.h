#pragma once

#include "browser/browser_controller.h"
#include "config/settings.h"
#include "fs/location.h"

#include <functional>

namespace luciole {
  // The rules for a file handed to Luciole at start, from the launch settings. Content checking follows
  // `launchCheckContents`. With `launchShowInFolder` on, a regular file opens its folder and then browses, when
  // `browseArchives` is on and its type opens as an archive (`openAsArchive` for archive-like types), or goes to
  // `reveal`; off, any archive found browses and any other file opens as given.
  LaunchRules launchRules(const BrowserSettings& settings, std::function<void(const Location&)> reveal);
} // namespace luciole
