#include "imaging/text_charset.h"

#include "formats/text_facts.h"
#include "i18n/i18n.h"
#include "imaging/text_charset_detect.h"
#include "imaging/text_charset_score.h"
#include "imaging/text_encoding.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <functional>
#include <glib.h>
#include <memory>
#include <optional>
#include <stdexcept>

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

    // The byte order mark of a UTF-16 or UTF-32 form; none for UTF-8.
    std::string_view markOf(TextEncoding encoding) {
      switch (encoding) {
      case TextEncoding::Utf16Le:
        return "\xFF\xFE";
      case TextEncoding::Utf16Be:
        return "\xFE\xFF";
      case TextEncoding::Utf32Le:
        return std::string_view("\xFF\xFE\0\0", 4);
      case TextEncoding::Utf32Be:
        return std::string_view("\0\0\xFE\xFF", 4);
      case TextEncoding::Utf8:
        break;
      }
      return {};
    }

    // The bytes of the byte order mark `encoding` starts with; zero when `bytes` has none of its own.
    std::size_t markBytes(std::string_view bytes, TextEncoding encoding) {
      const auto mark = markOf(encoding);
      return !mark.empty() && bytes.starts_with(mark) ? mark.size() : 0;
    }

    // The character of valid UTF-8 `text` that starts at byte `offset`, with its place in the text.
    EncodeError characterAt(const std::string& text, std::size_t offset) {
      const gchar* at = text.data() + offset;
      const gchar* next = g_utf8_next_char(at);
      const auto before = std::string_view(text).substr(0, offset);
      const auto lineStart = before.rfind('\n');
      const auto lineText = lineStart == std::string_view::npos ? before : before.substr(lineStart + 1);
      return {
          .kind = EncodeError::Kind::Character,
          .character = std::string(at, static_cast<std::size_t>(next - at)),
          .codePoint = static_cast<char32_t>(g_utf8_get_char(at)),
          .line = static_cast<std::size_t>(std::ranges::count(before, '\n')) + 1,
          .column = static_cast<std::size_t>(g_utf8_strlen(lineText.data(), static_cast<gssize>(lineText.size()))) + 1,
      };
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
    // text reads as UTF-8 with escape sequences in it. A detector failure is none too: the bytes are valid UTF-8, so
    // that reading stands.
    std::optional<std::string> escapedEncoding(std::string_view bytes, bool cut) {
      if (!bytes.contains('\x1b')) {
        return std::nullopt;
      }
      const auto guess = detectedCharset(bytes.substr(0, std::min(bytes.size(), kCharsetSampleBytes)));
      if (!guess || !guess->starts_with("ISO-2022") || !converterAccepts(*guess)) {
        return std::nullopt;
      }
      // Escapes that only switch to ASCII (the terminal's "reset") give the same text as UTF-8: no other reading.
      const auto text = cleanText(bytes, *guess, cut);
      if (!text || std::ranges::none_of(*text, [](char c) { return static_cast<unsigned char>(c) >= 0x80; })) {
        return std::nullopt;
      }
      return *guess;
    }

    // One distinct reading of the bytes: the first encoding in the table that gives the text. The text itself is not
    // kept, only its hash and length, which tell two readings apart before any full comparison.
    struct Reading {
      std::string name;
      std::size_t hash;
      std::size_t length;
      int plausibility;
      bool detected; // the detector's guess is this encoding or one that reads the same text
    };

    // The distinct readings of `bytes`, in table order. A reading is named by the first table encoding that gives
    // it, so the detector's own name is not shown for a text that a more usual name also gives; the detector's guess
    // is the one place it counts, as the reading it marks. A text with the hash and length of an earlier one is
    // compared with it in full, by reading the earlier encoding again. Bounded by the table, plus the guess.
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
        const auto text = cleanText(bytes, name, cut);
        if (!text) {
          continue;
        }
        const bool isGuess = guessUsable && sameName(name, guess);
        const std::size_t hash = std::hash<std::string_view>{}(*text);
        const auto same = std::ranges::find_if(readings, [&](const Reading& earlier) {
          return earlier.hash == hash && earlier.length == text->size() && cleanText(bytes, earlier.name, cut) == text;
        });
        if (same != readings.end()) {
          same->detected = same->detected || isGuess;
          continue;
        }
        readings.push_back(
            {.name = name,
             .hash = hash,
             .length = text->size(),
             .plausibility = textPlausibility(*text),
             .detected = isGuess}
        );
      }
      return readings;
    }

    // Strict Shift_JIS reads the single bytes 5C and 7E as a yen sign and an overline; CP932 reads them as the
    // backslash and tilde that Windows-made Japanese files mean. Where the bytes hold either, the two readings differ,
    // and CP932 takes the place Shift_JIS would have had: its score where that is higher, the detector's mark, and the
    // place in the order. Shift_JIS follows it in the list, one pick away. Returns whether the two readings were both
    // there.
    bool cp932TakesShiftJisPlace(std::vector<ScoredReading>& readings) {
      const auto indexOf = [&](std::string_view name) {
        return static_cast<std::size_t>(
            std::ranges::find_if(readings, [&](const ScoredReading& reading) { return reading.name == name; })
            - readings.begin()
        );
      };
      const std::size_t shiftJis = indexOf("SHIFT_JIS");
      const std::size_t cp932 = indexOf("CP932");
      if (shiftJis >= readings.size() || cp932 >= readings.size()) {
        return false;
      }
      // CP932 comes after Shift_JIS in the table: the readings between them move back one.
      ScoredReading taken = std::move(readings[cp932]);
      taken.plausibility = std::max(taken.plausibility, readings[shiftJis].plausibility);
      taken.detected = taken.detected || readings[shiftJis].detected;
      readings.erase(readings.begin() + static_cast<std::ptrdiff_t>(cp932));
      readings.insert(readings.begin() + static_cast<std::ptrdiff_t>(shiftJis), std::move(taken));
      return true;
    }

    // The encodings to offer for `bytes` that are not UTF-8: see selectCandidates.
    std::vector<std::string> shortList(std::string_view bytes, bool cut, const std::string& guess) {
      std::vector<ScoredReading> scored;
      for (auto& reading : distinctReadings(bytes, cut, guess)) {
        scored.push_back(
            {.name = std::move(reading.name), .plausibility = reading.plausibility, .detected = reading.detected}
        );
      }
      const bool both = cp932TakesShiftJisPlace(scored);
      auto names = selectCandidates(std::move(scored));
      const auto cp932 = std::ranges::find(names, "CP932");
      if (both && cp932 != names.end() && std::ranges::find(names, "SHIFT_JIS") == names.end()) {
        names.insert(cp932 + 1, "SHIFT_JIS");
        names.resize(std::min(names.size(), kMaxCharsetCandidates));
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

  namespace {
    // The text in canonical composed form; empty for text that is not valid UTF-8.
    std::string composed(std::string_view text) {
      const std::unique_ptr<gchar, GlibDelete> out(
          g_utf8_normalize(text.data(), static_cast<gssize>(text.size()), G_NORMALIZE_NFC)
      );
      return out ? std::string(out.get()) : std::string();
    }

    // The offset in `input` of the character that gives the byte at `target` of its composed form: the cluster of a
    // base and its combining marks is composed as one.
    std::optional<std::size_t> originOf(const std::string& input, std::size_t target) {
      std::size_t cluster = 0;
      std::size_t composedBefore = 0;
      // Bounded by the input: each pass moves to the next cluster.
      while (cluster < input.size()) {
        std::size_t end = static_cast<std::size_t>(g_utf8_next_char(input.data() + cluster) - input.data());
        while (end < input.size() && g_unichar_combining_class(g_utf8_get_char(input.data() + end)) != 0) {
          end = static_cast<std::size_t>(g_utf8_next_char(input.data() + end) - input.data());
        }
        composedBefore += composed(std::string_view(input).substr(cluster, end - cluster)).size();
        if (composedBefore > target) {
          return cluster;
        }
        cluster = end;
      }
      return std::nullopt;
    }

    // A converter may write a character as the bytes of another one (a yen sign as a backslash); reading `bytes` back
    // must give `input` again, or text that composes to the same characters. The error names the first character
    // that changed; the converter's own when the text read is only shorter than the input.
    std::optional<EncodeError>
    changedByWriting(const std::string& input, const std::string& bytes, const std::string& name) {
      GError* raw = nullptr;
      gsize written = 0;
      const std::unique_ptr<gchar, GlibDelete> back(
          g_convert(bytes.data(), static_cast<gssize>(bytes.size()), "UTF-8", name.c_str(), nullptr, &written, &raw)
      );
      const std::unique_ptr<GError, GlibDelete> error(raw);
      if (error || back == nullptr) {
        return EncodeError{};
      }
      const std::string_view read(back.get(), written);
      if (read == input) {
        return std::nullopt;
      }
      const std::string want = composed(input);
      const std::string got = composed(read);
      if (want.empty() != input.empty() || got.empty() != read.empty()) {
        return EncodeError{};
      }
      if (want == got) {
        return std::nullopt;
      }
      std::size_t same = 0;
      // Bounded by the shorter text.
      while (same < want.size() && same < got.size() && want[same] == got[same]) {
        ++same;
      }
      while (same > 0 && (static_cast<unsigned char>(want[same]) & 0xC0U) == 0x80U) {
        --same; // back to the start of the character
      }
      const auto origin = same < want.size() ? originOf(input, same) : std::nullopt;
      return origin ? characterAt(input, *origin) : EncodeError{};
    }
  } // namespace

  std::expected<std::string, EncodeError>
  encodeCharset(std::string_view text, std::string_view charset, bool byteOrderMark) {
    const auto wide = textEncodingOfCharset(charset);
    const bool unicodeForm = wide && *wide != TextEncoding::Utf8;
    if (byteOrderMark && !unicodeForm) {
      throw std::invalid_argument("A byte order mark belongs to UTF-16 and UTF-32 text only.");
    }
    const std::string input(text);
    if (!formats::textFacts(input).validUtf8) {
      return std::unexpected(EncodeError{});
    }
    // No fallback characters and no //TRANSLIT or //IGNORE: a character the encoding lacks is an error.
    const std::string name(charset);
    GError* raw = nullptr;
    gsize read = 0;
    gsize written = 0;
    const std::unique_ptr<gchar, GlibDelete> out(
        g_convert(input.data(), static_cast<gssize>(input.size()), name.c_str(), "UTF-8", &read, &written, &raw)
    );
    const std::unique_ptr<GError, GlibDelete> error(raw);
    if (error) {
      const bool missing = error->code == G_CONVERT_ERROR_ILLEGAL_SEQUENCE && read < input.size();
      return std::unexpected(missing ? characterAt(input, read) : EncodeError{});
    }
    // The widest form takes four bytes a character; a stateful one adds a few bytes of escapes.
    constexpr std::size_t kEscapeAllowance = 16;
    if (out == nullptr || written > input.size() * 4 + kEscapeAllowance) {
      return std::unexpected(EncodeError{});
    }
    if (!wide) {
      if (const auto changed = changedByWriting(input, std::string(out.get(), written), name)) {
        return std::unexpected(*changed);
      }
    }
    std::string bytes(unicodeForm && byteOrderMark ? markOf(*wide) : std::string_view());
    bytes.append(out.get(), written);
    return bytes;
  }

  bool startsWithByteOrderMark(std::string_view bytes, std::string_view charset) {
    const auto wide = textEncodingOfCharset(charset);
    return wide && markBytes(bytes, *wide) > 0;
  }

  bool writesBackUnchanged(std::string_view bytes, std::string_view text, std::string_view charset) {
    const auto written = encodeCharset(text, charset, startsWithByteOrderMark(bytes, charset));
    return written && *written == bytes;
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
      const auto escaped = escapedEncoding(bytes, cut);
      return escaped ? std::vector<std::string>{*escaped, "UTF-8"} : std::vector<std::string>{"UTF-8"};
    }
    const auto guess = detectedCharset(bytes.substr(0, std::min(bytes.size(), kCharsetSampleBytes)));
    if (!guess) {
      return std::unexpected(guess.error());
    }
    return shortList(bytes, cut, *guess);
  }
} // namespace luciole
