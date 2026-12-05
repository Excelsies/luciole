#include "imaging/picture_readers.h"

#include <algorithm>
#include <optional>
#include <vector>

namespace luciole {
  namespace {
    constexpr std::string_view kName = "XBM";

    bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

    // Cuts the /* */ comments out of `text`; an unclosed one runs to the end.
    std::string withoutComments(std::string_view text) {
      std::string out;
      out.reserve(text.size());
      for (std::size_t i = 0; i < text.size();) {
        if (text.substr(i, 2) == "/*") {
          const auto end = text.find("*/", i + 2);
          i = end == std::string_view::npos ? text.size() : end + 2;
          out += ' ';
        } else {
          out += text[i++];
        }
      }
      return out;
    }

    // The words of `text` split at white space.
    std::vector<std::string_view> words(std::string_view text) {
      std::vector<std::string_view> out;
      for (std::size_t i = 0; i < text.size();) {
        if (space(text[i])) {
          ++i;
          continue;
        }
        const auto start = i;
        while (i < text.size() && !space(text[i])) {
          ++i;
        }
        out.push_back(text.substr(start, i - start));
      }
      return out;
    }

    // `const` and `unsigned` in either order, any of them left out, then `char`.
    bool byteArrayType(const std::vector<std::string_view>& parts, std::size_t at) {
      bool constant = false, sign = false;
      for (; at < parts.size(); ++at) {
        if (parts[at] == "const" && !constant) {
          constant = true;
        } else if (parts[at] == "unsigned" && !sign) {
          sign = true;
        } else {
          break;
        }
      }
      return at < parts.size() && parts[at] == "char";
    }

    // "0x1F" or "31": a value of one byte.
    std::optional<std::uint8_t> byteValue(std::string_view word) {
      std::uint32_t value = 0;
      const bool hex = word.size() > 2 && word[0] == '0' && (word[1] == 'x' || word[1] == 'X');
      const auto digits = hex ? word.substr(2) : word;
      if (digits.empty() || digits.size() > 8) {
        return std::nullopt;
      }
      for (const char c : digits) {
        const int digit = c >= '0' && c <= '9' ? c - '0'
            : hex && c >= 'a' && c <= 'f'      ? c - 'a' + 10
            : hex && c >= 'A' && c <= 'F'      ? c - 'A' + 10
                                               : -1;
        if (digit < 0 || (!hex && digit > 9)) {
          return std::nullopt;
        }
        value = value * (hex ? 16 : 10) + static_cast<std::uint32_t>(digit);
        if (value > 255) {
          return std::nullopt;
        }
      }
      return static_cast<std::uint8_t>(value);
    }
  } // namespace

  // C source: "#define <name>_width N", "#define <name>_height N", then "static [const] [unsigned] char <name>_bits[] =
  // { ...
  // };" with one byte a value, eight pixels a byte from the least significant bit, rows padded to whole bytes. A set
  // bit is black. The older form with 16-bit values is not read.
  PictureResult readXbm(PictureBytes bytes, std::uint64_t maxPixels) {
    const std::string_view source(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const auto open = source.find('{');
    if (open == std::string_view::npos) {
      return std::unexpected(pictureDamaged(kName, "no pixel data"));
    }
    const auto head = withoutComments(source.substr(0, open));
    const auto parts = words(head);
    std::optional<std::uint64_t> width, height;
    bool plain = false;
    for (std::size_t i = 0; i + 2 < parts.size(); ++i) {
      if (parts[i] == "#define" && parts[i + 1].ends_with("_width")) {
        width = pictureNumber(parts[i + 2]);
      } else if (parts[i] == "#define" && parts[i + 1].ends_with("_height")) {
        height = pictureNumber(parts[i + 2]);
      } else if (parts[i] == "static") {
        plain = byteArrayType(parts, i + 1);
      }
    }
    if (!width || !height || !plain) {
      return std::unexpected(pictureDamaged(kName, "the header is incomplete or of a kind this reader does not read"));
    }
    if (const auto size = checkPictureSize(kName, *width, *height, maxPixels); !size) {
      return std::unexpected(size.error());
    }
    const std::uint64_t rowBytes = (*width + 7) / 8, total = rowBytes * *height;
    const auto data = withoutComments(source.substr(open + 1));
    // A value takes a character and a separator at least.
    if (total > data.size() / 2) {
      return std::unexpected(pictureDamaged(kName, "the picture ends early"));
    }
    std::vector<std::uint8_t> values;
    values.reserve(static_cast<std::size_t>(total));
    bool closed = false;
    for (std::size_t i = 0; i < data.size() && !closed;) {
      if (space(data[i]) || data[i] == ',') {
        ++i;
        continue;
      }
      if (data[i] == '}') {
        closed = true;
        continue;
      }
      const auto start = i;
      while (i < data.size() && !space(data[i]) && data[i] != ',' && data[i] != '}') {
        ++i;
      }
      const auto value = byteValue(std::string_view(data).substr(start, i - start));
      if (!value || values.size() >= total) {
        return std::unexpected(pictureDamaged(kName, "the pixel data is damaged"));
      }
      values.push_back(*value);
    }
    if (!closed || values.size() != total) {
      return std::unexpected(pictureDamaged(kName, "the pixel data is damaged"));
    }
    auto image = blankPicture(*width, *height);
    for (std::uint64_t y = 0; y < *height; ++y) {
      for (std::uint64_t x = 0; x < *width; ++x) {
        auto* out = &image.pixels[static_cast<std::size_t>((y * *width + x) * 4)];
        out[0] = out[1] = out[2] =
            (values[static_cast<std::size_t>(y * rowBytes + x / 8)] >> (x % 8) & 1) != 0 ? 0 : 255;
        out[3] = 255;
      }
    }
    return image;
  }
} // namespace luciole
