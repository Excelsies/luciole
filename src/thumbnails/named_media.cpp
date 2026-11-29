#include "thumbnails/named_media.h"

#include "formats/file_kind.h"
#include "model/private_key.h"

#include <algorithm>
#include <array>

namespace luciole {
  namespace {
    using namespace std::string_view_literals;

    constexpr auto kTextTypes = std::array{
        "application/json"sv,      "application/xml"sv,  "application/yaml"sv,
        "application/x-yaml"sv,    "application/toml"sv, "application/x-shellscript"sv,
        "application/x-desktop"sv, "application/sql"sv,  "application/x-nix"sv,
    };
  } // namespace

  bool isTextContentType(std::string_view type) {
    return type.starts_with("text/")
        || std::ranges::find(kTextTypes, type) != kTextTypes.end()
        || isKeyContentType(type)
        || type.ends_with("+json")
        || type.ends_with("+xml");
  }

  NamedMedia namedMedia(std::string_view type, std::string_view name) {
    if (type == "application/x-zerosize" || type.starts_with("video/") || type.starts_with("audio/")) {
      return NamedMedia::None;
    }
    const bool open = type.empty()
        || type == "application/octet-stream"
        || (type.starts_with("application/") && type != "application/pdf" && !isTextContentType(type));
    if (!open) {
      return NamedMedia::None;
    }
    switch (formats::fileKind(name).content) {
    case formats::ContentKind::Video:
      return NamedMedia::Video;
    case formats::ContentKind::Audio:
      return NamedMedia::Audio;
    default:
      return NamedMedia::None;
    }
  }
} // namespace luciole
