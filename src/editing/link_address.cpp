#include "editing/link_address.h"

#include <algorithm>
#include <cstddef>
#include <glib.h>
#include <memory>

namespace luciole::editing {
  namespace {
    constexpr std::size_t kLongest = 2048;

    struct UriDeleter {
      void operator()(GUri* uri) const { g_uri_unref(uri); }
    };
  } // namespace

  std::optional<std::string> openableAddress(std::string_view target) {
    // Blanks and control characters are in no address, and could make one look like another.
    const auto plain = [](unsigned char c) { return c > 0x20U && c != 0x7FU; };
    if (target.empty() || target.size() > kLongest || !std::ranges::all_of(target, plain)) {
      return std::nullopt;
    }
    std::string address(target);
    const std::unique_ptr<GUri, UriDeleter> uri(g_uri_parse(address.c_str(), G_URI_FLAGS_ENCODED, nullptr));
    if (!uri) {
      return std::nullopt;
    }
    const std::string_view scheme = g_uri_get_scheme(uri.get()); // in lower case
    if (scheme == "http" || scheme == "https") {
      const char* host = g_uri_get_host(uri.get());
      return host != nullptr && *host != '\0' ? std::optional(std::move(address)) : std::nullopt;
    }
    const std::string_view path = g_uri_get_path(uri.get());
    if (scheme == "mailto" && path.contains('@') && !path.starts_with('/')) {
      return "mailto:" + std::string(path);
    }
    return std::nullopt;
  }
} // namespace luciole::editing
