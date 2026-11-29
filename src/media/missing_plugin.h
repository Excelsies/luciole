#pragma once

#include <gst/gst.h>
#include <optional>
#include <string>

namespace luciole::media {
  // The sentence for a missing-plugin message GStreamer posted: "The AV1 decoder is not installed, so this file cannot
  // be played." when GStreamer names the decoder or demuxer; otherwise, for a codec it can only call by its media type,
  // "This file uses a video format (ULY0) that this build cannot decode." with the codec's four-character code when it
  // gives one. None for any other structure, or a plugin of another kind than a decoder.
  std::optional<std::string> missingPluginSentence(const GstStructure& structure);
} // namespace luciole::media
