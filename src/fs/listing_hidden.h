#pragma once

#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unordered_set>

namespace luciole {
  inline constexpr std::string_view kLostFound = "lost+found";

  // The tests with which a folder's listing hides a name, for code that decides it from names alone. A name is hidden
  // by a leading dot or by the folder's .hidden file (`listed`, from readHiddenNames()), or as a mount root's
  // lost+found; the counts of the folder list, of the measure walk and of ancestor levels all follow these.
  bool hiddenByName(std::string_view name, const std::unordered_set<std::string>& listed);
  // Whether `name`, whose stat is `value`, is the lost+found of root's that the listing hides: a folder owned by root
  // in the folder open as `folder` (stat `info`) when that folder is the root of a mount, whose parent is on another
  // device.
  bool lostFoundHidden(int folder, const struct stat& info, std::string_view name, const struct stat& value);
} // namespace luciole
