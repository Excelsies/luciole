#include "imaging/text_charset.h"

#include "formats/text_facts.h"
#include "i18n/i18n.h"
#include "imaging/text_charset_detect.h"
#include "imaging/text_charset_score.h"
#include "imaging/text_encoding.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <glib.h>
#include <memory>
#include <optional>

namespace luciole {
  namespace {
    struct Entry {
      std::string_view name;
      std::string_view label;
      bool legacy; // read through the converter; a candidate for bytes that are not UTF-8
    };

    // The Unicode forms first, then the legacy encodings most likely to be wanted: Western European, Cyrillic, then
    // the East Asian ones, then the rest by region. Candidates keep this order after the detector's guess.
    constexpr std::array kTable{
        Entry{"UTF-8", "UTF-8", false},
        Entry{"UTF-16LE", "UTF-16 LE", false},
        Entry{"UTF-16BE", "UTF-16 BE", false},
        Entry{"UTF-32LE", "UTF-32 LE", false},
        Entry{"UTF-32BE", "UTF-32 BE", false},
        Entry{"WINDOWS-1252", "Windows-1252", true},
        Entry{"ISO-8859-1", "ISO-8859-1", true},
        Entry{"ISO-8859-15", "ISO-8859-15", true},
        Entry{"WINDOWS-1251", "Windows-1251", true},
        Entry{"KOI8-R", "KOI8-R", true},
        Entry{"SHIFT_JIS", "Shift_JIS", true},
        Entry{"EUC-JP", "EUC-JP", true},
        Entry{"GBK", "GBK", true},
        Entry{"GB18030", "GB18030", true},
        Entry{"BIG5", "Big5", true},
        Entry{"EUC-KR", "EUC-KR", true},
        Entry{"CP949", "CP949", true},
        Entry{"CP932", "CP932", true},
        Entry{"WINDOWS-1250", "Windows-1250", true},
        Entry{"ISO-8859-2", "ISO-8859-2", true},
        Entry{"ISO-8859-5", "ISO-8859-5", true},
        Entry{"KOI8-U", "KOI8-U", true},
        Entry{"WINDOWS-1253", "Windows-1253", true},
        Entry{"ISO-8859-7", "ISO-8859-7", true},
        Entry{"WINDOWS-1254", "Windows-1254", true},
        Entry{"ISO-8859-9", "ISO-8859-9", true},
        Entry{"WINDOWS-1255", "Windows-1255", true},
        Entry{"ISO-8859-8", "ISO-8859-8", true},
        Entry{"WINDOWS-1256", "Windows-1256", true},
        Entry{"ISO-8859-6", "ISO-8859-6", true},
        Entry{"WINDOWS-1257", "Windows-1257", true},
        Entry{"ISO-8859-13", "ISO-8859-13", true},
        Entry{"WINDOWS-1258", "Windows-1258", true},
        Entry{"ISO-8859-3", "ISO-8859-3", true},
        Entry{"ISO-8859-4", "ISO-8859-4", true},
        Entry{"ISO-8859-10", "ISO-8859-10", true},
        Entry{"ISO-8859-14", "ISO-8859-14", true},
        Entry{"ISO-8859-16", "ISO-8859-16", true},
        Entry{"ISO-8859-11", "ISO-8859-11", true},
        Entry{"TIS-620", "TIS-620", true},
        Entry{"CP874", "CP874", true},
        Entry{"BIG5-HKSCS", "Big5-HKSCS", true},
        Entry{"ISO-2022-JP", "ISO-2022-JP", true},
        Entry{"ISO-2022-KR", "ISO-2022-KR", true},
        Entry{"IBM437", "IBM437", true},
        Entry{"IBM850", "IBM850", true},
        Entry{"IBM852", "IBM852", true},
        Entry{"IBM855", "IBM855", true},
        Entry{"IBM857", "IBM857", true},
        Entry{"IBM866", "IBM866", true},
        Entry{"MACINTOSH", "Mac Roman", true},
    };

    constexpr std::size_t kLongestIncompleteSequence = 3;
    // A reading is offered when its plausibility is at least this share of the best reading's.
    constexpr int kKeptShareNumerator = 3;
    constexpr int kKeptShareDenominator = 4;

    bool sameName(std::string_view a, std::string_view b) {
      return std::ranges::equal(a, b, [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
      });
    }

    const Entry* entryNamed(std::string_view name) {
      const auto* found = std::ranges::find_if(kTable, [&](const Entry& entry) { return sameName(entry.name, name); });
      return found == kTable.end() ? nullptr : &*found;
    }

    struct GlibDelete {
      void operator()(gchar* text) const noexcept { g_free(text); }
      void operator()(GError* error) const noexcept { g_error_free(error); }
    };

    // Whether the converter takes `name` as an encoding to read from.
    bool converterAccepts(const std::string& name) {
      GError* raw = nullptr;
      const std::unique_ptr<gchar, GlibDelete> out(g_convert("A", 1, "UTF-8", name.c_str(), nullptr, nullptr, &raw));
      const std::unique_ptr<GError, GlibDelete> error(raw);
      return out != nullptr;
    }

    // The bytes of the byte order mark `encoding` starts with; zero when `bytes` has none of its own.
    std::size_t markBytes(std::string_view bytes, TextEncoding encoding) {
      switch (encoding) {
      case TextEncoding::Utf16Le:
        return bytes.starts_with("\xFF\xFE") ? 2 : 0;
      case TextEncoding::Utf16Be:
        return bytes.starts_with("\xFE\xFF") ? 2 : 0;
      case TextEncoding::Utf32Le:
        return bytes.starts_with(std::string_view("\xFF\xFE\0\0", 4)) ? 4 : 0;
      case TextEncoding::Utf32Be:
        return bytes.starts_with(std::string_view("\0\0\xFE\xFF", 4)) ? 4 : 0;
      case TextEncoding::Utf8:
        break;
      }
      return 0;
    }

    std::expected<std::string, std::string> decodeUtf8(std::string_view bytes, bool cut) {
      const auto whole = cut ? wholeUtf8Characters(bytes) : bytes;
      if (formats::textFacts(whole).validUtf8) {
        return std::string(whole);
      }
      const gchar* end = nullptr;
      const std::string copy(whole); // g_utf8_validate stops at the first bad byte
      if (g_utf8_validate(copy.data(), static_cast<gssize>(copy.size()), &end) != FALSE) {
        // The two checks differ on this text: no byte can be named.
        return std::unexpected(
            i18n::tr("imaging.text-charset.this-file-is-not-valid-charset-text", "charset", "UTF-8")
        );
      }
      return std::unexpected(
          i18n::tr(
              "imaging.text-charset.this-file-is-not-valid-charset-text-at-byte-offset", "charset", "UTF-8", "offset",
              std::to_string(static_cast<std::size_t>(end - copy.data()) + 1)
          )
      );
    }

    std::expected<std::string, std::string>
    decodeConverted(std::string_view bytes, std::string_view charset, bool cut) {
      const std::string name(charset);
      GError* raw = nullptr;
      gsize read = 0;
      gsize written = 0;
      const std::unique_ptr<gchar, GlibDelete> out(
          g_convert(bytes.data(), static_cast<gssize>(bytes.size()), "UTF-8", name.c_str(), &read, &written, &raw)
      );
      const std::unique_ptr<GError, GlibDelete> error(raw);
      const std::string label(charsetLabel(charset));
      if (error && error->code == G_CONVERT_ERROR_ILLEGAL_SEQUENCE) {
        return std::unexpected(
            i18n::tr(
                "imaging.text-charset.this-file-is-not-valid-charset-text-at-byte-offset", "charset", label, "offset",
                std::to_string(read + 1)
            )
        );
      }
      if (error) {
        return std::unexpected(
            i18n::tr("imaging.text-charset.this-system-cannot-convert-charset-text", "charset", label)
        );
      }
      if (read < bytes.size() && !cut) {
        return std::unexpected(
            i18n::tr("imaging.text-charset.the-file-ends-inside-character-of-charset", "charset", label)
        );
      }
      return std::string(out.get(), written);
    }

    // The text holds a control character from U+0080 to U+009F or a replacement character: a sign that the bytes
    // are not in the encoding that gave it.
    bool looksMisread(std::string_view utf8) {
      for (std::size_t i = 0; i + 1 < utf8.size(); ++i) {
        const auto lead = static_cast<unsigned char>(utf8[i]);
        const auto next = static_cast<unsigned char>(utf8[i + 1]);
        if (lead == 0xC2 && next >= 0x80 && next <= 0x9F) {
          return true;
        }
        if (lead == 0xEF && next == 0xBF && i + 2 < utf8.size() && static_cast<unsigned char>(utf8[i + 2]) == 0xBD) {
          return true;
        }
      }
      return false;
    }

    // The text `bytes` read as `name`, or none when they do not read cleanly.
    std::optional<std::string> cleanText(std::string_view bytes, const std::string& name, bool cut) {
      auto text = decodeCharset(bytes, name, cut);
      if (!text || looksMisread(*text)) {
        return std::nullopt;
      }
      return std::move(*text);
    }

    // The seven-bit ISO-2022 encoding the detector names for valid UTF-8 `bytes` that hold an escape, or none; such
    // text reads as UTF-8 with escape sequences in it.
    std::expected<std::optional<std::string>, std::string> escapedEncoding(std::string_view bytes, bool cut) {
      if (!bytes.contains('\x1b')) {
        return std::optional<std::string>();
      }
      const auto guess = detectedCharset(bytes.substr(0, std::min(bytes.size(), kCharsetSampleBytes)));
      if (!guess) {
        return std::unexpected(guess.error());
      }
      if (!guess->starts_with("ISO-2022") || !converterAccepts(*guess) || !cleanText(bytes, *guess, cut)) {
        return std::optional<std::string>();
      }
      return std::optional<std::string>(*guess);
    }

    // One distinct reading of the bytes: the first encoding in the table that gives the text.
    struct Reading {
      std::string name;
      std::string text;
      int plausibility;
      bool detected; // the detector's guess is this encoding or one that reads the same text
    };

    // The distinct readings of `bytes`, in table order. A reading is named by the first table encoding that gives
    // it, so the detector's own name is not shown for a text that a more usual name also gives; the detector's guess
    // is the one place it counts, as the reading it marks. Bounded by the table, plus the guess.
    std::vector<Reading> distinctReadings(std::string_view bytes, bool cut, const std::string& guess) {
      std::vector<std::string> names;
      for (const auto& entry : kTable) {
        if (entry.legacy) {
          names.emplace_back(entry.name);
        }
      }
      const bool guessUsable = !guess.empty() && !sameName(guess, "UTF-8") && converterAccepts(guess);
      if (guessUsable && std::ranges::none_of(names, [&](const std::string& name) { return sameName(name, guess); })) {
        names.push_back(guess);
      }
      std::vector<Reading> readings;
      for (const auto& name : names) {
        auto text = cleanText(bytes, name, cut);
        if (!text) {
          continue;
        }
        const bool isGuess = guessUsable && sameName(name, guess);
        const auto same = std::ranges::find(readings, *text, &Reading::text);
        if (same != readings.end()) {
          same->detected = same->detected || isGuess;
          continue;
        }
        const int plausibility = textPlausibility(*text);
        readings.push_back({.name = name, .text = std::move(*text), .plausibility = plausibility, .detected = isGuess});
      }
      return readings;
    }

    // The encodings to offer for `bytes` that are not UTF-8: the detector's reading first, then the readings in
    // order of plausibility (equal ones keep table order), leaving out those below kKeptPlausibilityShare of the best
    // and any past kMaxCharsetCandidates.
    std::vector<std::string> shortList(std::string_view bytes, bool cut, const std::string& guess) {
      auto readings = distinctReadings(bytes, cut, guess);
      int best = 0;
      for (const auto& reading : readings) {
        best = std::max(best, reading.plausibility);
      }
      std::ranges::stable_sort(readings, [](const Reading& a, const Reading& b) {
        return a.detected != b.detected ? a.detected : a.plausibility > b.plausibility;
      });
      std::vector<std::string> names;
      for (const auto& reading : readings) {
        if (names.size() == kMaxCharsetCandidates) {
          break;
        }
        if (reading.detected || reading.plausibility * kKeptShareDenominator >= best * kKeptShareNumerator) {
          names.push_back(reading.name);
        }
      }
      return names;
    }
  } // namespace

  std::string_view wholeUtf8Characters(std::string_view bytes) {
    for (std::size_t back = 1; back <= std::min(bytes.size(), kLongestIncompleteSequence + 1); ++back) {
      const auto byte = static_cast<unsigned char>(bytes[bytes.size() - back]);
      if ((byte & 0xC0U) == 0x80U) {
        continue; // a continuation byte: keep looking for its lead
      }
      const std::size_t length = byte >= 0xF0U ? 4 : byte >= 0xE0U ? 3 : byte >= 0xC0U ? 2 : 1;
      if (length > back) {
        bytes.remove_suffix(back);
      }
      break;
    }
    return bytes;
  }

  bool hasBinaryControls(std::string_view bytes) {
    constexpr std::string_view kAllowed = "\t\n\v\f\r\x1b";
    return std::ranges::any_of(bytes, [&](char c) {
      return static_cast<unsigned char>(c) < 0x20 && !kAllowed.contains(c);
    });
  }

  std::string_view charsetLabel(std::string_view name) {
    const auto* entry = entryNamed(name);
    return entry != nullptr ? entry->label : name;
  }

  const std::vector<Charset>& supportedCharsets() {
    static const std::vector<Charset> list = [] {
      std::vector<Charset> accepted;
      accepted.reserve(kTable.size());
      // One pass over the fixed table.
      for (const auto& entry : kTable) {
        if (converterAccepts(std::string(entry.name))) {
          accepted.push_back({.name = entry.name, .label = entry.label});
        }
      }
      return accepted;
    }();
    return list;
  }

  std::expected<std::string, std::string> decodeCharset(std::string_view bytes, std::string_view charset, bool cut) {
    if (sameName(charset, "UTF-8")) {
      return decodeUtf8(bytes, cut);
    }
    if (const auto wide = textEncodingOfCharset(charset); wide && *wide != TextEncoding::Utf8) {
      return wideTextToUtf8(bytes, {.encoding = *wide, .markBytes = markBytes(bytes, *wide)}, cut);
    }
    return decodeConverted(bytes, charset, cut);
  }

  std::expected<std::vector<std::string>, std::string> charsetCandidates(std::string_view bytes, bool cut) {
    if (bytes.empty()) {
      return std::vector<std::string>{"UTF-8"};
    }
    if (const auto wide = detectWideText(bytes)) {
      const std::string name(textEncodingCharset(wide->encoding));
      if (decodeCharset(bytes, name, cut)) {
        return std::vector<std::string>{name};
      }
    }
    if (hasBinaryControls(bytes)) {
      return std::vector<std::string>{};
    }
    if (formats::textFacts(cut ? wholeUtf8Characters(bytes) : bytes).validUtf8) {
      auto escaped = escapedEncoding(bytes, cut);
      if (!escaped) {
        return std::unexpected(escaped.error());
      }
      return *escaped ? std::vector<std::string>{"UTF-8", **escaped} : std::vector<std::string>{"UTF-8"};
    }
    const auto guess = detectedCharset(bytes.substr(0, std::min(bytes.size(), kCharsetSampleBytes)));
    if (!guess) {
      return std::unexpected(guess.error());
    }
    return shortList(bytes, cut, *guess);
  }
} // namespace luciole
