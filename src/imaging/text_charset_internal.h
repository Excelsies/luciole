#pragma once

#include "imaging/text_charset.h"
#include "imaging/text_encoding.h"

#include <cstddef>
#include <glib.h>
#include <string>
#include <string_view>

// What the reading and the writing of text in an encoding (text_charset.cpp, text_charset_encode.cpp) share.
namespace luciole::charset_detail {
  struct GlibDelete {
    void operator()(gchar* text) const noexcept { g_free(text); }
    void operator()(GError* error) const noexcept { g_error_free(error); }
  };

  // The byte order mark of a UTF-16 or UTF-32 form; none for UTF-8.
  std::string_view markOf(TextEncoding encoding);
  // The bytes of the byte order mark `encoding` starts with; zero when `bytes` has none of its own.
  std::size_t markBytes(std::string_view bytes, TextEncoding encoding);
  // The character of valid UTF-8 `text` that starts at byte `offset`, with its place in the text.
  EncodeError characterAt(const std::string& text, std::size_t offset);
} // namespace luciole::charset_detail
