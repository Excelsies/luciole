#pragma once

#include "fs/hard_links.h"
#include "fs/measure_link_store.h"
#include "fs/parallel_tree_walk.h"
#include "fs/subtree_measure_walk.h"
#include "fs/walk_completion.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// What the parallel measure walk gathers and how it becomes a MeasureTable. The walk is in measure_walk.cpp, what it
// adds per entry in measure_walk_gather.cpp, the table in measure_walk_table.cpp.
namespace luciole::measure_walk {
  // How a record's folder ended, stored by its completion; written once.
  enum class Closed : std::uint8_t { Open, Exact, Inexact };

  // One folder at the record depth or above. Immutable after creation, except `closed` (the completion) and `gone`.
  struct RecordState : CompletionSlot {
    std::string name;
    std::uint32_t parent = kNoMeasureRecord;
    std::uint32_t depth = 0;
    MeasureStamp stamp;             // zero for a folder never entered
    std::uint64_t ownAllocated = 0; // the folder's own blocks, as met; 0 for a folder on another filesystem
    std::int64_t ownNewest = 0;     // the folder's own modification time; 0 for a folder on another filesystem
    bool otherFilesystem = false;
    bool tooDeep = false;
    std::atomic<bool> gone{false}; // vanished between listing and opening

    Closed closed() const { return static_cast<Closed>(value.load(std::memory_order_acquire)); }
    void close(Closed how) { value.store(static_cast<std::uint8_t>(how), std::memory_order_release); }
  };

  // What one thread gathered for one record. A folder deeper than the record depth adds into its nearest record's.
  struct Acc {
    MeasureTotals below; // `items` is not used here
    std::uint64_t items = 0;
    MeasureKinds kinds;            // what was met in the record's folder and below, before the linked names settle
    std::uint64_t goneFolders = 0; // folders that vanished, taken out of `kinds.folders`
    std::uint64_t otherFilesystems = 0;
    std::uint64_t goneAllocated = 0;  // blocks of vanished folders, taken out of `below`
    std::uint64_t goneItems = 0;      // entries that vanished, taken out of `items`
    MeasureNames names;               // of the entries counted in `items`
    MeasureNames goneNames;           // of the entries that vanished, taken out of `names`
    MeasureRemainder rest;            // files that did not stay in `largest`
    std::vector<MeasureFile> largest; // a heap whose front is the smallest kept file
    bool entriesCut = false;          // the listing of the root's own folder was stopped by the deadline; not rolled up
    bool cut = false;                 // something below was not counted
    bool otherFilesystemBelow = false; // a folder on another filesystem was met below; not a cut
    bool foldersOmitted = false;
    bool unreadableSelf = false;
    bool linked = false; // a name of a file with several names was met below
  };

  // Keeps `file` among the largest `cap` of `acc`, or adds it to the remainder.
  void offer(Acc& acc, MeasureFile&& file, std::uint32_t cap);
  // Adds `from` into `into`. The files are copied only with `withFiles`.
  void merge(Acc& into, const Acc& from, std::uint32_t cap, bool withFiles);

  // The names in the .hidden file of the folder a thread lists, read again when its entries move to another folder.
  struct HiddenNames {
    std::uint32_t record = kNoMeasureRecord;
    std::unordered_set<std::string> names;
  };

  // One thread's data for one record.
  struct RecordAcc {
    std::uint32_t record = 0;
    Acc acc;
  };
  static_assert(sizeof(RecordAcc) == 224, "the walk's memory figures in MeasureOptions and the architecture notes");
  static_assert(sizeof(MeasureRecord) == 360, "the walk's memory figures in MeasureOptions and the architecture notes");

  // A thread of the walk. Only that thread writes it. While a progress callback exists the thread holds `mutex`
  // whenever it writes `accs`, so a snapshot can read them, a chunk at a time: a deque only grows at its end, and
  // `slots` is read by this thread alone.
  struct Worker : WalkThread {
    std::mutex mutex;
    bool listed = false; // in the walk's list of workers
    std::deque<RecordAcc> accs;
    std::unordered_map<std::uint32_t, std::size_t> slots; // record number to position in `accs`
    LinkStore links; // the names of files with several names, kept until the walk ends
    std::uint32_t lastRecord = kNoMeasureRecord;
    Acc* last = nullptr;
    std::uint32_t sinceCheck = 0;
    HiddenNames hiddenNames;
    // The folders met in the folder this thread is listing, entered once its listing has ended, so every folder is
    // met before any of its siblings is entered. All hold one pin of the listed folder; a folder with a record of its
    // own is given its completion when it is entered. `stashDevice` and `stashInode` name the folder they were met in.
    std::deque<FolderTask> stash;
    dev_t stashDevice = 0;
    ino_t stashInode = 0;
  };

  // The accumulator of `record` on `worker`; consecutive entries of one folder find it without a lookup. The entry is
  // added before its slot, so a throwing push_back leaves no slot past the end.
  Acc& accOf(Worker& worker, std::uint32_t record);

  // Adds a file or other non-folder entry met in `listed` to `acc`: sized into the totals, or its name kept for
  // settling when it is one of several names of a file. Only a name in the record's own folder is offered to the file
  // list, which keeps the largest `fileCap`.
  void addFile(
      Worker& worker, Acc& acc, const FolderTask& listed, std::string_view name, const struct stat& value,
      std::uint32_t fileCap
  );

  // The counters of one name directly in a record's folder `folder` (open, `info` its stat): each 1 when the folder's
  // listing hides the name or marks it a backup. `value` is the entry's lstat.
  MeasureNames nameCounters(
      Worker& worker, std::uint32_t record, int folder, const struct stat& info, std::string_view name,
      const struct stat& value
  );

  // What the walk knew when the table is built.
  struct WalkFacts {
    std::uint64_t entries = 0;
    std::uint64_t changed = 0;
    std::uint64_t entryFailures = 0; // set by buildTable: unreadable entries of folders the walk could not name
    bool limited = false;
    bool cancelled = false;
    bool tooDeep = false;
    bool final = false;
  };

  // What settling the names of files with several names gives, by record number.
  struct Settled {
    std::vector<HardLinkEntry> owners; // one per file, sorted by inode
    std::vector<bool> touched;         // records whose file list got a linked name
    // Empty when the walk met no such name. `counted` has each linked file once in every record with a name of it
    // below, itself included; `owned` has it at the record of its owning name only, before it is rolled up.
    std::vector<MeasureTotals> counted;
    std::vector<MeasureOwned> owned;
    std::vector<MeasureKinds> countedKinds; // the links and special files among `counted`, one set per record
  };

  // Gives each file with several names to one owning name, adds it to the records as the totals and the owned sums
  // say, and offers the names in a record's own folder to that record's file list. `rank` is each record's place in
  // the final table's numbering, kNoMeasureRecord for a folder that vanished: the names of such a record are left out.
  // The workers' names are freed as they are read.
  Settled settleLinks(
      std::span<RecordState* const> records, std::span<const std::uint32_t> rank, std::span<Worker* const> workers,
      std::vector<Acc>& accs, std::uint32_t fileCap
  );

  // The file lists of finished records, shared by every table built from the same walk. Index is the record number.
  using FileLists = std::vector<std::shared_ptr<const std::vector<MeasureFile>>>;

  // Builds the table from the records and what the workers gathered. With `facts.final` the workers' data is moved
  // out and hard-linked names are settled; otherwise it is copied under each worker's mutex, hard-linked names are
  // left out, and the table is partial. The records' completions are read before the workers' data, and
  // `entryFailures` after them, so a record seen closed has its failures counted.
  MeasureTable buildTable(
      std::span<RecordState* const> records, std::span<Worker* const> workers, const MeasureOptions& options,
      const WalkFacts& walkFacts, const std::atomic<std::uint64_t>& entryFailures, FileLists& lists
  );
} // namespace luciole::measure_walk
