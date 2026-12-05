#include "imaging/picture_readers.h"

#include <vector>

namespace luciole {
  namespace {
    constexpr std::string_view kName = "Sun raster";
    constexpr std::size_t kHeaderBytes = 32;
    constexpr std::uint32_t kMagic = 0x59A66A95;
    // The most bytes a group of three makes in the run-length coding: a marker, a count and a value make 256.
    constexpr std::uint64_t kLongestRun = 256;

    // The bytes of the rows from `cursor`, unpacked when they are run-length coded.
    std::vector<std::uint8_t> unpack(PictureCursor& cursor, std::uint64_t total) {
      if (total / kLongestRun * 3 > cursor.remaining()) {
        throw PictureTruncated();
      }
      std::vector<std::uint8_t> out;
      out.reserve(static_cast<std::size_t>(total));
      while (out.size() < total) { // every pass reads a byte
        const auto byte = cursor.u8();
        if (byte != 0x80) {
          out.push_back(byte);
          continue;
        }
        const auto count = cursor.u8();
        if (count == 0) {
          out.push_back(0x80);
          continue;
        }
        const auto value = cursor.u8();
        if (static_cast<std::uint64_t>(count) + 1 > total - out.size()) {
          throw PictureTruncated();
        }
        out.insert(out.end(), static_cast<std::size_t>(count) + 1, value);
      }
      return out;
    }
  } // namespace

  // A 32-byte header (magic, width, height, depth, length, type, color map type and length, all big endian), the color
  // map, then rows padded to 16 bits. Depth 1 is black and white (a set bit is black), 8 is gray or indexes into the
  // map, 24 and 32 are blue, green, red (red, green, blue for type 3) with an unused byte first in 32. Type 2 is run
  // length coded.
  PictureResult readSunRaster(PictureBytes bytes, std::uint64_t maxPixels) {
    PictureCursor cursor(bytes);
    if (cursor.u32() != kMagic) {
      return std::unexpected(pictureDamaged(kName, "not a Sun raster picture"));
    }
    const std::uint64_t width = cursor.u32(), height = cursor.u32();
    const auto depth = cursor.u32();
    cursor.skip(4); // the length of the pixels, which a file of an older version leaves 0
    const auto type = cursor.u32(), mapType = cursor.u32();
    const std::uint64_t mapLength = cursor.u32();
    const bool indexed = depth == 8 && mapType == 1;
    if ((depth != 1 && depth != 8 && depth != 24 && depth != 32)
        || type > 3
        || mapType > 2
        || (mapType != 0 && !indexed)
        || (indexed && (mapLength == 0 || mapLength % 3 != 0 || mapLength > 768))) {
      return std::unexpected(pictureDamaged(kName, "a pixel layout this reader does not read"));
    }
    if (const auto size = checkPictureSize(kName, width, height, maxPixels); !size) {
      return std::unexpected(size.error());
    }
    cursor.seek(kHeaderBytes);
    const auto map = cursor.take(static_cast<std::size_t>(mapLength));
    const std::uint64_t rowBytes = (width * depth + 15) / 16 * 2;
    const std::uint64_t total = rowBytes * height;
    std::vector<std::uint8_t> unpacked;
    PictureBytes rows;
    if (type == 2) {
      unpacked = unpack(cursor, total);
      rows = unpacked;
    } else {
      if (cursor.remaining() < total) {
        return std::unexpected(pictureDamaged(kName, "the picture ends early"));
      }
      rows = cursor.take(static_cast<std::size_t>(total));
    }
    const std::size_t entries = map.size() / 3;
    auto image = blankPicture(width, height);
    for (std::uint64_t y = 0; y < height; ++y) {
      const auto row = rows.subspan(static_cast<std::size_t>(y * rowBytes), static_cast<std::size_t>(rowBytes));
      for (std::uint64_t x = 0; x < width; ++x) {
        auto* out = &image.pixels[static_cast<std::size_t>((y * width + x) * 4)];
        out[3] = 255;
        if (depth == 1) {
          out[0] = out[1] = out[2] = (row[x / 8] >> (7 - x % 8) & 1) != 0 ? 0 : 255;
        } else if (depth == 8) {
          const auto index = row[x];
          if (indexed && index >= entries) {
            throw PictureTruncated();
          }
          for (std::size_t c = 0; c < 3; ++c) {
            out[c] = indexed ? map[c * entries + index] : index;
          }
        } else {
          const auto* pixel = &row[x * depth / 8 + (depth == 32 ? 1 : 0)];
          for (std::size_t c = 0; c < 3; ++c) {
            out[c] = type == 3 ? pixel[c] : pixel[2 - c];
          }
        }
      }
    }
    return image;
  }
} // namespace luciole
