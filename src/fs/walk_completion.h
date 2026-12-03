#pragma once

#include "fs/parallel_tree_walk.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <stdexcept>

// Tells a walker when a folder and everything below it is finished, without any change to ParallelTreeWalk. The
// walker builds each task's `parent` with pin(): it opens like the engine's own folder pointer, and its deleter
// holds a FolderDone as long as the task, its listing or any task below it exists.
//
// This relies on the engine passing `FolderTask::parent` through to visit() unchanged, and on a task being
// destroyed only after its listing and everything it scheduled has been dealt with. tests/walk_completion_test.cpp
// fails when either stops being true.
namespace luciole {
  // A cell the walker owns, written once when a folder finishes.
  struct CompletionSlot {
    std::atomic<std::uint8_t> value{0};
  };

  class FolderDone;

  // Receives each completion. It runs on whichever thread released the last holder, possibly under the walk's queue
  // mutex, so an implementation only stores into atomics.
  class FolderDoneSink {
  public:
    virtual void finished(CompletionSlot& slot) noexcept = 0;

  protected:
    ~FolderDoneSink() = default;
  };

  // One per folder that reports. Each child keeps its parent's alive, so a folder reports after every folder below
  // it. Its destructor reports once. A folder that was met and never entered has none, so its record stays open.
  class FolderDone {
  public:
    FolderDone(std::shared_ptr<FolderDone> parent, FolderDoneSink& sink, CompletionSlot& slot)
        : m_parent(std::move(parent)), m_sink(sink), m_slot(slot) {}
    FolderDone(const FolderDone&) = delete;
    FolderDone& operator=(const FolderDone&) = delete;
    ~FolderDone() { m_sink.finished(m_slot); }

  private:
    std::shared_ptr<FolderDone> m_parent;
    FolderDoneSink& m_sink;
    CompletionSlot& m_slot;
  };

  namespace walk_completion {
    // The deleter of a pinned pointer: keeps the engine's folder and the FolderDone of the folder the task lists.
    struct Pin {
      std::shared_ptr<const OpenFolder> folder;
      std::shared_ptr<FolderDone> done;
      void operator()(const OpenFolder*) noexcept {
        folder.reset();
        done.reset();
      }
    };

    // The pointer for FolderTask::parent: it opens like `folder`, and `done` belongs to the folder the task lists.
    inline std::shared_ptr<const OpenFolder>
    pin(const std::shared_ptr<const OpenFolder>& folder, std::shared_ptr<FolderDone> done) {
      return {folder.get(), Pin{folder, std::move(done)}};
    }

    // What a pointer made by pin() holds. A pointer built without pin(), or one the engine replaced, is a bug: the walk
    // stops with an exception.
    inline const Pin& heldBy(const std::shared_ptr<const OpenFolder>& pinned) {
      const auto* held = std::get_deleter<Pin>(pinned);
      if (held == nullptr || !held->done) {
        throw std::logic_error("folder task without a completion");
      }
      return *held;
    }

    // The FolderDone of the folder `listed` lists.
    inline const std::shared_ptr<FolderDone>& doneOf(const FolderTask& listed) { return heldBy(listed.parent).done; }
  } // namespace walk_completion
} // namespace luciole
