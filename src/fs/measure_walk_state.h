#pragma once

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
#include <unordered_map>
#include <vector>

// What the parallel measure walk gathers and how it becomes a MeasureTable. The walk is in measure_walk.cpp, the
// table in measure_walk_table.cpp.
namespace luciole::measure_walk {
  // How a record's folder ended, stored by its completion; written once.
  enum class Closed : std::uint8_t { Open, Exact, Inexact };

  // One folder at the record depth or above. Immutable after creation, except `closed` (the completion) and `gone`.
  struct RecordState : CompletionSlot {
    std::string name;
    std::uint32_t parent = kNoMeasureRecord;
    std::uint32_t depth = 0;
    DirectoryStamp stamp;           // zero for a folder never entered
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
    std::uint64_t unreadable = 0;
    std::uint64_t otherFilesystems = 0;
    std::uint64_t goneAllocated = 0;  // blocks of vanished folders, taken out of `below`
    std::uint64_t goneItems = 0;      // entries that vanished, taken out of `items`
    MeasureRemainder rest;            // files that did not stay in `largest`
    std::vector<MeasureFile> largest; // a heap whose front is the smallest kept file
    bool cut = false;                 // something below was not counted
    bool foldersOmitted = false;
    bool unreadableSelf = false;
    bool linked = false; // a name of a file with several names was met below
  };

  // Keeps `file` among the largest `cap` of `acc`, or adds it to the remainder.
  void offer(Acc& acc, MeasureFile&& file, std::uint32_t cap);
  // Adds `from` into `into`. The files are copied only with `withFiles`.
  void merge(Acc& into, const Acc& from, std::uint32_t cap, bool withFiles);

  // One name of a file with several names, kept until the walk ends because which name owns the bytes is settled
  // then. `text` is the name's path below its record, components joined by '\0', stored in the thread's arena.
  struct LinkName {
    std::uint64_t inode = 0;
    std::uint64_t apparentBytes = 0;
    std::uint64_t allocatedBytes = 0;
    std::int64_t modified = 0;
    std::uint32_t textAt = 0;
    std::uint32_t textLength = 0;
    std::uint32_t record = 0;
    bool symlink = false;
  };

  // One thread's data for one record.
  struct RecordAcc {
    std::uint32_t record = 0;
    Acc acc;
  };

  // A thread of the walk. Only that thread writes it. While a progress callback exists the thread holds `mutex`
  // whenever it writes `accs`, so a snapshot can read them, a chunk at a time: a deque only grows at its end, and
  // `slots` is read by this thread alone.
  struct Worker : WalkThread {
    std::mutex mutex;
    bool listed = false; // in the walk's list of workers
    std::deque<RecordAcc> accs;
    std::unordered_map<std::uint32_t, std::size_t> slots; // record number to position in `accs`
    std::vector<LinkName> links;
    std::string linkText;
    std::uint32_t lastRecord = kNoMeasureRecord;
    Acc* last = nullptr;
    std::uint32_t sinceCheck = 0;
    // The folders met in the folder this thread is listing, entered once its listing has ended, so every folder is
    // met before any of its siblings is entered. All hold one pin of the listed folder; a folder with a record of its
    // own is given its completion when it is entered. `stashDevice` and `stashInode` name the folder they were met in.
    std::deque<FolderTask> stash;
    dev_t stashDevice = 0;
    ino_t stashInode = 0;
  };

  // What the walk knew when the table is built.
  struct WalkFacts {
    std::uint64_t entries = 0;
    std::uint64_t changed = 0;
    std::uint64_t entryFailures = 0; // entries that could not be read, in a folder the walk could not name
    bool limited = false;
    bool cancelled = false;
    bool tooDeep = false;
    bool final = false;
  };

  // The file lists of finished records, shared by every table built from the same walk. Index is the record number.
  using FileLists = std::vector<std::shared_ptr<const std::vector<MeasureFile>>>;

  // Builds the table from the records and what the workers gathered. With `facts.final` the workers' data is moved
  // out and hard-linked names are settled; otherwise it is copied under each worker's mutex, hard-linked names are
  // left out, and the table is partial. The records' completions are read before the workers' data.
  MeasureTable buildTable(
      std::span<RecordState* const> records, std::span<Worker* const> workers, const MeasureOptions& options,
      const WalkFacts& facts, FileLists& lists
  );
} // namespace luciole::measure_walk
