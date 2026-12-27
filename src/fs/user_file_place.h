#pragma once

#include "fs/location.h"

#include <expected>
#include <filesystem>
#include <string>
#include <system_error>

namespace luciole {
  // A name the user opened a file by, and the file it led to then: a save goes to that one or nowhere.
  struct UserFilePlace {
    Location location;
    std::filesystem::path place; // from placeOf(); when it is not known, no save goes ahead
  };

  // The path of the file that a name leads to, without links in it. A link to a file that is not there leads to where
  // that would be, and a name that nothing has leads to itself.
  std::expected<std::filesystem::path, std::error_code> placeOf(const std::filesystem::path& path);

  // Why nothing was saved under a name that leads there now, and led to another file when it was opened.
  std::string leadsElsewhere(const std::filesystem::path& place);
} // namespace luciole
