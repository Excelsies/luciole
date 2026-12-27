#pragma once

#include "render/core/color.h"

#include <span>

namespace luciole {
  // Mixes in Oklab, a perceptually even space, so equal steps look equal in every hue and brightness. t in [0,1]
  // runs from a to b; the result is opaque.
  Color mixOklab(const Color& a, const Color& b, float t);
  // Moves the hue of base by turns (1.0 is a full circle) and scales its chroma, in Oklch at the same lightness;
  // chroma is reduced where needed to stay inside sRGB. The result is opaque.
  Color rotateHue(const Color& base, float turns, float chromaScale);
  // WCAG contrast ratio of two colors, from 1 to 21; alpha is ignored.
  float contrastRatio(const Color& a, const Color& b);
  // `color`, moved toward `plain`, the color of ordinary text, until it can be read on each color `behind` it: until
  // its contrast there is the 4.5 that WCAG 2 asks of text. `plain` itself when nothing before it does.
  Color readableColor(const Color& color, const Color& plain, std::span<const Color> behind);
  // Of what stands on a marked row, whose background is PrimaryContainer: what is readable there in every palette.
  struct MarkedColors {
    Color text;
    Color quiet;
    Color accent;
  };
  MarkedColors markedColors();
  // Distance of two colors in Oklab.
  float oklabDistance(const Color& a, const Color& b);
} // namespace luciole
