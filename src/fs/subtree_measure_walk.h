#pragma once

#include "fs/cancel_token.h"
#include "fs/file_error.h"
#include "fs/folded_children.h"
#include "fs/hard_links.h"
#include "fs/location.h"
#include "fs/measure_entry_names.h"
#include "fs/measure_kinds.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace luciole {
  inline constexpr std::uint32_t kNoMeasureRecord = 0xFFFFFFFFU;

  // Identity and change times of a directory when it was read.
  struct MeasureStamp {
    std::uint64_t device = 0;
    std::uint64_t inode = 0;
    std::int64_t modifiedSeconds = 0;
    std::int64_t modifiedNanoseconds = 0; // within the second
    std::int64_t changedSeconds = 0;
    std::int64_t changedNanoseconds = 0; // within the second
    bool operator==(const MeasureStamp&) const = default;
  };

  // Everything below a directory, counted as `du <folder>` counts it: a file with several names adds its bytes and one
  // file to every folder that has at least one of its names below it, once to each, however many names lie there; a
  // walk's root counts it once. Sums saturate at the largest value instead of wrapping.
  struct MeasureTotals {
    std::uint64_t apparentBytes = 0;  // sizes of the files and symlinks below
    std::uint64_t allocatedBytes = 0; // blocks of every entry below and of the directory itself
    std::uint64_t files = 0;          // entries below that are not directories
    std::uint64_t items = 0;          // direct entries
    std::int64_t newest = 0;          // newest modification below, the directory's own included, in seconds
    bool operator==(const MeasureTotals&) const = default;
  };

  // What views that divide area among folders use, so that the folders below a folder and its own files add up to the
  // folder. A file with several names is given to one owning name and counts at the folders above that name only. The
  // owner is the name in the record with the lowest number; inside one record, a name in the record's own folder
  // before a name below it, and among those the first by name in byte order. Of several names below one record any one
  // may own, which no total shows.
  struct MeasureOwned {
    std::uint64_t apparentBytes = 0;
    std::uint64_t files = 0;
    bool operator==(const MeasureOwned&) const = default;
  };

  // The part of a record's totals that is files with several names, each once: what `totals` minus this leaves is the
  // files with one name below the folder. Zero in a table handed out while the walk runs and in a record the walk
  // held, which count only files with one name.
  struct MeasureLinked {
    std::uint64_t apparentBytes = 0;
    std::uint64_t allocatedBytes = 0;
    std::uint64_t files = 0;
    bool operator==(const MeasureLinked&) const = default;
  };

  struct MeasureFlags {
    bool partial = false;         // the walk has not finished this directory
    bool unreadable = false;      // opening or reading it failed
    bool otherFilesystem = false; // on another device than the root, or an automount point; never entered
    // A folder on another filesystem lies somewhere below it and was not counted. That alone does not make it a lower
    // bound: the number is exact for the folder's own filesystem.
    bool otherFilesystemBelow = false;
    // Something below it was not counted (stopped, not entered or unreadable): a lower bound. A folder on another
    // filesystem is never entered, so its record is final as made with this set and nothing counted.
    bool truncated = false;
    // Listed and not finished: never entered, or a child of the root the budget or the deadline cut, which keeps only
    // the sums of the files with one name counted below it.
    bool notEntered = false;
    // Set on the root of a walk that left out something in the root itself: its listing was stopped by the deadline,
    // an entry could not be read, or a folder was found changed. No amendment of a child makes it whole.
    bool entriesCut = false;
    bool foldersOmitted = false; // at the detail depth with folders inside, which have no records
    bool hidden = false;         // the name starts with a dot
    bool operator==(const MeasureFlags&) const = default;
  };

  struct MeasureFile {
    std::string name;                 // raw bytes
    std::uint64_t apparentBytes = 0;  // 0 for a name that does not own a hard-linked file
    std::uint64_t allocatedBytes = 0; // 0 for a name that does not own a hard-linked file; file lists feed pictures
    std::int64_t modified = 0;
    bool hidden = false;
    bool symlink = false;
    bool repeatedLink = false; // a name that does not own a hard-linked file: no bytes, not counted as a file
    std::uint64_t inode = 0;   // of a file with more than one name, else 0
  };

  // Entries folded into one piece of a picture: files beyond the file cap, or directories beyond the child cap. A file
  // with several names counts at its owner only, so pieces add up as MeasureOwned does.
  struct MeasureRemainder {
    std::uint64_t count = 0;
    // For folded folders, apparentBytes and files are the sums they own, and allocatedBytes the sum of their
    // `du`-kind totals, which a hard link shared with another folder counts in both. items sums the direct entries
    // of folded directories.
    MeasureTotals totals;
  };

  struct MeasureRecord {
    std::string name; // raw bytes; the root's base name, "/" for the filesystem root
    std::uint32_t parent = kNoMeasureRecord;
    std::uint32_t firstChild = 0; // child records are contiguous
    std::uint32_t childCount = 0;
    std::uint32_t depth = 0;
    MeasureStamp stamp; // zero when the directory was never opened
    MeasureTotals totals;
    MeasureOwned owned;
    MeasureLinked linked;
    MeasureKinds kinds;
    MeasureNames names; // of the direct entries, which `totals.items` counts
    MeasureFlags flags;
    // Largest first, then by name; at most the file cap. Null until the directory is listed, then shared by every
    // copy of the table.
    std::shared_ptr<const std::vector<MeasureFile>> files;
    MeasureRemainder otherFiles;
    MeasureRemainder otherDirectories;
    // Null unless child records were folded into otherDirectories.
    std::shared_ptr<const FoldedChildren> folded;
  };

  struct MeasureTable {
    std::vector<MeasureRecord> records; // records[0] is the root; parents precede children
    std::uint32_t detailDepth = 0;      // the walk's detail depth: records go this many levels below the root
    // Entries examined: the root's own and those below it up to the budget, with those of the tables amended in.
    std::uint64_t entries = 0;
    std::uint64_t unreadable = 0;       // directories at any depth that could not be read
    // Entries whose fstatat failed in a folder the walk could not name, so far. The records of a table handed out while
    // the walk runs are not marked for them: that happens when the walk ends.
    std::uint64_t entryFailures = 0;
    std::uint64_t otherFilesystems = 0; // directories at any depth that were not entered for their device
    bool partial = false;               // handed out while the walk runs
    bool truncated = false;             // the budget, the deadline or the depth limit stopped the walk
    bool cancelled = false;
    // Folders found renamed, replaced or modified while they were listed. A replaced folder is skipped without a
    // trace, so while this is not zero every record is a lower bound.
    std::uint64_t changed = 0;
    // The hard-linked files counted, so a later walk of another folder can leave out the ones counted here. Every one
    // is kept. Below the root the entry budget bounds them; each hard-linked file directly in the root adds its entry
    // (32 bytes) and its name, whatever the budget.
    std::shared_ptr<const HardLinks> hardLinks = nullptr;
    std::optional<FileError> error; // the root could not be measured; records is empty
    // How long the walk ran, from when a worker took it up: not the time it waited in the queue.
    std::chrono::steady_clock::duration took{};
  };

  // The marks of a child record as its compact list entry keeps them.
  std::uint8_t foldedFlagsOf(const MeasureFlags& flags);
  // The compact list of the child records at `indexes`, folded away from `records`.
  std::shared_ptr<const FoldedChildren>
  foldedChildren(const std::vector<MeasureRecord>& records, const std::vector<std::uint32_t>& indexes, bool capped);

  struct MeasureOptions {
    std::uint32_t detailDepth = 3; // records for the root and this many levels below it
    std::uint32_t fileCap = 24;    // largest files kept per record
    std::uint32_t childCap = 512;  // largest child records kept per record
    // Folded children kept by name and size, largest first; the rest are only in the remainder. At 112 bytes and a name
    // each, this many cost 11.2 MB and their names. The entry budget does not bound the root's own folders. While the
    // walk runs each costs about 0.61 KB and its name: a record state (120 bytes), a gathered slot (224), a queued task
    // (240) and the pointers to them. After it, 512 stay as records, `foldedCap` are kept by name and the rest are only
    // counted in the remainder.
    std::uint32_t foldedCap = 100'000;
    // Entries examined below the root before the walk stops; the caller sets it from a setting. The root's own direct
    // entries are all listed and do not count against it, so a walk examines at most the root's entries plus this
    // many. The walker clamps it to its own ceiling, which no tree reaches.
    std::uint64_t entryBudget = std::numeric_limits<std::uint64_t>::max();
    std::uint32_t maxDepth = 128; // deeper directories are counted as items but not entered
    // Names of the root's child folders to leave never entered, for a caller that has their tables and amends them in.
    // Needs a detail depth of at least 1, which gives each a record.
    std::vector<std::string> skip;
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max();
    std::chrono::milliseconds progressInterval{100};
    // A partial table costs time proportional to the records. The next one is handed out no sooner than this many times
    // the cost of the last (building it and the callback) after it ended; 0 leaves only the interval.
    std::uint32_t progressPace = 4;
    CancelToken cancel;
  };

  // Receives a partial table on one of the walk's threads, at most once per progress interval, never sooner than the
  // progress pace allows, and never by two threads at once.
  using MeasureProgress = std::function<void(MeasureTable)>;

  // Blocking; for a worker. Lists on ParallelTreeWalk's threads. Never follows a symlink below the root, never leaves
  // the root's device, and counts each directory once by device and inode. Network and userspace-server filesystems
  // give an Unsupported error. Records are numbered breadth first with each folder's children sorted by name, so a
  // complete walk of a tree gives the same table whichever thread reached what first. A walk the budget, the
  // deadline or a cancellation ends early marks as exact only the folders it finished.
  MeasureTable
  measureSubtree(const Location& root, const MeasureOptions& options, const MeasureProgress& progress = {});

  // Blocking stat of a local directory, following a symlink as the walk's root does; nullopt when it fails.
  std::optional<MeasureStamp> directoryStamp(const Location& folder);
} // namespace luciole
