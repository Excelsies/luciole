#pragma once

#include "render/core/image_decoder.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace luciole {
  // Decodes the picture with the application's own reader for `mime`, scaled to fit `target`. None for a type with no
  // reader of its own: the system loaders take it.
  std::optional<std::expected<LoadedImageFile, std::string>>
  decodeOwnPicture(std::span<const std::uint8_t> bytes, std::string_view mime, int target, std::uint64_t maxPixels);
} // namespace luciole
