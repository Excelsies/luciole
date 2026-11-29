#pragma once

#include <glib.h>
#include <string>

namespace luciole::media {
  // The sentence for a playback error GStreamer posted, from its error domain and code; GStreamer's own text goes to
  // the log only. A stream error is a file that is not recognized, one with a format nothing here decodes, or one that
  // is damaged or holds no stream; a resource error is a file that could not be read or an output that could not be
  // used; anything else is the general sentence. A null error is the general sentence too.
  std::string playbackErrorWords(const GError* error);
} // namespace luciole::media
