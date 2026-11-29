#include "media/missing_plugin.h"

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
          return std::format("The picture is not shown: the {} is not installed.", description);
        }
        return std::format("The {} is not installed, so this file cannot be played.", description);
      }
      GstCaps* caps = nullptr;
      gst_structure_get(&structure, "detail", GST_TYPE_CAPS, &caps, nullptr);
      const GstStructure* first =
          caps != nullptr && gst_caps_get_size(caps) > 0 ? gst_caps_get_structure(caps, 0) : nullptr;
      const std::string_view media = first != nullptr ? gst_structure_get_name(first) : "";
      // "video/x-unknown-fourcc" is what some demuxers say of a codec they cannot tell video from audio for.
      std::string kind = media.ends_with("-fourcc") ? "a"
          : media.starts_with("video/")             ? "a video"
          : media.starts_with("audio/")             ? "an audio"
                                                    : "";
      const std::string code = first != nullptr ? codecCode(*first) : std::string();
      if (caps != nullptr) {
        gst_caps_unref(caps);
      }
      if (note) {
        if (kind != "a video") {
          return std::nullopt;
        }
        return std::format(
            "The picture is not shown: this file uses a video format{} that this build cannot decode.",
            code.empty() ? "" : std::format(" ({})", code)
        );
      }
      if (kind.empty()) {
        return "This file is not in a format this build can play.";
      }
      return std::format(
          "This file uses {} format{} that this build cannot decode.", kind,
          code.empty() ? "" : std::format(" ({})", code)
      );
    }
  } // namespace
} // namespace luciole::media
