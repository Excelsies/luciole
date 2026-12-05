#include "imaging/picture_readers.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace luciole {
  namespace {
    constexpr std::string_view kName = "PFM";
    constexpr std::size_t kLongestWord = 32;

    // Tokens of the header, each ended by one space or line feed.
    class Words {
    public:
      explicit Words(PictureBytes bytes) : m_bytes(bytes) {}
      std::optional<std::string_view> next() {
        const auto start = m_position;
        const auto limit = std::min(m_bytes.size(), start + kLongestWord + 1);
        while (m_position < limit && m_bytes[m_position] != ' ' && m_bytes[m_position] != '\n') {
          ++m_position;
        }
        if (m_position >= limit || m_position == start) {
          return std::nullopt;
        }
        const std::string_view word(reinterpret_cast<const char*>(m_bytes.data()) + start, m_position - start);
        ++m_position;
        return word;
      }
      std::size_t position() const { return m_position; }

    private:
      PictureBytes m_bytes;
      std::size_t m_position = 0;
    };

    // A scene-linear value clamped to 0..1 through the sRGB transfer function, as 0..255.
    std::uint8_t display(float value) {
      if (!(value > 0.0F)) { // also a NaN
        return 0;
      }
      const double linear = std::min(value, 1.0F);
      const double encoded = linear <= 0.0031308 ? 12.92 * linear : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
      return static_cast<std::uint8_t>(encoded * 255.0 + 0.5);
    }
  } // namespace

  // "PF" (color) or "Pf" (gray), the width and height, and a scale whose sign gives the byte order (negative: little
  // endian), then 32-bit floats from the bottom row up. Values are shown clamped to 0..1 and through the sRGB transfer
  // function.
  PictureResult readPfm(PictureBytes bytes, std::uint64_t maxPixels) {
    Words words(bytes);
    const auto magic = words.next();
    const auto width = words.next(), height = words.next(), scale = words.next();
    if (!magic || (*magic != "PF" && *magic != "Pf") || !width || !height || !scale) {
      return std::unexpected(pictureDamaged(kName, "the header is incomplete"));
    }
    const auto columns = pictureNumber(*width), rows = pictureNumber(*height);
    double factor = 0;
    const auto parsed = std::from_chars(scale->data(), scale->data() + scale->size(), factor);
    if (!columns
        || !rows
        || parsed.ec != std::errc{}
        || parsed.ptr != scale->data() + scale->size()
        || !std::isfinite(factor)
        || factor == 0) {
      return std::unexpected(pictureDamaged(kName, "the header is damaged"));
    }
    if (const auto size = checkPictureSize(kName, *columns, *rows, maxPixels); !size) {
      return std::unexpected(size.error());
    }
    const std::size_t channels = *magic == "PF" ? 3 : 1;
    PictureCursor cursor(bytes, factor > 0);
    cursor.seek(words.position());
    if (cursor.remaining() / (channels * 4) < *columns * *rows) {
      return std::unexpected(pictureDamaged(kName, "the picture ends early"));
    }
    auto image = blankPicture(*columns, *rows);
    for (std::uint64_t row = *rows; row > 0; --row) {
      for (std::uint64_t column = 0; column < *columns; ++column) {
        const auto at = static_cast<std::size_t>(((row - 1) * *columns + column) * 4);
        for (std::size_t c = 0; c < channels; ++c) {
          image.pixels[at + c] = display(cursor.f32());
        }
        if (channels == 1) {
          image.pixels[at + 1] = image.pixels[at + 2] = image.pixels[at];
        }
        image.pixels[at + 3] = 255;
      }
    }
    return image;
  }
} // namespace luciole
