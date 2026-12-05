#include "imaging/picture_readers.h"

#include <array>
#include <vector>

namespace luciole {
  namespace {
    constexpr std::string_view kName = "PCX";
    constexpr std::size_t kHeaderBytes = 128;
    constexpr std::size_t kPaletteBytes = 768;
    // The longest run a pair of bytes makes.
    constexpr std::size_t kLongestRun = 63;
    // The most bytes a line may hold beyond what its pixels need.
    constexpr std::uint64_t kMostLinePadding = 3;

    struct Header {
      std::uint8_t version = 0;
      std::uint8_t bits = 0;
      std::uint8_t planes = 0;
      std::uint64_t width = 0, height = 0;
      std::uint64_t perLine = 0;
      std::array<std::array<std::uint8_t, 3>, 16> colors{};
    };

    std::expected<Header, std::string> readHeader(PictureBytes bytes) {
      PictureCursor cursor(bytes, false);
      Header header;
      if (cursor.u8() != 10) {
        return std::unexpected(pictureDamaged(kName, "not a PCX picture"));
      }
      header.version = cursor.u8();
      const auto encoding = cursor.u8();
      header.bits = cursor.u8();
      const std::uint32_t xmin = cursor.u16(), ymin = cursor.u16(), xmax = cursor.u16(), ymax = cursor.u16();
      cursor.seek(16);
      for (auto& color : header.colors) {
        for (auto& channel : color) {
          channel = cursor.u8();
        }
      }
      cursor.seek(65);
      header.planes = cursor.u8();
      header.perLine = cursor.u16();
      if (encoding != 1 || xmax < xmin || ymax < ymin) {
        return std::unexpected(pictureDamaged(kName, "the header is damaged"));
      }
      header.width = xmax - xmin + 1ULL;
      header.height = ymax - ymin + 1ULL;
      const bool known = (header.bits == 8 && (header.planes == 1 || header.planes == 3 || header.planes == 4))
          || (header.bits == 1 && header.planes >= 1 && header.planes <= 4)
          || (header.bits == 4 && header.planes == 1);
      if (!known) {
        return std::unexpected(pictureDamaged(kName, "a pixel layout this reader does not read"));
      }
      const std::uint64_t leastLine = (header.width * header.bits + 7) / 8;
      if (header.perLine < leastLine) {
        return std::unexpected(pictureDamaged(kName, "the lines are too short for the width"));
      }
      // Encoders pad a line to a multiple of 2 or 4 bytes; a longer one would let the lines outgrow the picture.
      if (header.perLine > leastLine + kMostLinePadding) {
        return std::unexpected(pictureDamaged(kName, "the lines are far longer than the width"));
      }
      return header;
    }

    // `total` bytes of run-length coded scanlines from the cursor.
    std::expected<std::vector<std::uint8_t>, std::string>
    unpack(PictureCursor& cursor, std::uint64_t total, std::size_t keep) {
      if (cursor.remaining() < keep || total / kLongestRun > cursor.remaining() - keep) {
        return std::unexpected(pictureDamaged(kName, "the picture ends early"));
      }
      std::vector<std::uint8_t> out;
      out.reserve(static_cast<std::size_t>(total));
      // Every pass reads a byte, so the loop ends with the bytes.
      while (out.size() < total) {
        if (cursor.remaining() <= keep) {
          return std::unexpected(pictureDamaged(kName, "the picture ends early"));
        }
        const auto byte = cursor.u8();
        std::size_t run = 1;
        auto value = byte;
        if ((byte & 0xC0) == 0xC0) {
          if (cursor.remaining() <= keep) {
            return std::unexpected(pictureDamaged(kName, "the picture ends early"));
          }
          run = byte & 0x3FU;
          value = cursor.u8();
        }
        if (run > total - out.size()) {
          return std::unexpected(pictureDamaged(kName, "a run goes past the end of the picture"));
        }
        out.insert(out.end(), run, value);
      }
      return out;
    }
  } // namespace

  // A 128-byte header, then run-length coded scanlines of `planes` lines of `perLine` bytes. 8 bits and one plane are
  // indexes into the 256 colors the file ends with (after a 0x0C byte) or, in versions before 5, gray; three and four
  // planes are red, green, blue and alpha; one bit a pixel is black and white; four bits, and one bit in several
  // planes, index the 16 colors of the header.
  PictureResult readPcx(PictureBytes bytes, std::uint64_t maxPixels) {
    if (bytes.size() < kHeaderBytes) {
      return std::unexpected(pictureDamaged(kName, "the header ends early"));
    }
    const auto header = readHeader(bytes);
    if (!header) {
      return std::unexpected(header.error());
    }
    if (const auto size = checkPictureSize(kName, header->width, header->height, maxPixels); !size) {
      return std::unexpected(size.error());
    }
    const bool palette256 = header->bits == 8 && header->planes == 1 && header->version >= 5;
    if (palette256
        && (bytes.size() < kHeaderBytes + kPaletteBytes + 1 || bytes[bytes.size() - kPaletteBytes - 1] != 0x0C)) {
      return std::unexpected(pictureDamaged(kName, "the 256 colors are missing"));
    }
    PictureCursor cursor(bytes);
    cursor.seek(kHeaderBytes);
    const auto rows =
        unpack(cursor, header->perLine * header->planes * header->height, palette256 ? kPaletteBytes + 1 : 0);
    if (!rows) {
      return std::unexpected(rows.error());
    }
    auto image = blankPicture(header->width, header->height);
    const auto at = [&](std::uint64_t y, std::uint64_t plane) {
      return (y * header->planes + plane) * header->perLine;
    };
    for (std::uint64_t y = 0; y < header->height; ++y) {
      for (std::uint64_t x = 0; x < header->width; ++x) {
        auto* out = &image.pixels[static_cast<std::size_t>((y * header->width + x) * 4)];
        out[3] = 255;
        if (header->bits == 8 && header->planes >= 3) {
          for (std::size_t c = 0; c < header->planes; ++c) {
            out[c] = (*rows)[static_cast<std::size_t>(at(y, c) + x)];
          }
        } else if (header->bits == 8) {
          const auto index = (*rows)[static_cast<std::size_t>(at(y, 0) + x)];
          for (std::size_t c = 0; c < 3; ++c) {
            out[c] = palette256 ? bytes[bytes.size() - kPaletteBytes + index * 3ULL + c] : index;
          }
        } else if (header->bits == 4) {
          const auto packed = (*rows)[static_cast<std::size_t>(at(y, 0) + x / 2)];
          const auto index = x % 2 == 0 ? packed >> 4 : packed & 0xF;
          std::ranges::copy(header->colors[index], out);
        } else if (header->planes == 1) { // black and white
          const auto bit = ((*rows)[static_cast<std::size_t>(at(y, 0) + x / 8)] >> (7 - x % 8)) & 1;
          out[0] = out[1] = out[2] = bit ? 255 : 0;
        } else {
          unsigned index = 0;
          for (std::size_t plane = 0; plane < header->planes; ++plane) {
            index |= (((*rows)[static_cast<std::size_t>(at(y, plane) + x / 8)] >> (7 - x % 8)) & 1U) << plane;
          }
          std::ranges::copy(header->colors[index], out);
        }
      }
    }
    return image;
  }
} // namespace luciole
