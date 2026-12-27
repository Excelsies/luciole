#pragma once

#include "fs/posix_fd.h"

#include <expected>
#include <string>

namespace luciole {
  // Opens what has this name below the folder, unless a part of the name is a link or leads out of the folder. The
  // flags are those of openat(). The error is the system's number.
  std::expected<Fd, int> openBelow(int folder, const std::string& name, int flags);
  // Whether that error says that nothing of the kind asked for is there: no such name, or a link or another kind of
  // file in its place.
  bool saysNotThere(int error);
} // namespace luciole
