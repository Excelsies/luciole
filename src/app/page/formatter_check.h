#pragma once

#include <string_view>

namespace luciole {
  // Whether nearly nothing of `given` is in `output`, so that `output` cannot be the same text laid out anew: some
  // programs print what they did and end with 0. Counted are the different words. A formatter moves them, and changes
  // what is around them and their case, but it keeps them. Fewer than 20 different words tell nothing, and the answer
  // is no. Both are UTF-8.
  bool nearlyAllGone(std::string_view given, std::string_view output);
} // namespace luciole
