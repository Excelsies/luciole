#include "imaging/picture_readers.h"

#include <array>
#include <bit>

namespace luciole {
  namespace {
    constexpr std::string_view kName = "XWD";
    constexpr std::uint32_t kHeaderFields = 25; // 100 bytes
    constexpr std::uint32_t kVersion = 7;
    constexpr std::uint32_t kZPixmap = 2;
    constexpr std::uint32_t kMostSignificantFirst = 1;
    constexpr std::uint32_t kMostColors = 65536;
    constexpr std::size_t kColorBytes = 12;
    // Visual classes: gray and color maps below 4, then true color and direct color.
    constexpr std::uint32_t kTrueColor = 4;
    // A channel wider than 16 bits would have a mask a shift of 32 could not make.
    constexpr unsigned kMostChannelBits = 16;

    struct Channel {
      unsigned shift = 0;
      unsigned bits = 0;
    };

    // The bits of a mask must be one run.
    std::optional<Channel> channelOf(std::uint32_t mask) {
      if (mask == 0) {
        return std::nullopt;
      }
      const auto shift = static_cast<unsigned>(std::countr_zero(mask));
      const auto run = mask >> shift;
      if ((run & (run + 1)) != 0) {
        return std::nullopt;
      }
      return Channel{shift, static_cast<unsigned>(std::popcount(run))};
    }
  } // namespace

  // A header of 25 big-endian numbers and a window name, then the color map (12 bytes an entry), then rows of
  // `bytes per line` bytes. Reads the Z pixmaps of 16, 24 and 32 bits a pixel of a true or direct color visual (the
  // masks say where each color sits), and of 8 bits a pixel through the map, or as gray without one.
  PictureResult readXwd(PictureBytes bytes, std::uint64_t maxPixels) {
    PictureCursor cursor(bytes);
    const auto headerSize = cursor.u32();
    if (cursor.u32() != kVersion || headerSize < kHeaderFields * 4) {
      return std::unexpected(pictureDamaged(kName, "the header is damaged"));
    }
    const auto format = cursor.u32();
    cursor.skip(4); // the depth, which the bits a pixel say better
    const std::uint64_t width = cursor.u32(), height = cursor.u32();
    cursor.skip(4);
    const auto byteOrder = cursor.u32();
    cursor.skip(12); // the unit and padding of rows
    const auto bitsPerPixel = cursor.u32();
    const std::uint64_t perLine = cursor.u32();
    const auto visual = cursor.u32();
    const auto masks = std::array<std::uint32_t, 3>{cursor.u32(), cursor.u32(), cursor.u32()};
    cursor.skip(4);
    cursor.skip(4); // the entries of the map the visual has
    const auto colors = cursor.u32();
    const bool direct = (bitsPerPixel == 16 || bitsPerPixel == 24 || bitsPerPixel == 32) && visual >= kTrueColor;
    if (format != kZPixmap || colors > kMostColors || (!direct && bitsPerPixel != 8)) {
      return std::unexpected(pictureVariant(kName, "a pixel layout this reader does not read"));
    }
    if (const auto size = checkPictureSize(kName, width, height, maxPixels); !size) {
      return std::unexpected(size.error());
    }
    if (perLine < width * bitsPerPixel / 8) {
      return std::unexpected(pictureDamaged(kName, "the rows are too short for the width"));
    }
    cursor.seek(headerSize);
    std::array<std::array<std::uint8_t, 3>, 256> map{};
    std::array<bool, 256> mapped{};
    for (std::uint32_t i = 0; i < colors; ++i) {
      const auto entry = cursor.take(kColorBytes);
      PictureCursor color(entry);
      const auto pixel = color.u32();
      const std::array<std::uint8_t, 3> rgb{
          static_cast<std::uint8_t>(color.u16() >> 8), static_cast<std::uint8_t>(color.u16() >> 8),
          static_cast<std::uint8_t>(color.u16() >> 8)
      };
      if (pixel < map.size()) {
        map[pixel] = rgb;
        mapped[pixel] = true;
      }
    }
    std::array<Channel, 3> channels{};
    if (direct) {
      for (std::size_t c = 0; c < 3; ++c) {
        const auto channel = channelOf(masks[c]);
        if (!channel || channel->bits > kMostChannelBits || channel->shift + channel->bits > bitsPerPixel) {
          return std::unexpected(pictureDamaged(kName, "the color masks are damaged"));
        }
        channels[c] = *channel;
      }
    }
    if (cursor.remaining() / perLine < height) {
      return std::unexpected(pictureDamaged(kName, "the picture ends early"));
    }
    auto image = blankPicture(width, height);
    const unsigned bytesPerPixel = bitsPerPixel / 8;
    for (std::uint64_t y = 0; y < height; ++y) {
      const auto row = cursor.take(static_cast<std::size_t>(perLine));
      for (std::uint64_t x = 0; x < width; ++x) {
        auto* out = &image.pixels[static_cast<std::size_t>((y * width + x) * 4)];
        out[3] = 255;
        std::uint32_t pixel = 0;
        for (unsigned i = 0; i < bytesPerPixel; ++i) {
          const auto byte = row[static_cast<std::size_t>(x * bytesPerPixel + i)];
          pixel |= static_cast<std::uint32_t>(byte)
              << (byteOrder == kMostSignificantFirst ? 8 * (bytesPerPixel - 1 - i) : 8 * i);
        }
        if (direct) {
          for (std::size_t c = 0; c < 3; ++c) {
            out[c] = scaleSample(
                (pixel >> channels[c].shift) & ((1U << channels[c].bits) - 1), (1U << channels[c].bits) - 1
            );
          }
        } else if (colors == 0) {
          out[0] = out[1] = out[2] = static_cast<std::uint8_t>(pixel);
        } else if (mapped[pixel]) {
          std::ranges::copy(map[pixel], out);
        } else {
          return std::unexpected(pictureDamaged(kName, "a pixel has no color in the map"));
        }
      }
    }
    return image;
  }
} // namespace luciole
