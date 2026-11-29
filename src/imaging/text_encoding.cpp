#include "imaging/text_encoding.h"

#include "fs/gio_ptr.h"

#include <algorithm>
#include <array>
#include <glib.h>
#include <vector>

namespace luciole {
  namespace {
    constexpr std::size_t kSampleBytes = 4096;

    struct Mark {
      std::string_view bytes;
      TextEncoding encoding;
    };

    // The longer UTF-32 little-endian mark first: it starts with the UTF-16 one.
    constexpr std::array kMarks{
        Mark{std::string_view("\xFF\xFE\0\0", 4), TextEncoding::Utf32Le},
        Mark{std::string_view("\0\0\xFE\xFF", 4), TextEncoding::Utf32Be},
        Mark{std::string_view("\xFF\xFE", 2), TextEncoding::Utf16Le},
        Mark{std::string_view("\xFE\xFF", 2), TextEncoding::Utf16Be},
    };

    std::size_t unitBytes(TextEncoding encoding) {
      return encoding == TextEncoding::Utf32Le || encoding == TextEncoding::Utf32Be ? 4 : 2;
    }

    bool bigEndian(TextEncoding encoding) {
      return encoding == TextEncoding::Utf16Be || encoding == TextEncoding::Utf32Be;
    }

    std::uint32_t unitAt(std::string_view bytes, std::size_t at, TextEncoding encoding) {
      const std::size_t size = unitBytes(encoding);
      std::uint32_t value = 0;
      // At most four bytes.
      for (std::size_t i = 0; i < size; ++i) {
        const auto byte = static_cast<std::uint8_t>(bytes[at + (bigEndian(encoding) ? i : size - 1 - i)]);
        value = (value << 8U) | byte;
      }
      return value;
    }

    // Whether every unit of `sample`, a whole number of units, is of the unambiguous shape for `encoding`.
    bool unambiguous(std::string_view sample, TextEncoding encoding) {
      const std::size_t size = unitBytes(encoding);
      const bool wide = size == 4;
      for (std::size_t at = 0; at + size <= sample.size(); at += size) {
        const auto unit = unitAt(sample, at, encoding);
        const bool fits = wide ? unit != 0 && unit <= 0xFFFFU : unit != 0 && unit <= 0xFFU;
        if (!fits) {
          return false;
        }
      }
      return true;
    }
  } // namespace

  std::string_view textEncodingName(TextEncoding encoding) {
    switch (encoding) {
    case TextEncoding::Utf8:
      return "UTF-8";
    case TextEncoding::Utf16Le:
      return "UTF-16 LE";
    case TextEncoding::Utf16Be:
      return "UTF-16 BE";
    case TextEncoding::Utf32Le:
      return "UTF-32 LE";
    case TextEncoding::Utf32Be:
      return "UTF-32 BE";
    }
    return "UTF-8";
  }

  std::optional<WideText> detectWideText(std::string_view bytes) {
    for (const auto& mark : kMarks) {
      if (bytes.starts_with(mark.bytes)) {
        return WideText{.encoding = mark.encoding, .markBytes = mark.bytes.size()};
      }
    }
    // Four bytes at least: two UTF-16 units or one UTF-32 unit.
    const auto sample = bytes.substr(0, std::min(bytes.size(), kSampleBytes) & ~std::size_t{3});
    if (sample.empty()) {
      return std::nullopt;
    }
    for (const auto encoding :
         {TextEncoding::Utf32Le, TextEncoding::Utf32Be, TextEncoding::Utf16Le, TextEncoding::Utf16Be}) {
      // At least two units, so a few bytes that fit the shape by chance are not taken for text.
      if (sample.size() >= 2 * unitBytes(encoding) && unambiguous(sample, encoding)) {
        return WideText{.encoding = encoding, .markBytes = 0};
      }
    }
    return std::nullopt;
  }

  std::expected<std::string, std::string> wideTextToUtf8(std::string_view bytes, const WideText& wide, bool cut) {
    const std::size_t size = unitBytes(wide.encoding);
    bytes.remove_prefix(std::min(wide.markBytes, bytes.size()));
    if (bytes.size() % size != 0) {
      if (!cut) {
        return std::unexpected("The text ends inside a character.");
      }
      bytes.remove_suffix(bytes.size() % size);
    }
    if (bytes.empty()) {
      return std::string();
    }
    if (size == 2) {
      std::vector<gunichar2> units;
      units.reserve(bytes.size() / 2);
      for (std::size_t at = 0; at < bytes.size(); at += 2) {
        units.push_back(static_cast<gunichar2>(unitAt(bytes, at, wide.encoding)));
      }
      // A read that stops between the halves of a surrogate pair drops the first half.
      if (cut && units.back() >= 0xD800U && units.back() < 0xDC00U) {
        units.pop_back();
      }
      GError* error = nullptr;
      glong read = 0;
      const GString text(g_utf16_to_utf8(units.data(), static_cast<glong>(units.size()), &read, nullptr, &error));
      const GErrorPtr failure(error);
      // The conversion stops at the first U+0000 without an error: that is not the whole text.
      if (!text || static_cast<std::size_t>(read) != units.size()) {
        return std::unexpected("The text is not valid UTF-16.");
      }
      return std::string(text.get());
    }
    std::vector<gunichar> points;
    points.reserve(bytes.size() / 4);
    for (std::size_t at = 0; at < bytes.size(); at += 4) {
      const auto point = unitAt(bytes, at, wide.encoding);
      if (point > 0x10FFFFU || (point >= 0xD800U && point < 0xE000U)) {
        return std::unexpected("The text is not valid UTF-32.");
      }
      points.push_back(point);
    }
    GError* error = nullptr;
    glong read = 0;
    const GString text(g_ucs4_to_utf8(points.data(), static_cast<glong>(points.size()), &read, nullptr, &error));
    const GErrorPtr failure(error);
    if (!text || static_cast<std::size_t>(read) != points.size()) {
      return std::unexpected("The text is not valid UTF-32.");
    }
    return std::string(text.get());
  }
} // namespace luciole
