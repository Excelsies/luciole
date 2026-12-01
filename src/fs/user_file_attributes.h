#pragma once

#include "fs/user_file_save.h"

#include <optional>

namespace luciole {
  // Makes the extended attributes of the file `to`, access control lists included, equal to those of `from`; the
  // refusal when one cannot be kept.
  std::optional<UserFileSaveResult> copyUserFileAttributes(int from, int to);
} // namespace luciole
