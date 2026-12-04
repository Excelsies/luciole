#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

// UTF-16 and UTF-32 text, which a preview reads by converting it to UTF-8.
namespace luciole {
  enum class TextEncoding : std::uint8_t { Utf8, Utf16Le, Utf16Be, Utf32Le, Utf32Be };

  // "UTF-8", "UTF-16 LE", "UTF-16 BE", "UTF-32 LE" or "UTF-32 BE".
  std::string_view textEncodingName(TextEncoding encoding);

  // The converter's name of the encoding: "UTF-8", "UTF-16LE", "UTF-16BE", "UTF-32LE" or "UTF-32BE".
  std::string_view textEncodingCharset(TextEncoding encoding);

  // The encoding a converter name stands for, compared without regard to case; none for any other name.
  std::optional<TextEncoding> textEncodingOfCharset(std::string_view charset);

  struct WideText {
    TextEncoding encoding = TextEncoding::Utf16Le;
    std::size_t markBytes = 0; // the byte order mark the file starts with; 0 when it has none
  };

  // The UTF-16 or UTF-32 form `bytes` are in, or none. A byte order mark says it. Without one the bytes must make it
  // unambiguous within their first 4 KiB: every UTF-16 unit is a Latin-1 character (its high byte zero, its low byte
  // not), or every UTF-32 unit is a character of the first plane (its top two bytes zero, the others not both zero).
  std::optional<WideText> detectWideText(std::string_view bytes);

  // The UTF-8 text of `bytes` after the byte order mark. A read that was `cut` drops the incomplete unit at its end,
  // a surrogate pair cut in two included. With a byte order mark (`wide.markBytes`) the encoding is known, so a lone
  // surrogate or a value past U+10FFFF becomes U+FFFD and an odd last byte is dropped; without one each of these is an
  // error. A U+0000 unit is an error either way: that is not text.
  std::expected<std::string, std::string> wideTextToUtf8(std::string_view bytes, const WideText& wide, bool cut);
} // namespace luciole
