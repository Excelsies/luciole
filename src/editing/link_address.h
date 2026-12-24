#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace luciole::editing {
  // The address to open for a link's target in a document, or none for one that is not to be opened. A document may
  // come from anywhere, so only a web page and a mail address count: no file, no program and no path. A mail address
  // comes without the fields a link may add, which can name files to attach.
  std::optional<std::string> openableAddress(std::string_view target);
} // namespace luciole::editing
