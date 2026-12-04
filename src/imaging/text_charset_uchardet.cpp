#include "i18n/i18n.h"
#include "imaging/text_charset.h"
#include "imaging/text_charset_detect.h"

#include <memory>
#include <uchardet.h>

namespace luciole {
  namespace {
    struct DetectorDeleter {
      void operator()(uchardet_t detector) const noexcept { uchardet_delete(detector); }
    };
  } // namespace

  bool charsetDetectionAvailable() { return true; }

  std::expected<std::string, std::string> detectedCharset(std::string_view sample) {
    const std::unique_ptr<uchardet, DetectorDeleter> detector(uchardet_new());
    if (!detector) {
      return std::unexpected(i18n::tr("imaging.text-charset.the-encoding-detector-could-not-start"));
    }
    if (uchardet_handle_data(detector.get(), sample.data(), sample.size()) != 0) {
      return std::unexpected(i18n::tr("imaging.text-charset.the-encoding-detector-failed-on-this-file"));
    }
    uchardet_data_end(detector.get());
    const std::string_view name = uchardet_get_charset(detector.get());
    return name == "ASCII" ? std::string() : std::string(name);
  }
} // namespace luciole
