#include "fs/subtree_measure.h"

#include "fs/location_within.h"
#include "i18n/i18n.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <functional>
#include <glib.h>
#include <mutex>
#include <pthread.h>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct luciole::detail::MeasureJob {
  explicit MeasureJob(Location root) : location(std::move(root)) {}
  Location location;
  CancelToken cancel;
  std::uint64_t sequence = 0;
  MeasurePriority priority = MeasurePriority::Current; // guarded by Queue::mutex
  std::vector<luciole::MeasureAmendment> known;        // set before the job is queued
  // Written by the worker, taken by the main context.
  std::mutex mutex;
  std::shared_ptr<const MeasureTable> latest;
  MeasurePriority walked = MeasurePriority::Current;
  bool finished = false;
  // Main context only.
  std::shared_ptr<const MeasureTable> published;
  MeasurePriority publishedWalk = MeasurePriority::Current;
  bool done = false;
  std::size_t handles = 0;
};

// Two sequential walks and no loop, so at most two walks run.
luciole::MeasureTable
luciole::measureSubtreeStable(const Location& root, const MeasureOptions& options, const MeasureProgress& progress) {
  const auto started = std::chrono::steady_clock::now();
  auto first = measureSubtree(root, options, progress);
  if (first.changed == 0 || first.cancelled || first.error || options.cancel.cancelled() || first.records.empty()) {
    return first;
  }
  if (progress) {
    first.partial = true;
    first.hardLinks = nullptr;
    first.records[0].flags.partial = true;
    progress(std::move(first));
  }
  auto again = options;
  if (options.deadline != std::chrono::steady_clock::time_point::max()) {
    again.deadline = std::chrono::steady_clock::now() + (options.deadline - started);
  }
  return measureSubtree(root, again);
}

namespace {
  using luciole::detail::MeasureJob;

  struct Queue {
    std::mutex mutex;
    std::condition_variable wake;
    std::vector<std::shared_ptr<MeasureJob>> jobs;
    std::vector<std::shared_ptr<MeasureJob>> walking; // the jobs a worker walks now
    std::size_t running = 0;
    bool stopping = false;
    // Created before the workers start and destroyed after they ended: a worker sets its ready time to ask the main
    // context to publish. Setting it again before the main context ran changes nothing, so walks that end together
    // are delivered by one dispatch.
    GSource* relay = nullptr;
  };

  luciole::MeasureTable failedTable(std::string message) {
    luciole::MeasureTable table;
    table.error = luciole::FileError{.kind = luciole::FileErrorKind::Other, .message = std::move(message)};
    return table;
  }

  // The most urgent queued job: lowest priority value, then the earliest request. Caller holds the queue mutex.
  std::shared_ptr<MeasureJob> takeNext(Queue& queue) {
    const auto next = std::ranges::min_element(queue.jobs, [](const auto& a, const auto& b) {
      return a->priority != b->priority ? a->priority < b->priority : a->sequence < b->sequence;
    });
    auto job = std::move(*next);
    queue.jobs.erase(next);
    return job;
  }

  // Walks one job. The running count drops before the final table is stored, so a published result never
  // shows its walk as still running.
  void walkJob(
      MeasureJob& job, Queue& queue, const luciole::MeasureServiceOptions& service, std::uint64_t entryBudget,
      luciole::MeasurePriority priority
  ) {
    auto options = service.walk;
    options.entryBudget = entryBudget;
    options.cancel = job.cancel;
    options.progressInterval = service.publishInterval;
    if (priority == luciole::MeasurePriority::Ancestor) {
      options.entryBudget = std::min(options.entryBudget, service.ancestorBudget);
      options.deadline = std::chrono::steady_clock::now() + service.ancestorTime;
    }
    std::vector<luciole::MeasureAmendment> taken;
    for (auto& child : job.known) {
      if (!child.table || options.detailDepth < 1) {
        continue;
      }
      // The folder's own entry is one of the root's, which no budget counts; the entries in its table are below it.
      const auto cost = child.table->entries;
      if (cost <= options.entryBudget) {
        options.entryBudget -= cost;
        options.skip.push_back(child.name);
        taken.push_back(child);
      }
    }
    const std::unordered_set<std::string_view> skipped(options.skip.begin(), options.skip.end());
    const auto store = [&job, priority](luciole::MeasureTable table, bool finished) {
      auto shared = std::make_shared<const luciole::MeasureTable>(std::move(table));
      const std::scoped_lock lock(job.mutex);
      job.latest = std::move(shared);
      job.walked = priority;
      job.finished = finished;
    };
    luciole::MeasureTable result;
    const auto began = std::chrono::steady_clock::now();
    try {
      result = luciole::measureSubtreeStable(job.location, options, [&](luciole::MeasureTable table) {
        // Sizes shown while it runs already hold the tables left out, as totals only: their records are copied once,
        // into the final table, not on every partial one. The walk marks a folder it left out as read only when it
        // ends, so the partial table is told which records they are.
        if (!taken.empty() && !table.records.empty()) {
          const auto& root = table.records[0];
          for (auto c = root.firstChild; c < root.firstChild + root.childCount && c < table.records.size(); ++c) {
            if (skipped.contains(table.records[c].name)) {
              table.records[c].flags.notEntered = true;
            }
          }
        }
        if (const auto amended = luciole::amendedTable(table, taken, 0)) {
          table = *amended;
        }
        store(std::move(table), false);
        if (service.afterPartial) {
          service.afterPartial();
        }
      });
    } catch (const std::exception&) {
      result = failedTable(i18n::tr("folder-size.error.failed"));
    }
    if (!taken.empty() && !result.error && !result.cancelled) {
      if (const auto amended = luciole::amendedTable(result, taken, service.amendRecordLimit)) {
        result = *amended;
      }
    }
    result.took = std::chrono::steady_clock::now() - began;
    {
      const std::scoped_lock lock(queue.mutex);
      --queue.running;
      std::erase_if(queue.walking, [&job](const auto& walked) { return walked.get() == &job; });
    }
    store(std::move(result), true);
    g_source_set_ready_time(queue.relay, 0);
  }

  // A worker thread: runs queued jobs one at a time until the service stops.
  void work(
      const std::shared_ptr<Queue>& queue, const luciole::MeasureServiceOptions& options,
      const std::atomic<std::uint64_t>& entryBudget
  ) {
    ::pthread_setname_np(::pthread_self(), "luciole-measure");
    for (;;) {
      std::shared_ptr<MeasureJob> job;
      luciole::MeasurePriority priority{};
      {
        std::unique_lock lock(queue->mutex);
        queue->wake.wait(lock, [&] { return queue->stopping || !queue->jobs.empty(); });
        if (queue->stopping) {
          return;
        }
        job = takeNext(*queue);
        priority = job->priority;
        ++queue->running;
        queue->walking.push_back(job);
      }
      walkJob(*job, *queue, options, entryBudget.load(), priority);
    }
  }
} // namespace

struct luciole::detail::MeasureServiceState : std::enable_shared_from_this<MeasureServiceState> {
  MeasureServiceOptions options;
  std::atomic<std::uint64_t> entryBudget{0}; // read by the workers at the start of a walk
  std::shared_ptr<Queue> queue = std::make_shared<Queue>();
  std::vector<std::thread> threads;
  std::unordered_map<std::string, std::shared_ptr<MeasureJob>> pending; // queued or running, by URI
  std::function<void()> changed;
  GSource* timer = nullptr;
  GSource* relay = nullptr; // ready when a walk ended
  std::uint64_t sequence = 0;

  void notify() const {
    const auto callback = changed;
    if (callback) {
      callback();
    }
  }

  void stopTimer() {
    if (timer != nullptr) {
      g_source_destroy(timer);
      g_source_unref(std::exchange(timer, nullptr));
    }
  }

  // Publishes what workers stored since the last poll; bounded by the pending jobs. A finished walk is published by
  // the poll that finds it, once: the job leaves `pending`.
  void poll() {
    bool any = false;
    for (auto it = pending.begin(); it != pending.end();) {
      auto& job = *it->second;
      std::shared_ptr<const MeasureTable> latest;
      MeasurePriority walked{};
      bool finished = false;
      {
        const std::scoped_lock lock(job.mutex);
        latest = std::move(job.latest);
        walked = job.walked;
        finished = job.finished;
      }
      if (latest) {
        job.published = std::move(latest);
        job.publishedWalk = walked;
        any = true;
      }
      if (finished) {
        job.done = true;
        it = pending.erase(it);
      } else {
        ++it;
      }
    }
    if (pending.empty()) {
      stopTimer();
    }
    if (any) {
      notify();
    }
  }

  void startTimer() {
    if (timer != nullptr) {
      return;
    }
    timer = g_timeout_source_new(static_cast<guint>(std::max<std::int64_t>(1, options.publishInterval.count())));
    g_source_set_callback(
        timer,
        [](gpointer data) -> gboolean {
          const auto state = static_cast<std::weak_ptr<MeasureServiceState>*>(data)->lock();
          if (!state || state->timer == nullptr) {
            return G_SOURCE_REMOVE;
          }
          state->poll();
          return state->timer != nullptr ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
        },
        new std::weak_ptr<MeasureServiceState>(weak_from_this()),
        [](gpointer data) { delete static_cast<std::weak_ptr<MeasureServiceState>*>(data); }
    );
    g_source_attach(timer, g_main_context_default());
  }

  // A source that is never a timer or idle: it waits until a worker sets its ready time. Not g_main_context_invoke,
  // which runs the function on the calling worker thread when the context is free.
  void startRelay() {
    static GSourceFuncs funcs = {
        .prepare = nullptr,
        .check = nullptr,
        .dispatch = [](GSource* source, GSourceFunc callback, gpointer data) -> gboolean {
          g_source_set_ready_time(source, -1); // before the poll: a walk ending meanwhile asks again
          return callback(data);
        },
        .finalize = nullptr,
        .closure_callback = nullptr,
        .closure_marshal = nullptr,
    };
    relay = g_source_new(&funcs, sizeof(GSource));
    g_source_set_priority(relay, G_PRIORITY_DEFAULT); // like the timer, so a busy loop does not starve it
    g_source_set_ready_time(relay, -1);
    g_source_set_callback(
        relay,
        [](gpointer data) -> gboolean {
          if (const auto state = static_cast<std::weak_ptr<MeasureServiceState>*>(data)->lock()) {
            state->poll();
          }
          return G_SOURCE_CONTINUE;
        },
        new std::weak_ptr<MeasureServiceState>(weak_from_this()),
        [](gpointer data) { delete static_cast<std::weak_ptr<MeasureServiceState>*>(data); }
    );
    g_source_attach(relay, g_main_context_default());
    queue->relay = relay;
  }

  void startWorkers() {
    const auto count = std::clamp<std::size_t>(options.workers, 1, 2);
    while (threads.size() < count) {
      threads.emplace_back([queue = queue, &options = options, &budget = entryBudget] {
        work(queue, options, budget);
      });
    }
  }

  // Drops one handle; the last one of an unfinished job withdraws it from the queue or cancels its walk.
  void release(const std::shared_ptr<MeasureJob>& job) {
    if (--job->handles > 0 || job->done) {
      return;
    }
    job->cancel.cancel();
    {
      const std::scoped_lock lock(queue->mutex);
      std::erase(queue->jobs, job);
    }
    if (const auto found = pending.find(job->location.uri()); found != pending.end() && found->second == job) {
      pending.erase(found);
    }
    if (pending.empty()) {
      stopTimer();
    }
  }

  void shutdown() {
    stopTimer();
    {
      const std::scoped_lock lock(queue->mutex);
      queue->stopping = true;
      queue->jobs.clear();
    }
    for (const auto& [uri, job] : pending) {
      job->cancel.cancel();
    }
    queue->wake.notify_all();
    for (auto& thread : threads) {
      thread.join();
    }
    threads.clear();
    g_source_destroy(relay);
    g_source_unref(std::exchange(relay, nullptr));
    queue->relay = nullptr;
    pending.clear();
    changed = {};
  }
};

luciole::MeasureHandle::~MeasureHandle() { reset(); }

luciole::MeasureHandle::MeasureHandle(MeasureHandle&& other) noexcept
    : m_job(std::move(other.m_job)), m_service(std::move(other.m_service)) {}

luciole::MeasureHandle& luciole::MeasureHandle::operator=(MeasureHandle&& other) noexcept {
  if (this != &other) {
    reset();
    m_job = std::move(other.m_job);
    m_service = std::move(other.m_service);
  }
  return *this;
}

std::shared_ptr<const luciole::MeasureTable> luciole::MeasureHandle::table() const {
  return m_job ? m_job->published : nullptr;
}

bool luciole::MeasureHandle::done() const { return m_job && m_job->done; }

luciole::MeasurePriority luciole::MeasureHandle::walkPriority() const {
  return m_job ? m_job->publishedWalk : MeasurePriority::Current;
}

void luciole::MeasureHandle::reset() {
  if (!m_job) {
    return;
  }
  if (const auto service = m_service.lock()) {
    service->release(m_job);
  }
  m_job.reset();
  m_service.reset();
}

luciole::SubtreeMeasureService::SubtreeMeasureService(MeasureServiceOptions options)
    : m_state(std::make_shared<detail::MeasureServiceState>()) {
  m_state->options = std::move(options);
  m_state->entryBudget.store(m_state->options.walk.entryBudget);
  m_state->startRelay();
}

luciole::SubtreeMeasureService::~SubtreeMeasureService() { m_state->shutdown(); }

luciole::MeasureHandle luciole::SubtreeMeasureService::request(
    const Location& root, MeasurePriority priority, std::vector<MeasureAmendment> known
) {
  auto& state = *m_state;
  auto& job = state.pending[root.uri()];
  if (job) {
    const std::scoped_lock lock(state.queue->mutex);
    job->priority = std::min(job->priority, priority);
  } else {
    job = std::make_shared<detail::MeasureJob>(root);
    job->sequence = ++state.sequence;
    job->priority = priority;
    job->known = std::move(known);
    {
      const std::scoped_lock lock(state.queue->mutex);
      state.queue->jobs.push_back(job);
    }
    state.queue->wake.notify_one();
    state.startWorkers();
    state.startTimer();
  }
  ++job->handles;
  MeasureHandle handle;
  handle.m_job = job;
  handle.m_service = m_state;
  return handle;
}

void luciole::SubtreeMeasureService::setEntryBudget(std::uint64_t budget) { m_state->entryBudget.store(budget); }

luciole::MeasureServiceStatus luciole::SubtreeMeasureService::status() const {
  const std::scoped_lock lock(m_state->queue->mutex);
  return {.queued = m_state->queue->jobs.size(), .running = m_state->queue->running};
}

bool luciole::SubtreeMeasureService::reading(const Location& root) const {
  const std::scoped_lock lock(m_state->queue->mutex);
  const auto within = [&](const auto& job) { return locationWithin(job->location, root); };
  return std::ranges::any_of(m_state->queue->walking, within) || std::ranges::any_of(m_state->queue->jobs, within);
}

void luciole::SubtreeMeasureService::setChangedCallback(std::function<void()> changed) {
  m_state->changed = std::move(changed);
}
