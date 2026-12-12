#include "browser/ancestor_listing.h"

#include "fs/file_query.h"
#include "fs/listing_hidden.h"
#include "fs/native_listing.h"
#include "fs/posix_fd.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
  constexpr std::size_t kLevelEntries = 4096; // entries listed per level
} // namespace

luciole::AncestorListings luciole::listAncestorLevels(const std::vector<Location>& folders, const CancelToken& token) {
  AncestorListings result(folders.size());
  for (std::size_t i = 0; i < folders.size() && !token.cancelled(); ++i) {
    // The folder is read as the walk reads it: its .hidden file once, and a mount root's lost+found by its owner. A
    // level that is not a local folder, or cannot be opened, gives no entries.
    const auto path = folders[i].nativePath();
    if (!path) {
      continue;
    }
    const Fd folder(::open(path->c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    struct stat info{};
    if (!folder.valid() || ::fstat(folder.get(), &info) != 0) {
      continue;
    }
    const auto listed = readHiddenNames(folder.get());
    auto& entries = result[i];
    const auto error = enumerateChildren(folders[i], token, [&](const ChildInfo& child) {
      // The entry's own type: a link to a folder is no folder, so its tilde makes a backup, as the walk reads it.
      struct stat value{};
      const bool tilde = child.name.ends_with('~');
      if ((tilde || child.name == kLostFound)
          && ::fstatat(folder.get(), child.name.c_str(), &value, AT_SYMLINK_NOFOLLOW) != 0) {
        value = {};
      }
      entries.push_back({
          .name = child.name,
          .folder = child.type == FileType::Directory,
          .hidden = hiddenByName(child.name, listed) || lostFoundHidden(folder.get(), info, child.name, value),
          .backup = tilde && !S_ISDIR(value.st_mode),
      });
      return entries.size() < kLevelEntries;
    });
    if (error) {
      entries.clear();
    }
  }
  return result;
}
