#include "media/error_words.h"

#include "i18n/i18n.h"
#include "media/bink2_demux.h"
#include "media/gstreamer_runtime.h"

#include <gst/gst.h>

namespace luciole::media {
  namespace {
    std::string streamWords(gint code) {
      switch (code) {
      case GST_STREAM_ERROR_TYPE_NOT_FOUND:
      case GST_STREAM_ERROR_WRONG_TYPE:
        return i18n::tr("media.error-words.this-file-is-not-media-file-this");
      case GST_STREAM_ERROR_CODEC_NOT_FOUND:
        return i18n::tr("media.error-words.this-file-uses-format-this-build-cannot");
      case GST_STREAM_ERROR_DECODE:
      case GST_STREAM_ERROR_DEMUX:
      case GST_STREAM_ERROR_FORMAT:
      case GST_STREAM_ERROR_FAILED:
        return i18n::tr("media.error-words.this-file-is-damaged-or-none-of");
      default:
        return i18n::tr(kCannotPlayKey);
      }
    }

    std::string resourceWords(const GError& error) {
      switch (error.code) {
      case GST_RESOURCE_ERROR_NOT_FOUND:
      case GST_RESOURCE_ERROR_OPEN_READ:
      case GST_RESOURCE_ERROR_READ:
      case GST_RESOURCE_ERROR_SEEK:
      case GST_RESOURCE_ERROR_BUSY:
        return i18n::tr("media.error-words.this-file-could-not-be-read");
      case GST_RESOURCE_ERROR_NOT_AUTHORIZED:
        // The refusal of a network source carries its own sentence; any other source refusing access is a file the
        // user may not read.
        return error.message != nullptr && i18n::tr(kLocalOnlyKey) == error.message
            ? i18n::tr(kLocalOnlyKey)
            : i18n::tr("media.error-words.this-file-could-not-be-opened-you");
      case GST_RESOURCE_ERROR_OPEN_WRITE:
      case GST_RESOURCE_ERROR_NO_SPACE_LEFT:
        return i18n::tr("media.error-words.sound-or-video-output-could-not-be");
      default:
        return i18n::tr(kCannotPlayKey);
      }
    }
  } // namespace

  namespace {
    bool ownElement(const GstObject* source) {
      if (source == nullptr || !GST_IS_ELEMENT(source)) {
        return false;
      }
      GstElementFactory* factory = gst_element_get_factory(GST_ELEMENT(const_cast<GstObject*>(source)));
      return factory != nullptr
          && g_strcmp0(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)), bink2::kDemuxName) == 0;
    }
  } // namespace

  std::string playbackErrorWords(const GError* error, const GstObject* source) {
    if (error == nullptr) {
      return i18n::tr(kCannotPlayKey);
    }
    if (ownElement(source) && error->message != nullptr) {
      return error->message;
    }
    g_debug("[media] playback error %s: %s", g_quark_to_string(error->domain), error->message);
    if (error->domain == GST_STREAM_ERROR) {
      return streamWords(error->code);
    }
    if (error->domain == GST_RESOURCE_ERROR) {
      return resourceWords(*error);
    }
    if (error->domain == GST_CORE_ERROR && error->code == GST_CORE_ERROR_MISSING_PLUGIN) {
      return i18n::tr("media.error-words.this-file-needs-decoder-that-is-not");
    }
    return i18n::tr(kCannotPlayKey);
  }
} // namespace luciole::media
