#include "imaging/picture_readers.h"

namespace luciole {
  // "farbfeld", the width and the height as 32-bit numbers, then 16-bit red, green, blue and alpha per pixel, all
  // big endian.
  PictureResult readFarbfeld(PictureBytes bytes, std::uint64_t maxPixels) {
    constexpr std::string_view kName = "farbfeld";
    PictureCursor cursor(bytes);
    if (const auto magic = cursor.take(8);
        std::string_view(reinterpret_cast<const char*>(magic.data()), 8) != "farbfeld") {
      return std::unexpected(pictureDamaged(kName, "not a farbfeld picture"));
    }
    const std::uint64_t width = cursor.u32(), height = cursor.u32();
    if (const auto size = checkPictureSize(kName, width, height, maxPixels); !size) {
      return std::unexpected(size.error());
    }
    if (cursor.remaining() / 8 < width * height) {
      return std::unexpected(pictureDamaged(kName, "the picture ends early"));
    }
    auto image = blankPicture(width, height);
    for (auto& sample : image.pixels) {
      sample = static_cast<std::uint8_t>(cursor.u16() >> 8);
    }
    return image;
  }
} // namespace luciole
