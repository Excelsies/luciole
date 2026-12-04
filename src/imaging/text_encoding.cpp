#include "imaging/text_encoding.h"

#include "i18n/i18n.h"

#include <algorithm>
#include <array>
#include <cctype>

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
      return "UTF-16 LE"; // check-i18n:ignore-line
    case TextEncoding::Utf16Be:
      return "UTF-16 BE"; // check-i18n:ignore-line
    case TextEncoding::Utf32Le:
      return "UTF-32 LE"; // check-i18n:ignore-line
    case TextEncoding::Utf32Be:
      return "UTF-32 BE"; // check-i18n:ignore-line
    }
    return "UTF-8";
  }

  std::string_view textEncodingCharset(TextEncoding encoding) {
    switch (encoding) {
    case TextEncoding::Utf8:
      return "UTF-8";
    case TextEncoding::Utf16Le:
      return "UTF-16LE";
    case TextEncoding::Utf16Be:
      return "UTF-16BE";
    case TextEncoding::Utf32Le:
      return "UTF-32LE";
    case TextEncoding::Utf32Be:
      return "UTF-32BE";
    }
    return "UTF-8";
  }

  std::optional<TextEncoding> textEncodingOfCharset(std::string_view charset) {
    for (const auto encoding :
         {TextEncoding::Utf8, TextEncoding::Utf16Le, TextEncoding::Utf16Be, TextEncoding::Utf32Le,
          TextEncoding::Utf32Be}) {
      const auto name = textEncodingCharset(encoding);
      if (std::ranges::equal(name, charset, [](char a, char b) {
            return std::toupper(static_cast<unsigned char>(a)) == std::toupper(static_cast<unsigned char>(b));
          })) {
        return encoding;
      }
    }
    return std::nullopt;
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

  namespace {
    void appendUtf8(std::string& out, std::uint32_t point) {
      if (point < 0x80U) {
        out += static_cast<char>(point);
      } else if (point < 0x800U) {
        out += static_cast<char>(0xC0U | (point >> 6U));
        out += static_cast<char>(0x80U | (point & 0x3FU));
      } else if (point < 0x10000U) {
        out += static_cast<char>(0xE0U | (point >> 12U));
        out += static_cast<char>(0x80U | ((point >> 6U) & 0x3FU));
        out += static_cast<char>(0x80U | (point & 0x3FU));
      } else {
        out += static_cast<char>(0xF0U | (point >> 18U));
        out += static_cast<char>(0x80U | ((point >> 12U) & 0x3FU));
        out += static_cast<char>(0x80U | ((point >> 6U) & 0x3FU));
        out += static_cast<char>(0x80U | (point & 0x3FU));
      }
    }

    // Random bytes read as UTF-16 hold a lone surrogate in about one unit in thirty-two; a text with a mark that has
    // more than one unit in sixty-four invalid is taken for bytes. UTF-32 bytes are nearly all past Unicode.
    constexpr std::size_t kStrayShare = 64;
    constexpr std::uint32_t kReplacement = 0xFFFDU;
    constexpr std::uint32_t kLastPoint = 0x10FFFFU;
    bool highSurrogate(std::uint32_t unit) { return unit >= 0xD800U && unit < 0xDC00U; }
    bool lowSurrogate(std::uint32_t unit) { return unit >= 0xDC00U && unit < 0xE000U; }
  } // namespace

  std::expected<std::string, std::string> wideTextToUtf8(std::string_view bytes, const WideText& wide, bool cut) {
    const std::size_t size = unitBytes(wide.encoding);
    // With a byte order mark the encoding is known and a stray unit is U+FFFD, as for UTF-8; without one the bytes
    // must be perfect to be taken for text.
    const bool lenient = wide.markBytes > 0;
    bytes.remove_prefix(std::min(wide.markBytes, bytes.size()));
    if (bytes.size() % size != 0) {
      if (!cut && !lenient) {
        return std::unexpected(i18n::tr("imaging.text-encoding.text-ends-inside-character"));
      }
      bytes.remove_suffix(bytes.size() % size);
    }
    const std::size_t units = bytes.size() / size;
    const bool pairs = size == 2;
    const auto unit = [&](std::size_t index) { return unitAt(bytes, index * size, wide.encoding); };
    // A read that stops between the halves of a surrogate pair drops the first half.
    std::size_t count = units;
    if (cut && pairs && count > 0 && highSurrogate(unit(count - 1))) {
      --count;
    }
    std::string out;
    out.reserve(count * 3);
    std::size_t strays = 0;
    // Each step moves past at least one unit.
    for (std::size_t at = 0; at < count; ++at) {
      std::uint32_t point = unit(at);
      if (point == 0) {
        return std::unexpected(i18n::tr("imaging.text-encoding.text-holds-nul-character"));
      }
      bool bad = false;
      if (pairs) {
        if (highSurrogate(point)) {
          if (at + 1 < count && lowSurrogate(unit(at + 1))) {
            point = 0x10000U + ((point - 0xD800U) << 10U) + (unit(at + 1) - 0xDC00U);
            ++at;
          } else {
            bad = true;
          }
        } else {
          bad = lowSurrogate(point);
        }
      } else {
        bad = point > kLastPoint || highSurrogate(point) || lowSurrogate(point);
      }
      if (bad && !lenient) {
        return std::unexpected(i18n::tr("imaging.text-encoding.text-is-not-valid-utf-16-or"));
      }
      // With a mark the encoding is known, so up to 1 + units / kStrayShare stray units are tolerated as damage.
      strays += bad ? 1 : 0;
      if (strays > 1 + count / kStrayShare) {
        return std::unexpected(i18n::tr("imaging.text-encoding.text-is-not-valid-utf-16-or"));
      }
      appendUtf8(out, bad ? kReplacement : point);
    }
    return out;
  }
} // namespace luciole
