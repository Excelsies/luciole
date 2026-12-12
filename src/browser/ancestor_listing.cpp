#include "browser/ancestor_listing.h"

#include "fs/file_query.h"

namespace {
  constexpr std::size_t kLevelEntries = 4096; // entries listed per level
} // namespace

luciole::AncestorListings luciole::listAncestorLevels(const std::vector<Location>& folders, const CancelToken& token) {
  AncestorListings result(folders.size());
  for (std::size_t i = 0; i < folders.size() && !token.cancelled(); ++i) {
    auto& entries = result[i];
    const auto error = enumerateChildren(folders[i], token, [&entries](const ChildInfo& child) {
      entries.push_back({
          .name = child.name,
          .folder = child.type == FileType::Directory,
          .hidden = child.name.starts_with('.'),
          .backup = child.name.ends_with('~') && child.type != FileType::Directory,
      });
      return entries.size() < kLevelEntries;
    });
    if (error) {
      entries.clear();
    }
  }
  return result;
}
