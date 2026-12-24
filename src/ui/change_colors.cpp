#include "ui/change_colors.h"

#include "ui/color_mix.h"

#include <algorithm>
#include <array>

namespace luciole {
  namespace {
    float apart(ColorRole role, ColorRole from) { return oklabDistance(colorForRole(role), colorForRole(from)); }
  } // namespace

  // The third accent while that is far enough.
  ColorRole addedRole() {
    constexpr float kApart = 0.18F;
    const auto fromRemoved = [](ColorRole role) { return apart(role, ColorRole::Error); };
    if (fromRemoved(ColorRole::Tertiary) >= kApart) {
      return ColorRole::Tertiary;
    }
    return std::ranges::max(std::array{ColorRole::Tertiary, ColorRole::Secondary, ColorRole::Primary}, {}, fromRemoved);
  }

  ColorRole changedRole() {
    const auto nearest = [added = addedRole()](ColorRole role) {
      return std::min(apart(role, ColorRole::Error), apart(role, added));
    };
    return std::ranges::max(std::array{ColorRole::Primary, ColorRole::Secondary, ColorRole::Tertiary}, {}, nearest);
  }

  Color warningColor() {
    constexpr float kTowardYellow = 0.12F; // of the circle of hues
    return rotateHue(colorForRole(ColorRole::Error), kTowardYellow, 1.0F);
  }
} // namespace luciole
