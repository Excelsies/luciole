#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace luciole {
  // The name, in words, of the kind of a picture the application reads itself or has ImageMagick read: "PAM picture"
  // for image/x-portable-arbitrarymap. None for any other type. fileTypeDescription uses it where the system has no
  // description of the type and would give "image/x-portable-arbitrarymap type".
  std::optional<std::string> pictureKindName(std::string_view mime);
} // namespace luciole
