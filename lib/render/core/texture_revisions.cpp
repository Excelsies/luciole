#include "render/core/texture_revisions.h"

#include <unordered_map>

namespace {

  std::unordered_map<std::uint32_t, std::uint64_t>& revisions() {
    static std::unordered_map<std::uint32_t, std::uint64_t> map;
    return map;
  }

} // namespace

void texture_revisions::changed(TextureId texture) {
  static std::uint64_t next = 0;
  revisions()[texture.value()] = ++next;
}

void texture_revisions::gone(TextureId texture) noexcept { revisions().erase(texture.value()); }

std::uint64_t texture_revisions::of(TextureId texture) noexcept {
  const auto it = revisions().find(texture.value());
  return it != revisions().end() ? it->second : 0;
}
