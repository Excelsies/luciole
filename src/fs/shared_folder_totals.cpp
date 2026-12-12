#include "fs/shared_folder_totals.h"

#include <utility>

namespace {
  std::mutex g_mutex;
  std::shared_ptr<luciole::FolderTotalsSource> g_source;

  std::shared_ptr<luciole::FolderTotalsSource> installed() {
    const std::scoped_lock lock(g_mutex);
    return g_source;
  }
} // namespace

void luciole::installFolderTotalsSource(std::shared_ptr<FolderTotalsSource> source) {
  const std::scoped_lock lock(g_mutex);
  g_source = std::move(source);
}

void luciole::removeFolderTotalsSource(const FolderTotalsSource* source) {
  const std::scoped_lock lock(g_mutex);
  if (g_source.get() == source) {
    g_source.reset();
  }
}

std::optional<luciole::FolderTotalsSnapshot> luciole::detail::sharedFolderTotals(
    std::span<const DirectoryEntry> roots, const CancelToken& token, std::size_t itemLimit,
    const FolderTotalsPublish& publish
) {
  if (roots.size() != 1) {
    return std::nullopt;
  }
  const auto& root = roots.front();
  const auto location = root.location();
  if (root.type != FileType::Directory || root.symlink || !location.isNative() || location.isTrash()) {
    return std::nullopt;
  }
  // The copy keeps the source alive for as long as this call runs in it.
  const auto source = installed();
  if (!source) {
    return std::nullopt;
  }
  auto answer = source->totals(root, itemLimit, token);
  if (answer) {
    publish(*answer);
  }
  return answer;
}

std::optional<luciole::FolderItemCount>
luciole::sharedFolderItems(const DirectoryEntry& folder, FolderItemRules rules) {
  const auto location = folder.location();
  if (folder.type != FileType::Directory || folder.symlink || !location.isNative() || location.isTrash()) {
    return std::nullopt;
  }
  const auto source = installed();
  return source ? source->items(folder, rules) : std::nullopt;
}
