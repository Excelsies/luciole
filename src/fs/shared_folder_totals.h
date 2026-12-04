#pragma once

#include "fs/cancel_token.h"
#include "fs/folder_totals.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

namespace luciole {
  // Where a folder's totals come from when something other than the folder totals walk knows them. The one source
  // installed in the process is asked from the worker thread of FolderTotalsService before it walks.
  class FolderTotalsSource {
  public:
    virtual ~FolderTotalsSource() = default;
    // Worker thread. The totals of `root` for a caller that counts up to `itemLimit` items, or nothing to leave the
    // folder to the walk. Blocks until it has an answer, `token` is cancelled (the answer is then a Cancelled
    // snapshot) or the source is closed (no answer).
    virtual std::optional<FolderTotalsSnapshot>
    totals(const DirectoryEntry& root, std::size_t itemLimit, const CancelToken& token) = 0;
  };

  // The process has one slot. Installing replaces the source; a null source empties the slot. The slot is shared by
  // every FolderTotalsService, so a test that installs a source removes it again.
  void installFolderTotalsSource(std::shared_ptr<FolderTotalsSource> source);
  // Empties the slot when it holds `source`.
  void removeFolderTotalsSource(const FolderTotalsSource* source);

  using FolderTotalsPublish = std::function<void(const FolderTotalsSnapshot&)>;

  namespace detail {
    // Declines unless a source is installed and `roots` is one folder that is not a symlink, is native and is not in
    // the Trash. An answer is handed to `publish` before it is returned.
    std::optional<FolderTotalsSnapshot> sharedFolderTotals(
        std::span<const DirectoryEntry> roots, const CancelToken& token, std::size_t itemLimit,
        const FolderTotalsPublish& publish
    );
  } // namespace detail

  // `slot` is the progress slot of the service: it has a `mutex` and a `value`, which the answer replaces.
  template <class Slot>
  std::optional<FolderTotalsSnapshot> sharedFolderTotals(
      std::span<const DirectoryEntry> roots, const CancelToken& token, std::size_t itemLimit, Slot& slot
  ) {
    return detail::sharedFolderTotals(roots, token, itemLimit, [&slot](const FolderTotalsSnapshot& value) {
      const std::scoped_lock lock(slot.mutex);
      slot.value = value;
    });
  }
} // namespace luciole
