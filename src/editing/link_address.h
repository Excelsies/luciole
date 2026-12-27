#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace luciole::editing {
  // The address to open for a link's target in a document, or none for one that is not to be opened. A document may
  // come from anywhere, so only a web page and a mail address count: no file, no program and no path. A mail address
  // comes without the fields a link may add, which can name files to attach, and only as plain letters, digits and
  // the usual marks.
  //
  // What comes back is what to show, too: a character that is not seen, turns the direction of the text or looks blank
  // is written as its %-code, as is a % that starts none, and the name of the host in the letters it is looked up by
  // (xn--...). A name that is more than letters, digits, dots, hyphens and underscores then is none.
  std::optional<std::string> openableAddress(std::string_view target);
} // namespace luciole::editing
