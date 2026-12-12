#pragma once

#include "render/core/color.h"
#include "ui/palette.h"

namespace luciole::test {
  // The global palette with every item state role set to a color of its own, so a test can tell which role a look
  // took; the earlier palette returns when it goes out of scope.
  class StatePalette {
  public:
    StatePalette() : m_saved(::palette) {
      ::palette.hover = rgba(0.50F, 0.10F, 0.10F);
      ::palette.onHover = rgba(0.90F, 0.10F, 0.10F);
      ::palette.primaryContainer = rgba(0.10F, 0.50F, 0.10F);
      ::palette.onPrimaryContainer = rgba(0.10F, 0.90F, 0.10F);
      ::palette.secondaryContainer = rgba(0.10F, 0.10F, 0.50F);
      ::palette.onSecondaryContainer = rgba(0.10F, 0.10F, 0.90F);
      ::palette.secondary = rgba(0.70F, 0.70F, 0.10F);
      ::palette.primary = rgba(0.10F, 0.70F, 0.70F);
      ::palette.outlineVariant = rgba(0.30F, 0.30F, 0.30F);
      ::palette.onSurface = rgba(0.95F, 0.95F, 0.95F);
      ::palette.onSurfaceVariant = rgba(0.60F, 0.60F, 0.60F);
    }
    StatePalette(const StatePalette&) = delete;
    StatePalette& operator=(const StatePalette&) = delete;
    ~StatePalette() { ::palette = m_saved; }

  private:
    Palette m_saved;
  };
} // namespace luciole::test
