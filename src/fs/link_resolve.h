#pragma once

#include "fs/cancel_token.h"
#include "fs/directory_entries.h"
#include "fs/location.h"

#include <cstdint>

namespace luciole {
  // What a symbolic link's final target is.
  enum class LinkEnd : std::uint8_t {
    File,        // a regular file
    NotFile,     // a folder, pipe, socket or device
    Missing,     // nothing is there, or a folder in the way is a file
    Loop,        // the links lead back to themselves, or through more links than the system follows
    Unreachable, // the system refused, or the target changed while it was resolved
  };

  // The file a target was when it was resolved: the system's device and inode, size and times.
  struct LinkStamp {
    std::uint64_t device = 0;
    std::uint64_t inode = 0;
    std::uint64_t size = 0;
    std::int64_t modifiedSeconds = 0;
    std::int64_t modifiedNanoseconds = 0;
    std::int64_t changedSeconds = 0;
    std::int64_t changedNanoseconds = 0;
    bool operator==(const LinkStamp&) const = default;
  };

  struct ResolvedLink {
    LinkEnd end = LinkEnd::Missing;
    // For File: the target as a regular file named by its own name at its resolved path, with the type, size, date,
    // identity and change time the system reports for it.
    DirectoryEntry target = {};
    LinkStamp stamp = {};
  };

  // Resolves the local symbolic link at `link` once, by the system's own resolution, which follows a chain to its end
  // and stops at the kernel's limit of links; nothing is read from the target but its facts. Throws a FileError
  // (InvalidArgument) for a location that is not native, as readUserFile's. Blocking: call on a worker.
  ResolvedLink resolveLink(const Location& link, const CancelToken& token);

  // The target is still the file that was resolved, by its stamp. A target that is gone is not. Blocking.
  bool linkTargetUnchanged(const ResolvedLink& resolved);
} // namespace luciole
