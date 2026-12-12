#include "thumbnails/text_route.h"

#include "formats/file_kind.h"
#include "fs/file_metadata.h"
#include "imaging/own_picture_type.h"
#include "model/private_key.h"
#include "thumbnails/font_facts.h"
#include "thumbnails/named_media.h"

#include <algorithm>
#include <array>
#include <string>

namespace luciole {
  namespace {
    using namespace std::string_view_literals;

    // What GIO reports when nothing names the type.
    constexpr auto kUnknownTypes = std::array{""sv, "application/octet-stream"sv, "application/x-zerosize"sv};

    // Playlists, which the system types as audio though they hold text.
    constexpr auto kPlaylistTypes = std::array{
        "audio/x-mpegurl"sv,
        "audio/mpegurl"sv,
        "audio/x-scpls"sv,
        "audio/x-ms-asx"sv,
        "application/vnd.apple.mpegurl"sv,
    };

    constexpr auto kBinaryTypes = std::array{
        "application/x-executable"sv, "application/x-pie-executable"sv,
        "application/x-sharedlib"sv,  "application/x-object"sv,
        "application/rtf"sv,          "application/x-sqlite3"sv,
    };
    constexpr auto kBinaryPrefixes = std::array{"application/vnd."sv, "application/x-font"sv, "font/"sv, "inode/"sv};

    bool listed(std::span<const std::string_view> types, std::string_view type) {
      return std::ranges::find(types, type) != types.end();
    }

    bool mediaType(std::string_view type) {
      return type.starts_with("image/") || type.starts_with("video/") || type.starts_with("audio/");
    }
  } // namespace

  bool knownBinaryContentType(std::string_view type) {
    return listed(kBinaryTypes, type)
        || isFontContentType(type)
        || std::ranges::any_of(kBinaryPrefixes, [&](std::string_view prefix) { return type.starts_with(prefix); });
  }

  bool readsAsText(std::string_view name, std::string_view contentType) {
    const auto route = textRoute(name, contentType);
    return route == TextRoute::Text || (route == TextRoute::Unknown && !ownPictureType(contentType, name));
  }

  TextRoute textRoute(std::string_view name, std::string_view contentType) {
    if (listed(kPlaylistTypes, contentType)) {
      return TextRoute::Text;
    }
    if (mediaType(contentType)
        || contentType == "application/pdf"
        || namedMedia(contentType, name) != NamedMedia::None) {
      return TextRoute::Other;
    }
    if (formats::fileKind(name).content == formats::ContentKind::Text || isTextContentType(contentType)) {
      return TextRoute::Text;
    }
    // The system calls some binary types a kind of plain text (RTF), so the known binaries are told apart first.
    if (!knownBinaryContentType(contentType) && contentTypeIsText(std::string(contentType))) {
      return TextRoute::Text;
    }
    return listed(kUnknownTypes, contentType) ? TextRoute::Unknown : TextRoute::Other;
  }
} // namespace luciole
