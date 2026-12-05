#pragma once

#include "imaging/image_failure.h"
#include "imaging/raster_decoder.h"
#include "test_check.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Pictures built by the tests, and the checks every reader of the application's own formats shares.
namespace luciole::test::own {
  using Bytes = std::vector<std::uint8_t>;
  using Pixel = std::array<std::uint8_t, 4>;

  inline constexpr std::uint64_t kBudget = 1'000'000;

  inline void put(Bytes& out, std::string_view text) { out.insert(out.end(), text.begin(), text.end()); }
  inline void be16(Bytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value));
  }
  inline void be32(Bytes& out, std::uint32_t value) {
    be16(out, value >> 16);
    be16(out, value & 0xFFFFU);
  }
  inline void le16(Bytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
  }
  inline void le32(Bytes& out, std::uint32_t value) {
    le16(out, value & 0xFFFFU);
    le16(out, value >> 16);
  }

  // Decodes at a side large enough to keep the picture's own size.
  inline std::expected<LoadedImageFile, std::string> decode(const Bytes& bytes, std::string_view type) {
    return luciole::decodeRasterImage(bytes, 64, kBudget, nullptr, type, true);
  }

  // The picture decodes to exactly `expected`, row by row from the top.
  inline void
  expectPixels(const Bytes& bytes, std::string_view type, int width, int height, std::span<const Pixel> expected) {
    const auto image = decode(bytes, type);
    if (!image) {
      std::println(stderr, "{}: {}", type, image.error());
    }
    TEST_CHECK(image.has_value());
    TEST_CHECK(image->width == width && image->height == height);
    TEST_CHECK(image->sourceWidth == width && image->sourceHeight == height);
    TEST_CHECK(expected.size() == static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    TEST_CHECK(image->rgba.size() == expected.size() * 4);
    for (std::size_t i = 0; i < expected.size(); ++i) {
      for (std::size_t c = 0; c < 4; ++c) {
        if (image->rgba[i * 4 + c] != expected[i][c]) {
          std::println(
              stderr, "{}: pixel {} channel {}: {} instead of {}", type, i, c, image->rgba[i * 4 + c], expected[i][c]
          );
        }
        TEST_CHECK(image->rgba[i * 4 + c] == expected[i][c]);
      }
    }
  }

  inline void expectFailure(const Bytes& bytes, std::string_view type, ImageFailure kind) {
    const auto image = decode(bytes, type);
    if (image || imageFailureOf(image.error()) != kind) {
      std::println(stderr, "{}: expected failure kind {}", type, static_cast<int>(kind));
    }
    TEST_CHECK(!image && imageFailureOf(image.error()) == kind);
  }

  // Every proper prefix of the picture is a damaged one, not a crash.
  inline void truncatedIsDamaged(const Bytes& whole, std::string_view type, std::size_t first = 0) {
    TEST_CHECK(decode(whole, type).has_value());
    for (std::size_t length = first; length < whole.size(); ++length) {
      const Bytes cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
      if (cut.empty()) {
        continue;
      }
      const auto image = decode(cut, type);
      if (image) {
        std::println(stderr, "{}: a prefix of {} of {} bytes decoded", type, length, whole.size());
      }
      TEST_CHECK(!image);
      TEST_CHECK(imageFailureOf(image.error()) != ImageFailure::TooLarge);
    }
  }

  // Every prefix and a few hundred single-byte mutations come back, as a picture inside the caps or as an error.
  inline void survivesDamage(const Bytes& whole, std::string_view type, std::size_t mutations = 400) {
    const auto sane = [&](const Bytes& bytes) {
      if (bytes.empty()) {
        return;
      }
      const auto image = decode(bytes, type);
      if (image) {
        TEST_CHECK(image->width >= 1 && image->height >= 1);
        TEST_CHECK(static_cast<std::uint64_t>(image->width) * static_cast<std::uint64_t>(image->height) <= kBudget);
        TEST_CHECK(
            image->rgba.size() == static_cast<std::size_t>(image->width) * static_cast<std::size_t>(image->height) * 4
        );
      } else {
        TEST_CHECK(!image.error().empty());
      }
    };
    for (std::size_t length = 1; length <= whole.size(); ++length) {
      sane(Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length)));
    }
    std::uint32_t state = 0x9E3779B9U;
    const auto next = [&] {
      state = state * 1664525U + 1013904223U;
      return state >> 8;
    };
    for (std::size_t i = 0; i < mutations; ++i) {
      Bytes copy = whole;
      copy[next() % copy.size()] = static_cast<std::uint8_t>(next());
      sane(copy);
    }
  }
} // namespace luciole::test::own
