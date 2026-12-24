#pragma once

#include "browser/ancestor_listing.h"
#include "browser/workbench_model.h"
#include "fs/background_job.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <glib.h>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace luciole {
  // What a build or a finish hands back: the draft when trees were built, and the snapshot unless it is unchanged.
  struct Built {
    std::optional<WorkbenchDraft> draft;
    std::shared_ptr<const WorkbenchSnapshot> snapshot;
    bool unknown = false; // a build that found nothing of the folder yet; it does not delay the next one
  };

  // The state of a WorkbenchModel, which its calls and the callbacks of its walks, cache and workers share.
  struct WorkbenchModel::State : std::enable_shared_from_this<State> {
    using Clock = std::chrono::steady_clock;
    using Listings = AncestorListings;

    State(MeasureCache& measureCache, const WorkbenchModelOptions& modelOptions)
        : cache(measureCache), options(modelOptions), walks(
                                                          measureCache,
                                                          [this] {
                                                            if (const auto self = weak_from_this().lock()) {
                                                              self->pump();
                                                            }
                                                          },
                                                          modelOptions.unreachedLimits, modelOptions.walks
                                                      ) {}

    MeasureCache& cache;
    WorkbenchModelOptions options;
    WorkbenchWalks walks;
    std::uint64_t listener = 0;
    std::uint64_t drops = 0; // the cache's drops when the folder was entered
    std::optional<Location> location;
    // The ancestors, nearest first, with their listings once read; shared with builds, never changed in place.
    std::shared_ptr<const std::vector<MeasuredLevel>> levels = std::make_shared<const std::vector<MeasuredLevel>>();
    CancelToken listing;
    std::vector<std::size_t> listingWhich; // the levels the running listing reads
    bool listingPending = false;
    CancelToken work; // the folder's builds; a queued one for a folder left behind never runs
    FolderChanges changes{kPublishInterval};
    workbench::LayoutSettings settings;
    WorkbenchVisits visits;
    std::shared_ptr<const std::vector<VisitRecord>> visitRecords;
    std::shared_ptr<const WorkbenchSnapshot> published;
    std::optional<WorkbenchDraft> draft;        // the last build, finished again when only settings or visits change
    std::vector<const MeasureTable*> builtFrom; // the tables of the last build
    bool builtCarry = false;                    // whether a measure was running then
    bool rebuild = false;
    bool refinish = false;
    bool building = false;
    bool detached = false;        // the model is gone: nothing more starts
    bool unmeasured = false;      // the location is not a local folder: no walk, listing or build for it
    std::uint64_t generation = 0; // grows with each folder, so a build for a folder left behind is dropped
    GSource* timer = nullptr;
    Clock::time_point lastBuild;
    bool wasMeasuring = false;
    bool pumping = false;
    bool pumpAgain = false;
    std::function<void()> changed;

    ~State() { stopTimer(); }
    State(const State&) = delete;
    State& operator=(const State&) = delete;

    void notify() const {
      const auto callback = changed;
      if (callback) {
        callback();
      }
    }

    void stopTimer() {
      if (auto* source = std::exchange(timer, nullptr)) {
        g_source_destroy(source);
        g_source_unref(source);
      }
    }

    // The names a folder's Items count: the ones the listing shows.
    FolderItemRules itemRules() const { return {.hidden = settings.showHidden, .backups = settings.showBackups}; }

    bool measuringNow() const { return rebuild || refinish || building || listingPending || walks.waiting(); }

    // Runs after the cache changed, a walk was asked for, a listing arrived or a build finished. A call made while
    // one runs (the cache notifies from invalidate()) is folded into it.
    void pump();

    // The tables the picture is built from: the folder's, each refreshed child's and each ancestor's.
    std::vector<const MeasureTable*> tables() const;

    void schedule();

    // Each refreshed child with a table; its levels from the last build go along when that table is unchanged.
    std::vector<WorkbenchChildTable> childTables() const;

    // Hands the cache's view and the page's inputs to a worker, which builds the trees and finishes the snapshot.
    void build();

    // Finishes the last draft on a worker with the current settings and visits.
    void finish();

    void start(std::move_only_function<Built()> job);

    void finished(std::uint64_t serial, bool finishedTree, JobResult<Built> reply);

    void publish(std::shared_ptr<const WorkbenchSnapshot> snapshot);

    void readVisits();

    // Lists the ancestors on a worker, so levels the cache does not know yet show their entries.
    void listAncestors(std::vector<std::size_t> which);

    // A listing that failed leaves the levels without entries.
    void listed(const std::vector<std::size_t>& which, JobResult<Listings> reply);
    // Lists the levels at `which` again, together with those a listing still running was to read.
    void relist(std::vector<std::size_t> which);
    // Changes in the folders above the folder or in a Jump ahead folder; see WorkbenchModel::reachElsewhere.
    void reachFar(std::span<const Location> changed, bool everywhere);

    void enter(const Location& folder);

    // The location is not measured: its snapshot says so at once, and nothing else is asked of it.
    void publishUnmeasured();

    // The folder itself changed on disk, or too many of its entries to walk each alone.
    void folderChanged();

    // Whether the picture shows `name` as a file of the folder.
    bool fileChild(const std::string& name) const {
      const auto& shown = published;
      if (!shown || shown->location != *location) {
        return false;
      }
      const auto id = shown->node(name);
      return id != workbench::kNoNode && !shown->tree.nodes[id].folder;
    }

    // A file child walks the whole folder again; the walks decide for the rest.
    void invalidate(const std::string& name) {
      if (fileChild(name)) {
        walks.walkFolderAgain();
        return;
      }
      walks.refreshChild(name);
    }

    // The same for a reach, under the gap of the walk it asks for.
    void reach(const std::string& name) {
      if (fileChild(name)) {
        walks.reachFolder();
        return;
      }
      walks.reachChild(name);
    }
  };
} // namespace luciole
