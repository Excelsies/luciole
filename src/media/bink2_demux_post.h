#pragma once

#include "media/bink2_demux_state.h"

#include <gst/gst.h>
#include <string>

namespace luciole::media::bink2 {
  // An error of the demuxer, posted on the bus of the pipeline itself. Decodebin drops an error that comes while it is
  // still plugging the demuxer, which a file that is refused or damaged at its start makes happen now and then, and
  // the file would never say that it cannot be played. Without a pipeline above it, the element posts it as usual.
  void postError(Demux& demux, gint code, const std::string& text, const char* debug = nullptr);
} // namespace luciole::media::bink2
