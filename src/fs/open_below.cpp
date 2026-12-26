#include "fs/open_below.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>

namespace luciole {
  std::expected<Fd, int> openBelow(int folder, const std::string& name, int flags) {
    flags |= O_NOFOLLOW | O_CLOEXEC;
    struct open_how how{};
    how.flags = static_cast<std::uint64_t>(flags);
    how.resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS;
    if (Fd file(static_cast<int>(::syscall(SYS_openat2, folder, name.c_str(), &how, sizeof(how)))); file.valid()) {
      return file;
    }
    if (errno != ENOSYS && errno != EPERM) {
      return std::unexpected(errno);
    }
    // Where that call is not there or not allowed, step by step.
    Fd at;
    for (std::size_t start = 0;;) {
      const auto end = std::min(name.find('/', start), name.size());
      const auto part = name.substr(start, end - start);
      if (part.empty() || part == "..") {
        return std::unexpected(ENOENT);
      }
      const bool last = end == name.size();
      constexpr int kFolder = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
      Fd next(::openat(at.valid() ? at.get() : folder, part.c_str(), last ? flags : kFolder));
      if (!next.valid()) {
        return std::unexpected(errno);
      }
      if (last) {
        return next;
      }
      at = std::move(next);
      start = end + 1;
    }
  }

  bool saysNotThere(int error) {
    return error == ENOENT || error == ENOTDIR || error == ELOOP || error == EXDEV || error == ENXIO;
  }
} // namespace luciole
