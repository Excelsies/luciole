#include "imaging/picture_readers.h"

namespace luciole {
  namespace {
    constexpr std::string_view kName = "WBMP";
    constexpr std::size_t kLongestNumber = 4;

    // A number of 7 bits a byte, the high bit set on all but the last.
    std::uint64_t multiByte(PictureCursor& cursor) {
      std::uint64_t value = 0;
      for (std::size_t i = 0; i < kLongestNumber; ++i) {
        const auto byte = cursor.u8();
        value = (value << 7) | (byte & 0x7FU);
        if ((byte & 0x80U) == 0) {
          return value;
        }
      }
      throw PictureTruncated();
    }
  } // namespace

  // Type 0, a fixed header byte of 0, the width and the height as numbers of 7 bits a byte, then rows of one bit a
  // pixel from the left, each padded to whole bytes. A set bit is white.
  PictureResult readWbmp(PictureBytes bytes, std::uint64_t maxPixels) {
    PictureCursor cursor(bytes);
    const auto type = multiByte(cursor);
    const auto header = cursor.u8();
    if (type != 0 || header != 0) {
      return std::unexpected(pictureVariant(kName, "a kind of picture this reader does not read"));
    }
    const auto width = multiByte(cursor), height = multiByte(cursor);
    if (const auto size = checkPictureSize(kName, width, height, maxPixels); !size) {
      return std::unexpected(size.error());
    }
    const std::uint64_t rowBytes = (width + 7) / 8;
    if (cursor.remaining() / rowBytes < height) {
      return std::unexpected(pictureDamaged(kName, "the picture ends early"));
    }
    auto image = blankPicture(width, height);
    for (std::uint64_t y = 0; y < height; ++y) {
      const auto row = cursor.take(static_cast<std::size_t>(rowBytes));
      for (std::uint64_t x = 0; x < width; ++x) {
        auto* out = &image.pixels[static_cast<std::size_t>((y * width + x) * 4)];
        out[0] = out[1] = out[2] = (row[x / 8] >> (7 - x % 8) & 1) != 0 ? 255 : 0;
        out[3] = 255;
      }
    }
    return image;
  }
} // namespace luciole
