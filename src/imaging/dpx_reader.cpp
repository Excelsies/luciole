#include "imaging/picture_readers.h"

#include <algorithm>
#include <array>

namespace luciole {
  namespace {
    constexpr std::string_view kName = "DPX";
    constexpr std::size_t kHeaderBytes = 820;
    constexpr std::uint32_t kBigEndian = 0x53445058;    // "SDPX"
    constexpr std::uint32_t kLittleEndian = 0x58504453; // "XPDS"
    constexpr std::uint8_t kLuma = 6, kRgb = 50, kRgba = 51;

    // Where the three 10-bit samples of a 32-bit word sit: method A leaves the two low bits spare, method B the two
    // high ones.
    unsigned tenBitShift(std::uint16_t packing, std::size_t position) {
      return (packing == 1 ? 22U : 20U) - 10U * static_cast<unsigned>(position);
    }
  } // namespace

  // A file header and an image header of numbers in the byte order the magic number says, one image element of luma,
  // RGB or RGBA with 8, 10 or 16 bits a sample and no compression, at the offset the element states. Rows start on
  // 32-bit boundaries and end with the padding the element states. 10-bit samples are packed three to a 32-bit word.
  PictureResult readDpx(PictureBytes bytes, std::uint64_t maxPixels) {
    if (bytes.size() < kHeaderBytes) {
      return std::unexpected(pictureDamaged(kName, "the header ends early"));
    }
    PictureCursor cursor(bytes);
    const auto magic = cursor.u32();
    if (magic != kBigEndian && magic != kLittleEndian) {
      return std::unexpected(pictureDamaged(kName, "not a DPX picture"));
    }
    cursor.setBigEndian(magic == kBigEndian);
    cursor.seek(770);
    const auto elements = cursor.u16();
    const std::uint64_t width = cursor.u32(), height = cursor.u32();
    cursor.seek(800);
    const auto descriptor = cursor.u8();
    cursor.skip(2);
    const auto depth = cursor.u8();
    const auto packing = cursor.u16(), encoding = cursor.u16();
    const std::uint64_t offset = cursor.u32(), padding = cursor.u32();
    const bool ten = depth == 10 && (packing == 1 || packing == 2);
    const std::size_t channels = descriptor == kRgba ? 4 : (descriptor == kRgb ? 3 : 1);
    if (elements != 1
        || encoding != 0
        || (descriptor != kLuma && descriptor != kRgb && descriptor != kRgba)
        || (depth != 8 && depth != 16 && !ten)) {
      return std::unexpected(pictureVariant(kName, "a kind of picture this reader does not read"));
    }
    if (const auto size = checkPictureSize(kName, width, height, maxPixels); !size) {
      return std::unexpected(size.error());
    }
    // A row starts on a 32-bit boundary.
    const std::uint64_t natural = ten ? (width * channels + 2) / 3 * 4 : width * channels * (depth / 8U);
    const std::uint64_t rowBytes = (natural + 3) / 4 * 4;
    const std::uint64_t stride = rowBytes + padding;
    if (offset < kHeaderBytes
        || offset > bytes.size()
        || (bytes.size() - offset) / stride < height - 1
        || (bytes.size() - offset) < (height - 1) * stride + rowBytes) {
      return std::unexpected(pictureDamaged(kName, "the picture ends early"));
    }
    auto image = blankPicture(width, height);
    for (std::uint64_t y = 0; y < height; ++y) {
      cursor.seek(static_cast<std::size_t>(offset + y * stride));
      PictureCursor row(cursor.take(static_cast<std::size_t>(rowBytes)), magic == kBigEndian);
      std::uint32_t word = 0;
      for (std::uint64_t x = 0; x < width; ++x) {
        auto* out = &image.pixels[static_cast<std::size_t>((y * width + x) * 4)];
        std::array<std::uint8_t, 4> pixel{0, 0, 0, 255};
        for (std::size_t c = 0; c < channels; ++c) {
          if (ten) {
            const auto sample = (x * channels + c) % 3;
            if (sample == 0) {
              word = row.u32();
            }
            pixel[c] = static_cast<std::uint8_t>((word >> tenBitShift(packing, sample) & 0x3FFU) >> 2);
          } else {
            pixel[c] = depth == 8 ? row.u8() : static_cast<std::uint8_t>(row.u16() >> 8);
          }
        }
        if (channels == 1) {
          pixel = {pixel[0], pixel[0], pixel[0], 255};
        }
        std::ranges::copy(pixel, out);
      }
    }
    return image;
  }
} // namespace luciole
