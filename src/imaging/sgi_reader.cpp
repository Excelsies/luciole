#include "imaging/picture_readers.h"

#include <vector>

namespace luciole {
  namespace {
    constexpr std::string_view kName = "SGI";
    constexpr std::size_t kHeaderBytes = 512;
    constexpr std::size_t kColorMapField = 104;

    struct Header {
      bool rle = false;
      std::uint8_t bytesPerChannel = 1;
      std::uint64_t width = 0, height = 0, channels = 0;
    };

    std::expected<Header, std::string> readHeader(PictureCursor& cursor) {
      Header header;
      if (cursor.u16() != 474) {
        return std::unexpected(pictureDamaged(kName, "not an SGI picture"));
      }
      const auto storage = cursor.u8();
      header.bytesPerChannel = cursor.u8();
      const auto dimension = cursor.u16();
      header.width = cursor.u16();
      header.height = cursor.u16();
      header.channels = cursor.u16();
      cursor.seek(kColorMapField);
      const auto colorMap = cursor.u32();
      if (storage > 1
          || (header.bytesPerChannel != 1 && header.bytesPerChannel != 2)
          || dimension < 1
          || dimension > 3) {
        return std::unexpected(pictureDamaged(kName, "the header is damaged"));
      }
      if (dimension < 3) {
        header.channels = 1;
      }
      if (dimension < 2) {
        header.height = 1;
      }
      if (colorMap != 0 || header.channels < 1 || header.channels > 4) {
        return std::unexpected(pictureDamaged(kName, "a pixel layout this reader does not read"));
      }
      header.rle = storage == 1;
      return header;
    }

    // One scanline of `width` samples from the `length` bytes at `start`: runs of a repeated value or of literals,
    // ended by a count of 0. With no `out`, the row is only checked.
    void unpackRow(
        PictureBytes bytes, std::uint32_t start, std::uint32_t length, const Header& header,
        std::vector<std::uint8_t>* out
    ) {
      if (static_cast<std::uint64_t>(start) + length > bytes.size()) {
        throw PictureTruncated();
      }
      PictureCursor row(bytes.subspan(start, length));
      const auto sample = [&] {
        return static_cast<std::uint8_t>(header.bytesPerChannel == 2 ? row.u16() >> 8 : row.u8());
      };
      std::size_t produced = 0;
      // Each pass reads a count, which ends the loop with the bytes.
      while (true) {
        const std::uint16_t count = header.bytesPerChannel == 2 ? row.u16() : row.u8();
        const std::size_t run = count & 0x7FU;
        if (run == 0) {
          break;
        }
        if (run > header.width - produced) {
          throw PictureTruncated();
        }
        if ((count & 0x80U) != 0) {
          for (std::size_t i = 0; i < run; ++i) {
            const auto value = sample();
            if (out != nullptr) {
              out->push_back(value);
            }
          }
        } else {
          const auto value = sample();
          if (out != nullptr) {
            out->insert(out->end(), run, value);
          }
        }
        produced += run;
      }
      if (produced != header.width) {
        throw PictureTruncated();
      }
    }
  } // namespace

  // A 512-byte header, then the channels one after the other, each from the bottom row up: samples of one or two bytes
  // as they are, or every row run-length coded with tables of where rows start and how long they are.
  PictureResult readSgi(PictureBytes bytes, std::uint64_t maxPixels) {
    if (bytes.size() < kHeaderBytes) {
      return std::unexpected(pictureDamaged(kName, "the header ends early"));
    }
    PictureCursor cursor(bytes);
    const auto header = readHeader(cursor);
    if (!header) {
      return std::unexpected(header.error());
    }
    if (const auto size = checkPictureSize(kName, header->width, header->height, maxPixels); !size) {
      return std::unexpected(size.error());
    }
    cursor.seek(kHeaderBytes);
    const std::uint64_t rows = header->height * header->channels;
    // The samples of every channel, rows bottom-up, one byte each.
    std::vector<std::uint8_t> planes;
    if (header->rle) {
      if (cursor.remaining() / 8 < rows) {
        return std::unexpected(pictureDamaged(kName, "the picture ends early"));
      }
      std::vector<std::uint32_t> starts(static_cast<std::size_t>(rows));
      std::vector<std::uint32_t> lengths(starts.size());
      for (auto& start : starts) {
        start = cursor.u32();
      }
      for (auto& length : lengths) {
        length = cursor.u32();
      }
      // Every row is read once without keeping it, so nothing of the picture's size is set aside for rows that end
      // early.
      for (std::size_t row = 0; row < starts.size(); ++row) {
        unpackRow(bytes, starts[row], lengths[row], *header, nullptr);
      }
      planes.reserve(static_cast<std::size_t>(rows * header->width));
      for (std::size_t row = 0; row < starts.size(); ++row) {
        unpackRow(bytes, starts[row], lengths[row], *header, &planes);
      }
    } else {
      if (cursor.remaining() / header->bytesPerChannel / header->channels < header->width * header->height) {
        return std::unexpected(pictureDamaged(kName, "the picture ends early"));
      }
      planes.reserve(static_cast<std::size_t>(rows * header->width));
      for (std::uint64_t i = 0; i < rows * header->width; ++i) {
        planes.push_back(static_cast<std::uint8_t>(header->bytesPerChannel == 2 ? cursor.u16() >> 8 : cursor.u8()));
      }
    }
    auto image = blankPicture(header->width, header->height);
    const auto channels = header->channels;
    for (std::uint64_t y = 0; y < header->height; ++y) {
      for (std::uint64_t x = 0; x < header->width; ++x) {
        auto* out = &image.pixels[static_cast<std::size_t>((y * header->width + x) * 4)];
        const auto at = [&](std::uint64_t channel) {
          return planes[static_cast<std::size_t>(
              (channel * header->height + (header->height - 1 - y)) * header->width + x
          )];
        };
        out[0] = at(0);
        out[1] = channels >= 3 ? at(1) : out[0];
        out[2] = channels >= 3 ? at(2) : out[0];
        out[3] = channels == 2 ? at(1) : (channels == 4 ? at(3) : 255);
      }
    }
    return image;
  }
} // namespace luciole
