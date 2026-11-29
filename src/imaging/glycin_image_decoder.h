#pragma once

#include "render/core/image_decoder.h"

#include <cstdint>
#include <expected>
#include <span>
#include <string>

namespace luciole {
  // Decodes the picture in `bytes` with the glycin loaders, whichever of them names its format, scaled to fit
  // `target`. This reads the formats GdkPixbuf lists no loader for, or lists under another type, such as DDS,
  // Radiance, JPEG 2000 and XBM. A picture of more than `maxPixels` pixels is refused before its pixels are read. The
  // error begins as imageFailureMessage says: unsupported when no loader names the format, too large past the
  // budget, else the loader's first line.
  std::expected<LoadedImageFile, std::string>
  decodeGlycinImage(std::span<const std::uint8_t> bytes, int target, std::uint64_t maxPixels);
} // namespace luciole
