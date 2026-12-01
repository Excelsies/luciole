#include "media/missing_plugin.h"

#include "i18n/i18n.h"

#include <format>
#include <string_view>

namespace luciole::media {
  namespace {
    // A description GStreamer writes for a codec it has a name for has no slash; one built from the media type has.
    bool named(std::string_view description) { return !description.empty() && !description.contains('/'); }

    // The four-character code or codec id the caps carry; empty when they carry none.
    std::string codecCode(const GstStructure& caps) {
      for (const char* field : {"fourcc", "codec-id"}) {
        if (const char* text = gst_structure_get_string(&caps, field)) {
          return text;
        }
      }
      return {};
    }
  } // namespace

  namespace {
    std::optional<std::string> describe(const GstStructure& structure, bool note);
  }

  std::optional<std::string> missingPluginSentence(const GstStructure& structure) { return describe(structure, false); }

  std::optional<std::string> missingPictureNote(const GstStructure& structure) { return describe(structure, true); }

  namespace {
    std::optional<std::string> describe(const GstStructure& structure, bool note) {
      const char* type = gst_structure_get_string(&structure, "type");
      if (std::string_view(gst_structure_get_name(&structure)) != "missing-plugin"
          || type == nullptr
          || std::string_view(type) != "decoder") {
        return std::nullopt;
      }
      const char* description = gst_structure_get_string(&structure, "name");
      if (description != nullptr && named(description)) {
        if (note) {
          // Only a video decoder is a picture that is not shown; the caps say which kind it is.
          GstCaps* detail = nullptr;
          gst_structure_get(&structure, "detail", GST_TYPE_CAPS, &detail, nullptr);
          const bool video = detail != nullptr
              && gst_caps_get_size(detail) > 0
              && std::string_view(gst_structure_get_name(gst_caps_get_structure(detail, 0))).starts_with("video/");
          if (detail != nullptr) {
            gst_caps_unref(detail);
          }
          if (!video) {
            return std::nullopt;
          }
          return i18n::tr("media.missing-plugin.picture-not-shown-description-missing", "description", description);
        }
        return i18n::tr("media.missing-plugin.description-missing-cannot-be-played", "description", description);
      }
      GstCaps* caps = nullptr;
      gst_structure_get(&structure, "detail", GST_TYPE_CAPS, &caps, nullptr);
      const GstStructure* first =
          caps != nullptr && gst_caps_get_size(caps) > 0 ? gst_caps_get_structure(caps, 0) : nullptr;
      const std::string_view media = first != nullptr ? gst_structure_get_name(first) : "";
      // "video/x-unknown-fourcc" is what some demuxers say of a codec they cannot tell video from audio for.
      enum class Kind : std::uint8_t { Other, Plain, Video, Audio };
      const Kind kind = media.ends_with("-fourcc") ? Kind::Plain
          : media.starts_with("video/")            ? Kind::Video
          : media.starts_with("audio/")            ? Kind::Audio
                                                   : Kind::Other;
      const std::string code = first != nullptr ? codecCode(*first) : std::string();
      if (caps != nullptr) {
        gst_caps_unref(caps);
      }
      if (note) {
        if (kind != Kind::Video) {
          return std::nullopt;
        }
        return code.empty() ? i18n::tr("media.missing-plugin.picture-not-shown-video-format")
                            : i18n::tr("media.missing-plugin.picture-not-shown-video-format-code", "code", code);
      }
      if (kind == Kind::Other) {
        return i18n::tr("media.missing-plugin.not-in-a-format-this-build-can-play");
      }
      const bool coded = !code.empty();
      switch (kind) {
      case Kind::Video:
        return coded ? i18n::tr("media.missing-plugin.uses-a-video-format-code", "code", code)
                     : i18n::tr("media.missing-plugin.uses-a-video-format");
      case Kind::Audio:
        return coded ? i18n::tr("media.missing-plugin.uses-an-audio-format-code", "code", code)
                     : i18n::tr("media.missing-plugin.uses-an-audio-format");
      case Kind::Plain:
      case Kind::Other:
        break;
      }
      return coded ? i18n::tr("media.missing-plugin.uses-a-format-code", "code", code)
                   : i18n::tr("media.missing-plugin.uses-a-format");
    }
  } // namespace
} // namespace luciole::media
