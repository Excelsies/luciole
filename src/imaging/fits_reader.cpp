#include "imaging/picture_readers.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>

namespace luciole {
  namespace {
    constexpr std::string_view kName = "FITS";
    constexpr std::size_t kBlockBytes = 2880;
    constexpr std::size_t kCardBytes = 80;
    // A header longer than this is not one of a picture.
    constexpr std::size_t kMostBlocks = 64;

    struct Header {
      bool simple = false;
      std::optional<long long> bitpix, axes, width, height, planes;
      double scale = 1.0, zero = 0.0;
      std::size_t dataStart = 0;
    };

    std::string_view trimmed(std::string_view text) {
      while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
      }
      while (!text.empty() && text.back() == ' ') {
        text.remove_suffix(1);
      }
      return text;
    }

    // The first word of a card's value, cut at the comment.
    std::string_view valueWord(std::string_view card) {
      auto value = trimmed(card.substr(10));
      value = value.substr(0, std::min(value.find('/'), value.size()));
      return trimmed(value);
    }

    // The number without a leading plus sign, which std::from_chars does not take.
    std::string_view unsignedWord(std::string_view word) { return word.starts_with('+') ? word.substr(1) : word; }

    std::optional<long long> integer(std::string_view word) {
      word = unsignedWord(word);
      long long value = 0;
      const auto parsed = std::from_chars(word.data(), word.data() + word.size(), value);
      return parsed.ec == std::errc{} && parsed.ptr == word.data() + word.size() ? std::optional(value) : std::nullopt;
    }

    std::optional<double> real(std::string_view word) {
      std::string text(unsignedWord(word));
      std::ranges::replace(text, 'D', 'E');
      double value = 0;
      const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
      return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && std::isfinite(value)
          ? std::optional(value)
          : std::nullopt;
    }

    // The cards up to END, in at most kMostBlocks blocks.
    std::expected<Header, std::string> readHeader(PictureBytes bytes) {
      Header header;
      PictureCursor cursor(bytes);
      for (std::size_t block = 0; block < kMostBlocks; ++block) {
        const auto cards = cursor.take(kBlockBytes);
        for (std::size_t at = 0; at < kBlockBytes; at += kCardBytes) {
          const std::string_view card(reinterpret_cast<const char*>(cards.data()) + at, kCardBytes);
          const auto keyword = trimmed(card.substr(0, 8));
          if (block == 0 && at == 0) {
            header.simple = keyword == "SIMPLE" && valueWord(card) == "T";
          }
          if (keyword == "END") {
            header.dataStart = (block + 1) * kBlockBytes;
            return header;
          }
          if (card.substr(8, 2) != "= ") {
            continue;
          }
          const auto word = valueWord(card);
          if (keyword == "BITPIX") {
            header.bitpix = integer(word);
          } else if (keyword == "NAXIS") {
            header.axes = integer(word);
          } else if (keyword == "NAXIS1") {
            header.width = integer(word);
          } else if (keyword == "NAXIS2") {
            header.height = integer(word);
          } else if (keyword == "NAXIS3") {
            header.planes = integer(word);
          } else if (keyword == "BSCALE") {
            header.scale = real(word).value_or(0.0);
          } else if (keyword == "BZERO") {
            header.zero = real(word).value_or(std::numeric_limits<double>::quiet_NaN());
          }
        }
      }
      return std::unexpected(pictureDamaged(kName, "the header does not end"));
    }

    // `value` between `lowest` and `highest` as 0..255. Both are halved first, so a range that spans most of the
    // doubles does not overflow.
    std::uint8_t stretched(double value, double lowest, double highest) {
      const double range = highest / 2 - lowest / 2;
      if (!(range > 0.0)) { // the two are so close that halving makes them one
        return 0;
      }
      const double part = (value / 2 - lowest / 2) / range;
      return static_cast<std::uint8_t>(std::clamp(part, 0.0, 1.0) * 255.0 + 0.5);
    }

    // The next sample of the data as a number.
    double nextSample(PictureCursor& cursor, long long bitpix) {
      switch (bitpix) {
      case 8:
        return cursor.u8();
      case 16:
        return static_cast<std::int16_t>(cursor.u16());
      case 32:
        return static_cast<std::int32_t>(cursor.u32());
      case -32:
        return cursor.f32();
      default: {
        const std::uint64_t high = cursor.u32();
        return std::bit_cast<double>(high << 32 | cursor.u32());
      }
      }
    }
  } // namespace

  // 2880-byte blocks of 80-character cards up to END, then the first image: one to eight bytes a sample, big endian,
  // whole numbers of 8, 16 or 32 bits or floating point of 32 or 64, from the bottom row up. A sample is scaled by
  // BSCALE and BZERO, and the picture is stretched from its smallest to its largest value; values that are not numbers
  // are black.
  PictureResult readFits(PictureBytes bytes, std::uint64_t maxPixels) {
    const auto header = readHeader(bytes);
    if (!header) {
      return std::unexpected(header.error());
    }
    // NAXIS 0: the first part holds no data array, only the extensions that follow (tables, as a catalog's); this
    // reader shows the first part.
    if (header->simple && header->axes == 0) {
      return std::unexpected(
          imageFailureMessage(ImageFailure::NoPicture, std::string(kName) + ": the first part holds no image")
      );
    }
    const auto bitpix = header->bitpix.value_or(0);
    const bool twoDimensional = header->axes == 2 || (header->axes == 3 && header->planes == 1);
    if (!header->simple
        || !twoDimensional
        || (bitpix != 8 && bitpix != 16 && bitpix != 32 && bitpix != -32 && bitpix != -64)
        || !header->width
        || !header->height
        || header->scale == 0.0
        || std::isnan(header->zero)) {
      return std::unexpected(pictureDamaged(kName, "no picture this reader reads"));
    }
    if (*header->width < 0 || *header->height < 0) {
      return std::unexpected(pictureDamaged(kName, "the picture has no size"));
    }
    const auto width = static_cast<std::uint64_t>(*header->width), height = static_cast<std::uint64_t>(*header->height);
    if (const auto size = checkPictureSize(kName, width, height, maxPixels); !size) {
      return std::unexpected(size.error());
    }
    PictureCursor cursor(bytes);
    cursor.seek(header->dataStart);
    if (cursor.remaining() / static_cast<std::size_t>(std::abs(bitpix) / 8) < width * height) {
      return std::unexpected(pictureDamaged(kName, "the picture ends early"));
    }
    const auto physical = [&](double raw) { return header->zero + header->scale * raw; };
    double lowest = std::numeric_limits<double>::infinity(), highest = -lowest;
    for (std::uint64_t i = 0; i < width * height; ++i) {
      if (const auto value = physical(nextSample(cursor, bitpix)); std::isfinite(value)) {
        lowest = std::min(lowest, value);
        highest = std::max(highest, value);
      }
    }
    cursor.seek(header->dataStart);
    auto picture = blankPicture(width, height);
    for (std::uint64_t row = height; row > 0; --row) {
      for (std::uint64_t x = 0; x < width; ++x) {
        const auto value = physical(nextSample(cursor, bitpix));
        const auto shade =
            std::isfinite(value) && highest > lowest ? stretched(value, lowest, highest) : std::uint8_t{0};
        auto* out = &picture.pixels[static_cast<std::size_t>(((row - 1) * width + x) * 4)];
        out[0] = out[1] = out[2] = shade;
        out[3] = 255;
      }
    }
    return picture;
  }
} // namespace luciole
