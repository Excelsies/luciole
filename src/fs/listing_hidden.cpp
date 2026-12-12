#include "fs/listing_hidden.h"

#include <fcntl.h>

bool luciole::hiddenByName(std::string_view name, const std::unordered_set<std::string>& listed) {
  return name.starts_with('.') || (!listed.empty() && listed.contains(std::string(name)));
}

bool luciole::lostFoundHidden(int folder, const struct stat& info, std::string_view name, const struct stat& value) {
  if (name != kLostFound || !S_ISDIR(value.st_mode) || value.st_uid != 0 || value.st_gid != 0) {
    return false;
  }
  struct stat parent{};
  return ::fstatat(folder, "..", &parent, 0) == 0 && parent.st_dev != info.st_dev;
}
