#pragma once

#include <expected>
#include <string>
#include <string_view>

namespace luciole {
  // Whether a file may go to the readers of the picture type its name gave it, judged by its first bytes, which are
  // read from `fd`.
  //
  // The first bytes are looked at in two cases: the system calls the file plain text although its name is a picture's
  // (a PAM, FITS or MIFF picture can look like text), or the name is a picture's only with the signature (.fit, which
  // Garmin activity files share). Then the file must start with that format's signature; a text file under such a
  // name, or an activity file under .fit, answers false, and no helper is started for it. Every other file answers
  // true, whatever its bytes.
  //
  // A read that fails is an error (an unreadable picture), not an answer of false.
  std::expected<bool, std::string>
  namedPictureHeadFits(int fd, std::string_view systemType, std::string_view fileName, std::string_view pictureType);
} // namespace luciole
