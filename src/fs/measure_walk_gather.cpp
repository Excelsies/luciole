#include "fs/measure_totals.h"
#include "fs/measure_walk_records.h"
#include "fs/measure_walk_state.h"
#include "fs/native_listing.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <sys/stat.h>

using luciole::measure_totals::add;
using luciole::measure_totals::blockBytes;

luciole::measure_walk::Acc& luciole::measure_walk::accOf(Worker& worker, std::uint32_t record) {
  if (worker.last == nullptr || worker.lastRecord != record) {
    auto slot = worker.slots.find(record);
    if (slot == worker.slots.end()) {
      worker.accs.push_back({.record = record, .acc = {}});
      slot = worker.slots.emplace(record, worker.accs.size() - 1).first;
    }
    worker.last = &worker.accs[slot->second].acc;
    worker.lastRecord = record;
  }
  return *worker.last;
}

static_assert(luciole::measure_walk::Records::kMost < luciole::measure_walk::kRecordLimit);

void luciole::measure_walk::addFile(
    Worker& worker, Acc& acc, const FolderTask& listed, std::string_view name, const struct stat& value,
    std::uint32_t fileCap
) {
  const auto kind = S_ISLNK(value.st_mode) ? LinkKind::Symlink
      : S_ISREG(value.st_mode)             ? LinkKind::Regular
                                           : LinkKind::Special;
  const bool sized = S_ISREG(value.st_mode) || S_ISLNK(value.st_mode);
  const std::uint64_t apparent = sized ? static_cast<std::uint64_t>(std::max<off_t>(value.st_size, 0)) : 0;
  const auto allocated = blockBytes(static_cast<std::uint64_t>(value.st_blocks));
  const std::int64_t modified = value.st_mtim.tv_sec;
  acc.below.newest = std::max(acc.below.newest, modified);
  if (value.st_nlink > 1) {
    acc.linked = true;
    LinkName link{.inode = value.st_ino, .apparentBytes = apparent, .allocatedBytes = allocated};
    link.record = listed.node;
    link.kind = static_cast<std::uint32_t>(kind);
    if (listed.path.empty()) {
      worker.links.addDirect(link, name, modified, S_ISLNK(value.st_mode));
    } else {
      worker.links.add(link);
    }
    return;
  }
  acc.below.apparentBytes = add(acc.below.apparentBytes, apparent);
  acc.below.allocatedBytes = add(acc.below.allocatedBytes, allocated);
  acc.below.files = add(acc.below.files, 1);
  acc.kinds.links = add(acc.kinds.links, kind == LinkKind::Symlink ? 1 : 0);
  acc.kinds.special = add(acc.kinds.special, kind == LinkKind::Special ? 1 : 0);
  if (listed.path.empty()) {
    offer(
        acc,
        {.name = std::string(name),
         .apparentBytes = apparent,
         .allocatedBytes = allocated,
         .modified = modified,
         .hidden = name.starts_with('.'),
         .symlink = S_ISLNK(value.st_mode)},
        fileCap
    );
  }
}

namespace {
  // The folder is a mount root: its parent is on another device. Only a folder the walk's root can be.
  bool mountRoot(int folder, const struct stat& info) {
    struct stat parent{};
    return ::fstatat(folder, "..", &parent, 0) == 0 && parent.st_dev != info.st_dev;
  }
} // namespace

luciole::MeasureNames luciole::measure_walk::nameCounters(
    Worker& worker, std::uint32_t record, int folder, const struct stat& info, std::string_view name,
    const struct stat& value
) {
  if (worker.hiddenNames.record != record) {
    worker.hiddenNames = {.record = record, .names = readHiddenNames(folder)};
  }
  // The same tests as the listing, as countFolderItems() makes them.
  const bool hidden = name.starts_with('.')
      || (!worker.hiddenNames.names.empty() && worker.hiddenNames.names.contains(std::string(name)))
      || (name == "lost+found"
          && S_ISDIR(value.st_mode)
          && value.st_uid == 0
          && value.st_gid == 0
          && mountRoot(folder, info));
  const bool backup = name.ends_with('~') && !S_ISDIR(value.st_mode);
  return {.hidden = hidden ? 1U : 0U, .backups = backup ? 1U : 0U, .hiddenBackups = hidden && backup ? 1U : 0U};
}
