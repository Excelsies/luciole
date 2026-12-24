#include "browser/workbench_model.h"

#include "browser/workbench_model_state.h"
#include "fs/background_job.h"

#include <algorithm>
#include <glib.h>
#include <optional>
#include <span>
#include <utility>

namespace {
  using luciole::Location;
  using luciole::MeasureTable;
  using Clock = std::chrono::steady_clock;
  using Want = luciole::WorkbenchWalks::Want;

  // Passes of one pump when calls arrive while it runs; each pass settles what the one before changed.
  constexpr int kPumpRounds = 4;

  double secondsNow() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
  }

  const MeasureTable* tableOf(const luciole::MeasureFind& found) { return found.table.get(); }
} // namespace

// Runs after the cache changed, a walk was asked for, a listing arrived or a build finished. A call made while
// one runs (the cache notifies from invalidate()) is folded into it.
void luciole::WorkbenchModel::State::pump() {
  if (detached || unmeasured) {
    return;
  }
  if (pumping) {
    pumpAgain = true;
    return;
  }
  if (location && drops != cache.drops()) {
    enter(*location); // the cache lost the tables and walks this page held: measure the folder again
  }
  pumping = true;
  for (int round = 0; round < kPumpRounds; ++round) {
    pumpAgain = false;
    walks.update();
    if (!pumpAgain) {
      break;
    }
  }
  pumping = false;
  if (location && (tables() != builtFrom || walks.waiting() != builtCarry)) {
    rebuild = true;
  }
  schedule();
  const bool now = measuringNow();
  if (now != wasMeasuring) {
    wasMeasuring = now;
    notify();
  }
}

// The tables the picture is built from: the folder's, each refreshed child's and each ancestor's.
std::vector<const MeasureTable*> luciole::WorkbenchModel::State::tables() const {
  std::vector<const MeasureTable*> result{tableOf(cache.find(*location))};
  for (const auto& walk : walks.walks()) {
    if (walk.want == Want::Child || walk.want == Want::Folder) {
      result.push_back(tableOf(walk.found));
    }
  }
  for (const auto& level : *levels) {
    result.push_back(tableOf(cache.find(level.location)));
  }
  return result;
}

void luciole::WorkbenchModel::State::schedule() {
  if ((!rebuild && !refinish) || building || timer != nullptr || !location) {
    return;
  }
  const auto due = lastBuild + kPublishInterval;
  const auto wait = std::max(Clock::duration::zero(), due - Clock::now());
  timer = g_timeout_source_new(static_cast<guint>(std::chrono::ceil<std::chrono::milliseconds>(wait).count()));
  g_source_set_callback(
      timer,
      [](gpointer data) -> gboolean {
        const auto state = static_cast<std::weak_ptr<State>*>(data)->lock();
        if (state && state->timer != nullptr) {
          g_source_unref(std::exchange(state->timer, nullptr));
          if (state->rebuild) {
            state->build();
          } else {
            state->finish();
          }
        }
        return G_SOURCE_REMOVE;
      },
      new std::weak_ptr<State>(weak_from_this()), [](gpointer data) { delete static_cast<std::weak_ptr<State>*>(data); }
  );
  g_source_attach(timer, g_main_context_default());
}

// Each refreshed child with a table; its levels from the last build go along when that table is unchanged.
std::vector<luciole::WorkbenchChildTable> luciole::WorkbenchModel::State::childTables() const {
  std::vector<WorkbenchChildTable> result;
  for (const auto& walk : walks.walks()) {
    if (walk.want != Want::Child || !walk.found.table) {
      continue;
    }
    WorkbenchChildTable child{.name = walk.name, .location = walk.location, .table = walk.found.table, .built = {}};
    if (draft) {
      const auto last = std::ranges::find(draft->refreshed, walk.name, &WorkbenchRefresh::name);
      if (last != draft->refreshed.end() && last->from == child.table && draft->rules == itemRules()) {
        child.built = last->measured;
      }
    }
    result.push_back(std::move(child));
  }
  return result;
}

// Hands the cache's view and the page's inputs to a worker, which builds the trees and finishes the snapshot.
void luciole::WorkbenchModel::State::build() {
  rebuild = false;
  refinish = false;
  if (detached) {
    return;
  }
  builtFrom = tables();
  builtCarry = walks.waiting();
  const auto* folder = walks.folder();
  const auto* table = folder ? tableOf(folder->found) : nullptr;
  WorkbenchBuildInput input{
      .view = cache.view(),
      .location = *location,
      .ancestors = levels,
      .children = childTables(),
      .error = table ? table->error : std::nullopt,
      .folderFinished = walks.folderFinished(),
      .carry = walks.waiting(),
      .rules = itemRules(),
      .now = secondsNow(),
  };
  start([input = std::move(input), settings = settings, visits = visitRecords, previous = published] {
    Built result{.draft = buildDraft(input), .snapshot = nullptr};
    result.unknown = !result.draft;
    if (result.draft) {
      result.draft->settings = settings;
      result.draft->visits = visits;
      result.snapshot = finishSnapshot(*result.draft, previous);
    }
    return result;
  });
}

// Finishes the last draft on a worker with the current settings and visits.
void luciole::WorkbenchModel::State::finish() {
  refinish = false;
  if (detached || !draft) {
    return;
  }
  draft->settings = settings;
  draft->visits = visitRecords;
  start([work = *draft, previous = published] {
    return Built{.draft = std::nullopt, .snapshot = finishSnapshot(work, previous)};
  });
}

void luciole::WorkbenchModel::State::start(std::move_only_function<Built()> job) {
  building = true;
  const auto before = std::exchange(lastBuild, Clock::now());
  runJob<Built>(
      work, std::move(job),
      [weak = weak_from_this(), serial = generation, finishedTree = walks.folderFinished(),
       before](JobResult<Built> reply) {
        if (const auto state = weak.lock()) {
          if (reply && reply->unknown) {
            state->lastBuild = before;
          }
          state->finished(serial, finishedTree, std::move(reply));
        }
      }
  );
}

void luciole::WorkbenchModel::State::finished(std::uint64_t serial, bool finishedTree, JobResult<Built> reply) {
  building = false;
  if (detached) {
    return;
  }
  if (serial == generation) {
    if (!reply) {
      publish(failedSnapshot(published, *location, settings, reply.error()));
    } else {
      if (reply->draft) {
        draft = std::move(reply->draft);
      }
      if (reply->snapshot) {
        publish(std::move(reply->snapshot));
      }
    }
    if (finishedTree && !walks.jumpsPlanned() && published) {
      walks.planJumps(published->jumpLocations, kJumpWalks);
    }
  }
  pump();
}

void luciole::WorkbenchModel::State::publish(std::shared_ptr<const WorkbenchSnapshot> snapshot) {
  published = std::move(snapshot);
  notify();
}

luciole::WorkbenchModel::WorkbenchModel(MeasureCache& cache, const WorkbenchModelOptions& options)
    : m_state(std::make_shared<State>(cache, options)) {
  m_state->listener = cache.addListener([weak = std::weak_ptr<State>(m_state)] {
    if (const auto state = weak.lock()) {
      state->pump();
    }
  });
  // An owner may destroy the model from its changed callback, which marks the state detached.
  m_state->changes.setChangedCallback(
      [this, weak = std::weak_ptr<State>(m_state)](std::span<const std::string> names, bool whole) {
        const auto state = weak.lock();
        if (state && whole) {
          state->folderChanged();
        }
        for (const auto& name : names) {
          if (!state || state->detached) {
            return;
          }
          invalidateChild(name);
        }
      }
  );
}

luciole::WorkbenchModel::~WorkbenchModel() {
  m_state->detached = true;
  m_state->listing.cancel();
  m_state->work.cancel();
  m_state->changes.stop();
  m_state->cache.removeListener(m_state->listener);
  m_state->changed = {};
  m_state->stopTimer();
}

void luciole::WorkbenchModel::setLocation(const Location& location) {
  auto& state = *m_state;
  if (state.location == location) {
    return;
  }
  state.enter(location);
  state.pump();
}

void luciole::WorkbenchModel::setSettings(const workbench::LayoutSettings& settings) {
  auto& state = *m_state;
  if (state.settings == settings) {
    return;
  }
  const bool counts =
      state.itemRules() != FolderItemRules{.hidden = settings.showHidden, .backups = settings.showBackups};
  state.settings = settings;
  if (state.unmeasured) {
    state.publishUnmeasured();
    return;
  }
  // The Items counts of the trees follow the rules, so a change of them builds the trees again.
  state.rebuild = state.rebuild || counts;
  state.refinish = state.draft.has_value();
  state.schedule();
}

void luciole::WorkbenchModel::setVisits(WorkbenchVisits visits) {
  auto& state = *m_state;
  state.visits = std::move(visits);
  state.readVisits();
  state.refinish = state.draft.has_value();
  state.schedule();
}

void luciole::WorkbenchModel::reachChild(const std::string& name) {
  auto& state = *m_state;
  if (!state.location || state.unmeasured || name.empty()) {
    return;
  }
  state.reach(name);
  state.pump();
}

void luciole::WorkbenchModel::reachFolder() {
  auto& state = *m_state;
  if (!state.location || state.unmeasured) {
    return;
  }
  state.walks.reachFolder();
  state.pump();
}

void luciole::WorkbenchModel::reachElsewhere(std::span<const Location> changed, bool everywhere) {
  auto& state = *m_state;
  if (!state.location || state.unmeasured) {
    return;
  }
  state.reachFar(changed, everywhere);
  state.pump();
}

std::optional<luciole::Location> luciole::WorkbenchModel::top() const {
  const auto& state = *m_state;
  if (!state.location) {
    return std::nullopt;
  }
  return state.levels->empty() ? *state.location : state.levels->back().location;
}

void luciole::WorkbenchModel::releaseLocation(const Location& root) { m_state->walks.release(root); }

bool luciole::WorkbenchModel::remeasure() {
  if (!m_state->location || m_state->unmeasured || m_state->detached) {
    return false;
  }
  m_state->walks.remeasure();
  m_state->pump();
  return true;
}

void luciole::WorkbenchModel::invalidateChild(const std::string& name) {
  auto& state = *m_state;
  if (!state.location || state.unmeasured || name.empty()) {
    return;
  }
  state.invalidate(name);
  state.pump();
}

std::shared_ptr<const luciole::WorkbenchSnapshot> luciole::WorkbenchModel::snapshot() const {
  return m_state->published;
}

std::uint64_t luciole::WorkbenchModel::serial() const { return m_state->published ? m_state->published->serial : 0; }

bool luciole::WorkbenchModel::measuring() const { return m_state->measuringNow(); }

void luciole::WorkbenchModel::setChangedCallback(std::function<void()> changed) {
  m_state->changed = std::move(changed);
}
