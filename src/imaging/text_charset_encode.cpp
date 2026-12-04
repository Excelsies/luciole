#include "formats/text_facts.h"
#include "imaging/text_charset.h"
#include "imaging/text_charset_internal.h"
#include "imaging/text_encoding.h"

#include <array>
#include <glib.h>
#include <memory>
#include <optional>
#include <stdexcept>

// Writing text in an encoding: the converter's bytes, checked by reading them back.
namespace luciole {
  using namespace charset_detail;

  namespace {
    // The text in canonical composed form; empty for text that is not valid UTF-8.
    std::string composed(std::string_view text) {
      const std::unique_ptr<gchar, GlibDelete> out(
          g_utf8_normalize(text.data(), static_cast<gssize>(text.size()), G_NORMALIZE_NFC)
      );
      return out ? std::string(out.get()) : std::string();
    }

    // The size in bytes of the composed form of `cluster`, a base and its marks; a lone character that has no
    // decomposition is its own composed form and is not normalized.
    std::size_t composedSize(std::string_view cluster) {
      const gchar* next = g_utf8_next_char(cluster.data());
      if (static_cast<std::size_t>(next - cluster.data()) == cluster.size()) {
        const gunichar c = g_utf8_get_char(cluster.data());
        std::array<gunichar, 4> parts{};
        if (g_unichar_fully_decompose(c, FALSE, parts.data(), parts.size()) == 1 && parts[0] == c) {
          return cluster.size();
        }
      }
      return composed(cluster).size();
    }

    // The offset in `input` of the character that gives the byte at `target` of its composed form: the cluster of a
    // base and its combining marks is composed as one.
    // Starters that compose with each other across clusters (Hangul jamo) can shift the place to a neighbor; the text
    // is refused either way.
    std::optional<std::size_t> originOf(const std::string& input, std::size_t target) {
      std::size_t cluster = 0;
      std::size_t composedBefore = 0;
      // Bounded by the input: each pass moves to the next cluster.
      while (cluster < input.size()) {
        // An ASCII character with no mark after it composes to itself.
        if (static_cast<unsigned char>(input[cluster]) < 0x80
            && (cluster + 1 == input.size() || static_cast<unsigned char>(input[cluster + 1]) < 0x80)) {
          if (composedBefore + 1 > target) {
            return cluster;
          }
          ++composedBefore;
          ++cluster;
          continue;
        }
        std::size_t end = static_cast<std::size_t>(g_utf8_next_char(input.data() + cluster) - input.data());
        while (end < input.size() && g_unichar_combining_class(g_utf8_get_char(input.data() + end)) != 0) {
          end = static_cast<std::size_t>(g_utf8_next_char(input.data() + end) - input.data());
        }
        composedBefore += composedSize(std::string_view(input).substr(cluster, end - cluster));
        if (composedBefore > target) {
          return cluster;
        }
        cluster = end;
      }
      return std::nullopt;
    }

    // The text `bytes` read as `name`; none when the converter refuses them.
    std::optional<std::string> readBack(const std::string& bytes, const std::string& name) {
      GError* raw = nullptr;
      gsize written = 0;
      const std::unique_ptr<gchar, GlibDelete> back(
          g_convert(bytes.data(), static_cast<gssize>(bytes.size()), "UTF-8", name.c_str(), nullptr, &written, &raw)
      );
      const std::unique_ptr<GError, GlibDelete> error(raw);
      if (error || back == nullptr) {
        return std::nullopt;
      }
      return std::string(back.get(), written);
    }

    // The bytes `text` is written as when that is stable: they read back as `text` exactly. None otherwise.
    std::optional<std::string> stableBytes(const std::string& text, const std::string& name) {
      GError* raw = nullptr;
      gsize written = 0;
      const std::unique_ptr<gchar, GlibDelete> out(
          g_convert(text.data(), static_cast<gssize>(text.size()), name.c_str(), "UTF-8", nullptr, &written, &raw)
      );
      const std::unique_ptr<GError, GlibDelete> error(raw);
      if (error || out == nullptr) {
        return std::nullopt;
      }
      std::string bytes(out.get(), written);
      const auto back = readBack(bytes, name);
      return back && *back == text ? std::optional(std::move(bytes)) : std::nullopt;
    }

    // The error naming the first character of `input` that `read` has otherwise, once both are composed; the
    // converter's own when `read` is only shorter than the input.
    EncodeError firstChange(const std::string& input, const std::string& want, const std::string& got) {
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

    // A converter may write a character as the bytes of another one (a yen sign as a backslash); reading `bytes` back
    // must give `input` again. Text that composes to the same characters (a letter and its combining mark, read back as
    // one letter) is written as the bytes of the text read back, so the file writes back unchanged when it is opened
    // again, if those bytes read back as that text. Returns the bytes to write instead of `bytes`, or none to write
    // `bytes`; the error names the first character that changed, the converter's own when the text read is only
    // shorter than the input. The common case, bytes that read back as the input, normalizes nothing.
    std::expected<std::optional<std::string>, EncodeError>
    checkedBytes(const std::string& input, const std::string& bytes, const std::string& name) {
      const auto read = readBack(bytes, name);
      if (!read) {
        return std::unexpected(EncodeError{});
      }
      if (*read == input) {
        return std::nullopt;
      }
      const std::string want = composed(input);
      const std::string got = composed(*read);
      if (want.empty() != input.empty() || got.empty() != read->empty()) {
        return std::unexpected(EncodeError{});
      }
      if (want == got) {
        if (auto stable = stableBytes(*read, name)) {
          return stable;
        }
      }
      return std::unexpected(firstChange(input, want, got));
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
    std::string bytes(unicodeForm && byteOrderMark ? markOf(*wide) : std::string_view());
    if (wide) {
      bytes.append(out.get(), written);
      return bytes;
    }
    const std::string produced(out.get(), written);
    const auto checked = checkedBytes(input, produced, name);
    if (!checked) {
      return std::unexpected(checked.error());
    }
    bytes.append(*checked ? **checked : produced);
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
} // namespace luciole
