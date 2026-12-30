#pragma once

#include "render/core/texture_handle.h"

#include <cstdint>

// What each live texture holds, as a number that no other content ever had. GL hands the name of a deleted texture to
// the next one, and an upload can replace the pixels behind a name, so a TextureId alone does not say whether two
// draws sample the same pixels. Main thread only, like the uploads themselves.
namespace texture_revisions {

  // `texture` was created or its pixels changed.
  void changed(TextureId texture);
  // `texture` was deleted.
  void gone(TextureId texture) noexcept;
  // 0 for a texture that no TextureManager uploaded, whose content is not known.
  [[nodiscard]] std::uint64_t of(TextureId texture) noexcept;

} // namespace texture_revisions
