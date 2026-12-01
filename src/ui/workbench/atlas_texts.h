#pragma once

#include <cstddef>
#include <string>

namespace luciole {
  // The Atlas's buttons, in the order of their roles: zoom in, zoom out, recenter.
  inline constexpr std::size_t kAtlasButtonCount = 3;

  // The tooltip of button `index`, which must be below kAtlasButtonCount (std::out_of_range otherwise).
  std::string atlasButtonTip(std::size_t index);
} // namespace luciole
