#pragma once

#include "imaging/image_failure.h"
#include "imaging/image_limits.h"
#include "render/core/image_decoder.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// What the readers of the application's own picture formats share: a bounds-checked cursor, the size checks and the
// failure messages.
namespace luciole {
  using PictureBytes = std::span<const std::uint8_t>;
  using PictureResult = std::expected<DecodedRasterImage, std::string>;

  // Thrown by the cursor on a read past the end of the bytes; the dispatcher says the picture is damaged.
  struct PictureTruncated : std::runtime_error {
    PictureTruncated() : std::runtime_error("the picture ends early") {}
  };

  // Reads numbers of either byte order from bytes it does not trust. A read past the end throws PictureTruncated.
  class PictureCursor {
  public:
    explicit PictureCursor(PictureBytes data, bool bigEndian = true) : m_data(data), m_big(bigEndian) {}

    std::size_t position() const noexcept { return m_position; }
    std::size_t remaining() const noexcept { return m_data.size() - m_position; }
    void setBigEndian(bool big) noexcept { m_big = big; }
    void seek(std::size_t position) {
      if (position > m_data.size()) {
        throw PictureTruncated();
      }
      m_position = position;
    }
    void skip(std::size_t count) {
      if (count > remaining()) {
        throw PictureTruncated();
      }
      m_position += count;
    }
    PictureBytes take(std::size_t count) {
      if (count > remaining()) {
        throw PictureTruncated();
      }
      const auto part = m_data.subspan(m_position, count);
      m_position += count;
      return part;
    }
    std::uint8_t u8() { return take(1)[0]; }
    std::uint16_t u16() {
      const auto part = take(2);
      return static_cast<std::uint16_t>(m_big ? (part[0] << 8) | part[1] : (part[1] << 8) | part[0]);
    }
    std::uint32_t u32() {
      const auto part = take(4);
      std::uint32_t value = 0;
      for (std::size_t i = 0; i < 4; ++i) {
        value = (value << 8) | part[m_big ? i : 3 - i];
      }
      return value;
    }
    float f32() { return std::bit_cast<float>(u32()); }

  private:
    PictureBytes m_data;
    std::size_t m_position = 0;
    bool m_big;
  };

  // The most pixels an own reader allocates: the caller's budget, and never more than a PNG may hold.
  inline std::uint64_t pictureBudget(std::uint64_t maxPixels) { return std::min(maxPixels, kMaxImagePixelBudget); }

  inline std::string pictureDamaged(std::string_view format, std::string_view what) {
    return std::string(format) + ": " + std::string(what);
  }

  // The picture is of a kind this reader does not read; the sentence says it is damaged or a variant.
  inline std::string pictureVariant(std::string_view format, std::string_view what) {
    return pictureDamaged(format, what);
  }

  // Checks the size a header states before anything is allocated for it.
  inline std::expected<void, std::string>
  checkPictureSize(std::string_view format, std::uint64_t width, std::uint64_t height, std::uint64_t maxPixels) {
    if (width == 0 || height == 0 || width > 0xFFFFFFFFULL || height > 0xFFFFFFFFULL) {
      return std::unexpected(pictureDamaged(format, "the picture has no size"));
    }
    // Each side is below 2^32, so the product cannot wrap.
    if (width * height > pictureBudget(maxPixels)) {
      return std::unexpected(
          imageFailureMessage(ImageFailure::TooLarge, "the picture has more pixels than are decoded")
      );
    }
    return {};
  }

  // A transparent black picture of the checked size.
  inline DecodedRasterImage blankPicture(std::uint64_t width, std::uint64_t height) {
    return {
        .pixels = std::vector<std::uint8_t>(static_cast<std::size_t>(width * height * 4)),
        .width = static_cast<int>(width),
        .height = static_cast<int>(height)
    };
  }

  // `value` of 0..maximum as 0..255, rounded.
  inline std::uint8_t scaleSample(std::uint32_t value, std::uint32_t maximum) {
    if (maximum == 0) {
      throw std::invalid_argument("a sample scale needs a maximum above 0");
    }
    return static_cast<std::uint8_t>(
        std::min<std::uint64_t>(255, (static_cast<std::uint64_t>(value) * 255 + maximum / 2) / maximum)
    );
  }

  // The decimal number at the start of `text` that spans all of it, or none; at most ten digits.
  inline std::optional<std::uint64_t> pictureNumber(std::string_view text) {
    if (text.empty() || text.size() > 10) {
      return std::nullopt;
    }
    std::uint64_t value = 0;
    for (const char c : text) {
      if (c < '0' || c > '9') {
        return std::nullopt;
      }
      value = value * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return value;
  }
} // namespace luciole
