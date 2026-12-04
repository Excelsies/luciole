#pragma once

#include <expected>
#include <string>
#include <string_view>

namespace luciole {
  // The converter name of the encoding the detector takes `sample` to be; empty when it names none or only ASCII.
  // The build with no detector always answers empty. The error is the detector's failure.
  std::expected<std::string, std::string> detectedCharset(std::string_view sample);
} // namespace luciole
