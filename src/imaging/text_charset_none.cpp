#include "imaging/text_charset.h"
#include "imaging/text_charset_detect.h"

namespace luciole {
  bool charsetDetectionAvailable() { return false; }

  std::expected<std::string, std::string> detectedCharset(std::string_view /*sample*/) { return std::string(); }
} // namespace luciole
