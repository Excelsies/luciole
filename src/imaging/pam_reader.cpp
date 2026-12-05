#include "imaging/picture_readers.h"

#include <algorithm>
#include <array>
#include <optional>

namespace luciole {
  namespace {
    constexpr std::string_view kName = "PAM";
    constexpr std::size_t kHeaderLimit = 4096;

    struct Header {
      std::optional<std::uint64_t> width, height, depth, maxval;
      bool inks = false; // CMYK tuples: colors of a printing process
      std::size_t dataStart = 0;
    };

    std::string_view trimmed(std::string_view line) {
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
        line.remove_suffix(1);
      }
      return line;
    }

    // The text from its first character that is not a space or a tab.
    std::string_view afterBlanks(std::string_view text) {
      const auto first = text.find_first_not_of(" \t");
      return first == std::string_view::npos ? std::string_view{} : text.substr(first);
    }

    // The lines up to ENDHDR: at most kHeaderLimit bytes, which bound the loop.
    std::optional<Header> readHeader(PictureBytes bytes) {
      const std::string_view text(reinterpret_cast<const char*>(bytes.data()), std::min(bytes.size(), kHeaderLimit));
      Header header;
      std::size_t position = 0;
      bool first = true;
      while (position < text.size()) {
        const auto end = text.find('\n', position);
        if (end == std::string_view::npos) {
          return std::nullopt;
        }
        const auto line = trimmed(text.substr(position, end - position));
        position = end + 1;
        if (first) {
          if (line != "P7") {
            return std::nullopt;
          }
          first = false;
          continue;
        }
        if (line.empty() || line.front() == '#') {
          continue;
        }
        if (line == "ENDHDR") {
          header.dataStart = position;
          return header;
        }
        const auto space = line.find_first_of(" \t");
        const auto key = line.substr(0, space);
        const auto value = space == std::string_view::npos ? std::string_view{} : afterBlanks(line.substr(space));
        if (key == "WIDTH") {
          header.width = pictureNumber(value);
        } else if (key == "HEIGHT") {
          header.height = pictureNumber(value);
        } else if (key == "DEPTH") {
          header.depth = pictureNumber(value);
        } else if (key == "MAXVAL") {
          header.maxval = pictureNumber(value);
        } else if (key == "TUPLTYPE" && value.contains("CMYK")) {
          header.inks = true;
        }
      }
      return std::nullopt;
    }
  } // namespace

  // "P7", header lines (WIDTH, HEIGHT, DEPTH, MAXVAL, TUPLTYPE) up to ENDHDR, then samples of one byte for a maximum
  // below 256, else two bytes, big endian. One to four samples a pixel: gray, gray and alpha, red green blue, and
  // those with alpha.
  PictureResult readPam(PictureBytes bytes, std::uint64_t maxPixels) {
    const auto header = readHeader(bytes);
    if (!header || !header->width || !header->height || !header->depth || !header->maxval) {
      return std::unexpected(pictureDamaged(kName, "the header is incomplete"));
    }
    const auto depth = *header->depth;
    const auto maxval = *header->maxval;
    if (depth < 1 || depth > 4 || maxval < 1 || maxval > 65535 || header->inks) {
      return std::unexpected(pictureDamaged(kName, "a kind of sample this reader does not read"));
    }
    if (const auto size = checkPictureSize(kName, *header->width, *header->height, maxPixels); !size) {
      return std::unexpected(size.error());
    }
    const std::uint64_t pixels = *header->width * *header->height;
    const std::size_t width = maxval < 256 ? 1 : 2;
    PictureCursor cursor(bytes);
    cursor.seek(header->dataStart);
    if (cursor.remaining() / (depth * width) < pixels) {
      return std::unexpected(pictureDamaged(kName, "the picture ends early"));
    }
    auto image = blankPicture(*header->width, *header->height);
    const auto sample = [&] {
      const std::uint32_t value = width == 1 ? cursor.u8() : cursor.u16();
      return scaleSample(
          std::min<std::uint32_t>(value, static_cast<std::uint32_t>(maxval)), static_cast<std::uint32_t>(maxval)
      );
    };
    for (std::size_t i = 0; i < pixels; ++i) {
      std::array<std::uint8_t, 4> channels{0, 0, 0, 255};
      for (std::size_t c = 0; c < depth; ++c) {
        channels[c] = sample();
      }
      if (depth < 3) { // gray, with alpha as the second sample
        channels = {channels[0], channels[0], channels[0], depth == 2 ? channels[1] : std::uint8_t{255}};
      }
      std::ranges::copy(channels, image.pixels.begin() + static_cast<std::ptrdiff_t>(i * 4));
    }
    return image;
  }
} // namespace luciole
