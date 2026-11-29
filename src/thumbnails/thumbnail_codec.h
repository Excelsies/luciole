#pragma once

#include "render/core/image_decoder.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace luciole {
  // Freedesktop thumbnail cache PNG: RGBA pixels plus tEXt metadata.
  struct ThumbnailPng {
    LoadedImageFile image;
    std::map<std::string, std::string> text;
  };
  // What a PNG may be: the longer side asked for and the encoded size. The defaults are the shared thumbnail cache's.
  struct ThumbnailPngLimits {
    int maxSide = 1024;
    std::size_t maxBytes = 8U * 1024U * 1024U;
  };
  // `maxSide` is the side the PNG must fit in, within `limits`; a PNG past either is refused.
  std::expected<ThumbnailPng, std::string>
  readThumbnailPng(std::span<const std::uint8_t> bytes, int maxSide, const ThumbnailPngLimits& limits = {});
  std::expected<std::vector<std::uint8_t>, std::string> writeThumbnailPng(const ThumbnailPng& thumbnail);
} // namespace luciole
