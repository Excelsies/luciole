#pragma once

#include <string_view>

namespace luciole {
  // Whether a file may go to the readers of the picture type its name gave it. A file the system types text/plain whose
  // name gave it a picture type (a PAM, FITS or MIFF picture can be text to the system), and a file under a name that
  // is a picture's only with the signature (.fit), must show that format's signature in its first bytes, read from
  // `fd`; a text file under such a name, or an activity file under .fit, does not, and no helper is started for it.
  // Every other file answers as the type says: true for the first, false for an unreadable one.
  bool
  namedPictureHeadFits(int fd, std::string_view systemType, std::string_view fileName, std::string_view pictureType);
} // namespace luciole
