#include "ui/workbench/atlas_texts.h"

#include "i18n/i18n.h"

#include <array>

namespace luciole {
  std::string atlasButtonTip(std::size_t index) {
    constexpr std::array<const char*, kAtlasButtonCount> kKeys{
        "ui.atlas-part.zoom-in", "ui.atlas-part.zoom-out", "ui.atlas-part.recenter"
    };
    // The caller checks the index against kAtlasButtonCount; a wrong one throws.
    return i18n::tr(kKeys.at(index));
  }
} // namespace luciole
