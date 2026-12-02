#include "fs/measure_link_store.h"

#include <cstring>
#include <new>
#include <sys/mman.h>

namespace luciole::measure_walk {
  void* mapChunk() {
    void* chunk = ::mmap(nullptr, kChunkBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (chunk == MAP_FAILED) {
      throw std::bad_alloc();
    }
    return chunk;
  }

  void unmapChunk(void* chunk) noexcept {
    // The chunk was mapped by mapChunk and is unmapped once; there is nothing to do when the system refuses.
    [[maybe_unused]] const int result = ::munmap(chunk, kChunkBytes);
  }

  void LinkStore::addDirect(LinkName name, std::string_view value, std::int64_t modified, bool symlink) {
    const auto at = value.empty() ? 0 : text.reserve(value.size());
    if (!value.empty()) {
      std::memcpy(&text.at(at), value.data(), value.size());
    }
    name.direct = static_cast<std::uint32_t>(directs.push(
        {.modified = modified,
         .textAt = static_cast<std::uint32_t>(at),
         .length = static_cast<std::uint32_t>(value.size()),
         .symlink = symlink}
    ));
    names.push(name);
  }

  std::string_view LinkStore::textOf(const DirectName& direct) const {
    return direct.length == 0 ? std::string_view() : std::string_view(&text.at(direct.textAt), direct.length);
  }
} // namespace luciole::measure_walk
