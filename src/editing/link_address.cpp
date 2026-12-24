#include "editing/link_address.h"

#include <algorithm>
#include <cstddef>
#include <glib.h>
#include <memory>
#include <utility>

namespace luciole::editing {
  namespace {
    constexpr std::size_t kLongest = 2048;

    struct UriDeleter {
      void operator()(GUri* uri) const { g_uri_unref(uri); }
    };
    struct TextDeleter {
      void operator()(char* text) const { g_free(text); }
    };
    using Text = std::unique_ptr<char, TextDeleter>;

    // Letters, digits, marks on them, punctuation and symbols can be seen, except for a few that look blank.
    bool seen(gunichar c) {
      switch (g_unichar_type(c)) {
      case G_UNICODE_CONTROL:
      case G_UNICODE_FORMAT:
      case G_UNICODE_UNASSIGNED:
      case G_UNICODE_PRIVATE_USE:
      case G_UNICODE_SURROGATE:
      case G_UNICODE_LINE_SEPARATOR:
      case G_UNICODE_PARAGRAPH_SEPARATOR:
      case G_UNICODE_SPACE_SEPARATOR:
        return false;
      default:
        break;
      }
      const auto within = [c](gunichar first, gunichar last) { return c >= first && c <= last; };
      return c != 0x034F // joins combining marks
          && c != 0x2800 // a braille pattern without dots
          && c != 0x3164 // Hangul fillers
          && c != 0xFFA0
          && !within(0x115F, 0x1160)
          && !within(0x17B4, 0x17B5) // Khmer vowels that are not written
          && !within(0x180B, 0x180F) // and what only picks the form of the character before it
          && !within(0xFE00, 0xFE0F)
          && !within(0xE0100, 0xE01EF);
    }

    void addCode(std::string& out, char byte) {
      constexpr std::string_view kDigits = "0123456789ABCDEF";
      const auto value = static_cast<unsigned char>(byte);
      out.append({'%', kDigits[value >> 4U], kDigits[value & 0xFU]});
    }

    // `text` is valid UTF-8. A backslash is a slash to some programs and not to others, and a % that starts no code is
    // one that was meant to be seen.
    std::string withUnseenEncoded(std::string_view text) {
      std::string out;
      out.reserve(text.size());
      const char* const end = text.data() + text.size();
      const auto digit = [&](const char* at) { return at < end && g_ascii_isxdigit(*at) != FALSE; };
      for (const char* at = text.data(); at < end;) {
        const char* const next = g_utf8_next_char(at);
        const std::string_view character(at, next);
        const bool shown = character.size() > 1 ? seen(g_utf8_get_char(at))
            : *at == '%'                        ? digit(at + 1) && digit(at + 2)
                                                : *at != '\\' && *at != ' ';
        if (shown) {
          out += character;
        } else {
          for (const char byte : character) {
            addCode(out, byte);
          }
        }
        at = next;
      }
      return out;
    }

    // The name a host is looked up by, in ASCII, or none when it has no such name or is written with codes. A letter
    // can become a slash or an @ on the way there, so what comes out is looked at, not what went in.
    std::optional<std::string> plainHost(std::string_view host) {
      std::string name = withUnseenEncoded(host);
      if (g_hostname_is_non_ascii(name.c_str()) != FALSE) {
        const Text plain(g_hostname_to_ascii(name.c_str()));
        name = plain ? plain.get() : "";
      }
      const auto usual = [](char c) { return g_ascii_isalnum(c) != FALSE || std::string_view(".-_").contains(c); };
      return !name.empty() && std::ranges::all_of(name, usual) ? std::optional(std::move(name)) : std::nullopt;
    }

    std::optional<std::string> webAddress(std::string address) {
      const auto from = address.find("//") + 2;
      const auto until = std::min(address.find_first_of("/?#", from), address.size());
      const auto authority = std::string_view(address).substr(from, until - from);
      const auto user = authority.find('@'); // where GLib ends it; a second one is read in two ways, and is in no host
      const auto start = user == std::string_view::npos ? 0 : user + 1;
      if (const auto numbers = authority.substr(start); numbers.starts_with('[')) {
        // An address in numbers was read as one, but for the name of a network after a %.
        const auto end = numbers.find(']');
        const auto usual = [](char c) { return g_ascii_isalnum(c) != FALSE || std::string_view(":.%-_").contains(c); };
        return std::ranges::all_of(numbers.substr(1, end - 1), usual) ? std::optional(std::move(address))
                                                                      : std::nullopt;
      }
      const auto host = authority.substr(start, authority.find(':', start) - start);
      const auto name = plainHost(host);
      if (!name) {
        return std::nullopt;
      }
      address.replace(from + start, host.size(), *name);
      return address;
    }

    std::optional<std::string> mailAddress(const char* path) {
      const Text plain(g_uri_unescape_string(path, nullptr));
      const std::string_view address(plain ? plain.get() : "");
      const auto at = std::min(address.rfind('@'), address.size());
      const auto name = address.substr(0, at);
      const auto usual = [](char c) { return g_ascii_isalnum(c) != FALSE || std::string_view(".+-_=~'").contains(c); };
      if (name.empty()
          || at == address.size()
          || !std::ranges::all_of(name, usual)
          || g_utf8_validate(address.data(), static_cast<gssize>(address.size()), nullptr) == FALSE) {
        return std::nullopt;
      }
      const auto host = plainHost(address.substr(at + 1));
      return host ? std::optional("mailto:" + std::string(name) + "@" + *host) : std::nullopt;
    }
  } // namespace

  std::optional<std::string> openableAddress(std::string_view target) {
    // Control characters are in no address, and could make one look like another.
    const auto plain = [](unsigned char c) { return c >= 0x20U && c != 0x7FU; };
    if (target.empty() || target.size() > kLongest || !std::ranges::all_of(target, plain)) {
      return std::nullopt;
    }
    if (g_utf8_validate(target.data(), static_cast<gssize>(target.size()), nullptr) == FALSE) {
      return std::nullopt;
    }
    std::string address = withUnseenEncoded(target);
    const std::unique_ptr<GUri, UriDeleter> uri(g_uri_parse(address.c_str(), G_URI_FLAGS_ENCODED, nullptr));
    if (!uri) {
      return std::nullopt;
    }
    const std::string_view scheme = g_uri_get_scheme(uri.get()); // in lower case
    if (scheme == "http" || scheme == "https") {
      const char* host = g_uri_get_host(uri.get());
      return host != nullptr && *host != '\0' ? webAddress(std::move(address)) : std::nullopt;
    }
    return scheme == "mailto" ? mailAddress(g_uri_get_path(uri.get())) : std::nullopt;
  }
} // namespace luciole::editing
