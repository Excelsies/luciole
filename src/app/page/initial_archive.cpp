#include "app/page/initial_archive.h"

#include "fs/archive_container.h"

#include <utility>

luciole::LaunchRules
luciole::launchRules(const BrowserSettings& settings, std::function<void(const Location&)> reveal) {
  LaunchRules rules;
  rules.checkContents = settings.launchCheckContents;
  if (settings.launchShowInFolder) {
    rules.decide = [browse = settings.browseArchives,
                    openAsArchive = settings.openAsArchive](const Location& file, std::string_view contentType) {
      return browse && opensAsArchive(file, contentType, openAsArchive) ? LaunchAction::Browse : LaunchAction::Reveal;
    };
    rules.reveal = std::move(reveal);
  }
  return rules;
}
