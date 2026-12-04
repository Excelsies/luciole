#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

// The encodings a file's bytes can be read as, and the UTF-8 text each one gives. Encodings are named as the
// converter names them ("WINDOWS-1252"); charsetLabel gives the name a person reads.
namespace luciole {
  struct Charset {
    std::string_view name;  // the converter's name
    std::string_view label; // "UTF-16 LE", "Shift_JIS"
  };

  // The detector sees at most this many leading bytes: it reaches its answer within the first lines of a text, and
  // more input only costs time. The candidates are checked against all the bytes given.
  inline constexpr std::size_t kCharsetSampleBytes = 64U * 1024U;
  // A list of candidates is at most this long; the full list stays one choice away.
  inline constexpr std::size_t kMaxCharsetCandidates = 6;

  // The encodings `bytes` can be read as without error, most likely first; `cut` says the read stopped inside the
  // file, so an incomplete character at the end is not an error. UTF-16 and UTF-32 text (with a byte order mark, or
  // unambiguous without one) and valid UTF-8 (a byte order mark included) are each the only candidate, except that
  // valid UTF-8 holding an escape that the detector takes for seven-bit ISO-2022 text, read cleanly in it, lists that
  // encoding first and UTF-8 second. Other bytes go to the detector and to the supported legacy encodings, each kept
  // when it converts every byte and gives no control characters and no replacement characters; encodings that give the
  // same text are one candidate, named by the first of them in the listed order. Readings are scored by the
  // plausibility of their text (textPlausibility) and those below three quarters of the best are left out, up to
  // kMaxCharsetCandidates in all. The detector's guess, when it reads the bytes and is not left out, comes first; the
  // rest follow by score, ties in the listed order. Bytes with a control character that is not a tab, line break, form
  // feed or escape (a NUL included) are not text: no candidates. Empty bytes are UTF-8. The error is the detector's.
  std::expected<std::vector<std::string>, std::string> charsetCandidates(std::string_view bytes, bool cut);

  // The UTF-8 text of `bytes` read as `charset`. UTF-8 is returned as it is, a byte order mark kept; UTF-16 and
  // UTF-32 lose theirs. An incomplete character at the end is dropped when `cut`, an error otherwise. The error is
  // one plain sentence: the byte at which the text stops being `charset`, or that the converter lacks it.
  std::expected<std::string, std::string> decodeCharset(std::string_view bytes, std::string_view charset, bool cut);

  // Why text could not be written in an encoding.
  struct EncodeError {
    enum class Kind : std::uint8_t {
      Character, // the encoding has no such character: the fields below name the first one
      Converter  // this system cannot write the encoding, or the text is not valid UTF-8 (a NUL is valid)
    };
    Kind kind = Kind::Converter;
    std::string character; // in UTF-8
    char32_t codePoint = 0;
    std::size_t line = 0;   // of the text, from 1; a line ends at LF
    std::size_t column = 0; // in characters, from 1
  };

  // The bytes of `text`, UTF-8, written as `charset`, or the first character that `charset` does not have. Text the
  // converter reads back as the same canonical characters (a letter and its mark as one letter) is written in the
  // converter's own form; any other change on reading back is refused, naming the character. `byteOrderMark` puts the
  // mark of UTF-16 or UTF-32 text in front; it is only for those (std::invalid_argument otherwise).
  std::expected<std::string, EncodeError>
  encodeCharset(std::string_view text, std::string_view charset, bool byteOrderMark);

  // Whether `bytes` start with the byte order mark of the UTF-16 or UTF-32 form `charset`; false for any other name.
  bool startsWithByteOrderMark(std::string_view bytes, std::string_view charset);

  // Whether `text`, `bytes` read whole as `charset` (decodeCharset, not cut), is written as exactly `bytes` again,
  // with the byte order mark the bytes start with. False where an encoding has several byte forms for one character,
  // where ISO-2022 escapes could be written otherwise, and where the read dropped or replaced bytes: saving such a
  // file would change parts that were not edited.
  bool writesBackUnchanged(std::string_view bytes, std::string_view text, std::string_view charset);

  // Every encoding the converter on this system accepts from a fixed list, UTF-8 and the Unicode forms first and
  // then the legacy ones in the order candidates use. An entry the converter refuses is left out.
  const std::vector<Charset>& supportedCharsets();

  // The label of a listed encoding, compared without regard to case; any other name stands for itself.
  std::string_view charsetLabel(std::string_view name);

  // This build has the detector. Without it candidates come from byte order marks, UTF-8 validation and the
  // listed encodings alone.
  bool charsetDetectionAvailable();

  // `bytes` without an incomplete UTF-8 sequence at its end, where a read limit may have cut.
  std::string_view wholeUtf8Characters(std::string_view bytes);

  // A control character other than tab, line break, form feed and escape: the sign of bytes that are not text.
  bool hasBinaryControls(std::string_view bytes);
} // namespace luciole
