#include "browser/measure_cache.h"

#include "browser/measure_cache_find.h"
#include "fs/background_job.h"

#include <algorithm>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {
  using Clock = std::chrono::steady_clock;

  struct Entry {
    explicit Entry(luciole::Location folder) : location(std::move(folder)) {}
    luciole::Location location;
    std::shared_ptr<const luciole::MeasureTable> table; // the last complete table, else the newest partial one
    luciole::MeasureHandle walk;
    luciole::MeasurePriority priority = luciole::MeasurePriority::Current;
    luciole::MeasurePriority walked = luciole::MeasurePriority::Current; // the priority the table was walked with
    std::size_t charged = 0; // what the entry counts against the record budget, kept in step with its table
    bool complete = false;
    bool stale = false;
    bool changedDuringWalk = false; // invalidated while a walk ran, so its result is stale on arrival
    bool checking = false;
    std::uint64_t checkSerial = 0;
    Clock::time_point measuredAt;
    Clock::time_point checkedAt;
    std::list<std::string>::iterator recent; // its place in the cache's list of uses
  };

  // A table the ancestor budget cut short, asked for by a request that runs without that budget.
  bool cutShort(const Entry& entry, luciole::MeasurePriority priority) {
    return entry.table
        && entry.table->truncated
        && entry.walked == luciole::MeasurePriority::Ancestor
        && priority != luciole::MeasurePriority::Ancestor;
  }

} // namespace

struct luciole::MeasureCache::State : std::enable_shared_from_this<State> {
  State(SubtreeMeasureService& measureService, MeasureCacheOptions cacheOptions)
      : service(measureService), options(cacheOptions) {}

  SubtreeMeasureService& service;
  MeasureCacheOptions options;
  std::unordered_map<std::string, Entry> entries; // by URI
  std::map<std::uint64_t, std::function<void()>> listeners;
  std::uint64_t nextListener = 0;
  std::uint64_t dropped = 0;             // grows with each clear()
  mutable std::list<std::string> recent; // URIs, the entry used last first; the oldest goes first when over budget
  mutable std::shared_ptr<const MeasureView> latestView; // null once something it shows changed
  std::unordered_map<std::string, std::size_t> leases;   // by URI, only while at least one is held
  std::unordered_set<std::string> walking;               // URIs of entries with a walk; a gone one is dropped when met
  std::size_t charged = 0;                               // the sum of every entry's `charged`

  void touched() { latestView.reset(); }

  // The entry of `folder`, made when there is none, counted and listed as the newest use. Every entry is made here,
  // charged in `recharge`, and removed in `erase`, so `charged` and `recent` always cover exactly the entries.
  std::pair<std::unordered_map<std::string, Entry>::iterator, bool> emplace(const Location& folder) {
    auto made = entries.try_emplace(folder.uri(), folder);
    if (made.second) {
      recent.push_front(folder.uri());
      made.first->second.recent = recent.begin();
      recharge(made.first->second);
    }
    return made;
  }

  // Counts the entry at its cost: after its table changed, and for a new entry, which costs one.
  void recharge(Entry& entry) {
    charged -= entry.charged;
    entry.charged = luciole::measure_cache::cost(entry.table.get());
    charged += entry.charged;
  }

  void erase(std::unordered_map<std::string, Entry>::iterator found) {
    charged -= found->second.charged;
    recent.erase(found->second.recent);
    entries.erase(found);
  }

  // Makes the entry the newest use.
  void used(const Entry& entry) const { recent.splice(recent.begin(), recent, entry.recent); }

  // The last lease of a folder cancels its walk: the service ends it once no other handle holds it.
  void release(const std::string& uri) {
    const auto held = leases.find(uri);
    if (held == leases.end() || --held->second > 0) {
      return;
    }
    leases.erase(held);
    const auto found = entries.find(uri);
    if (found == entries.end() || !found->second.walk.valid()) {
      return;
    }
    auto& entry = found->second;
    entry.walk.reset();
    entry.changedDuringWalk = false;
    if (!entry.complete) {
      erase(found);
    }
    touched();
  }

  void notify() const {
    const auto callbacks = listeners;
    for (const auto& [id, callback] : callbacks) {
      callback();
    }
  }

  MeasureFind view(const Entry& entry, std::uint32_t record) const {
    used(entry);
    return {
        .table = entry.table,
        .record = record,
        .stale = entry.stale,
        .measuring = entry.walk.valid(),
        .measured = entry.measuredAt,
        .ancestorBudget = entry.walked == luciole::MeasurePriority::Ancestor
    };
  }

  // The tables of the folder's child folders that are as fresh as the cache serves without a check: an ancestor walk
  // takes them in instead of reading those folders again. Bounded by the entries.
  std::vector<luciole::MeasureAmendment> knownChildren(const Entry& parent) const {
    std::vector<luciole::MeasureAmendment> known;
    const auto now = Clock::now();
    for (const auto& [uri, child] : entries) {
      const auto name = child.location.basename();
      if (!name
          || !child.complete
          || child.stale
          || child.walk.valid()
          || !child.table
          || child.table->partial
          || child.table->error
          || child.table->changed != 0
          || child.table->records.empty()
          || now - child.measuredAt >= options.checkAge
          || child.location.parent() != parent.location) {
        continue;
      }
      known.push_back({.name = *name, .table = child.table});
    }
    return known;
  }

  void startWalk(Entry& entry, MeasurePriority priority) {
    entry.priority = priority;
    entry.stale = entry.stale || entry.complete;
    entry.walk = service.request(
        entry.location, priority,
        priority == MeasurePriority::Ancestor ? knownChildren(entry) : std::vector<luciole::MeasureAmendment>{}
    );
    walking.insert(entry.location.uri());
    touched();
  }

  // Compares the folder's stamp with the table's root on a worker; a difference starts a walk.
  void startCheck(Entry& entry) {
    entry.checking = true;
    const auto serial = ++entry.checkSerial;
    runJob<std::optional<MeasureStamp>>(
        [location = entry.location] { return directoryStamp(location); },
        [weak = weak_from_this(), uri = entry.location.uri(), serial](JobResult<std::optional<MeasureStamp>> reply) {
          const auto state = weak.lock();
          if (!state) {
            return;
          }
          const auto found = state->entries.find(uri);
          if (found == state->entries.end() || found->second.checkSerial != serial) {
            return;
          }
          auto& entry = found->second;
          entry.checking = false;
          const auto* root = entry.table && !entry.table->records.empty() ? entry.table->records.data() : nullptr;
          if (reply && *reply && root && **reply == root->stamp) {
            entry.checkedAt = Clock::now();
          } else if (!entry.walk.valid()) {
            state->startWalk(entry, entry.priority);
            state->notify();
          }
        }
    );
  }

  // Takes what the service published: the table of a walk that ended, and the newest partial table of a walk still
  // running while the entry has no complete one.
  void published() {
    bool changed = false;
    for (auto at = walking.begin(); at != walking.end();) {
      const auto found = entries.find(*at);
      if (found == entries.end() || !found->second.walk.valid()) {
        at = walking.erase(at);
        continue;
      }
      auto& entry = found->second;
      const auto table = entry.walk.table();
      if (entry.walk.done()) {
        entry.table = table;
        recharge(entry);
        entry.walked = entry.walk.walkPriority();
        entry.complete = true;
        entry.stale = std::exchange(entry.changedDuringWalk, false);
        entry.measuredAt = entry.checkedAt = Clock::now();
        entry.walk.reset();
        changed = true;
        at = walking.erase(at);
        continue;
      }
      if (table && !entry.complete && table != entry.table) {
        entry.table = table;
        recharge(entry);
        changed = true;
      }
      ++at;
    }
    evict();
    if (changed) {
      touched();
      notify();
    }
  }

  // Drops least recently used tables over the budget, never the most recent one. Bounded by the entry count.
  void evict() {
    while (charged > options.recordBudget && entries.size() > 1 && !recent.empty()) {
      const auto oldest = entries.find(recent.back());
      if (oldest == entries.end()) { // a list node without an entry: drop it
        recent.pop_back();
        continue;
      }
      erase(oldest);
      touched();
    }
  }
};

luciole::MeasureCache::MeasureCache(SubtreeMeasureService& service, MeasureCacheOptions options)
    : m_state(std::make_shared<State>(service, options)) {
  service.setChangedCallback([weak = std::weak_ptr<State>(m_state)] {
    if (const auto state = weak.lock()) {
      state->published();
    }
  });
}

luciole::MeasureCache::~MeasureCache() {
  m_state->service.setChangedCallback({});
  m_state->listeners.clear();
}

luciole::MeasureFind luciole::MeasureCache::measure(const Location& folder, MeasurePriority priority) {
  auto& state = *m_state;
  auto [found, inserted] = state.emplace(folder);
  auto& entry = found->second;
  const auto now = Clock::now();
  if (entry.walk.valid()) {
    if (priority < entry.priority) {
      // A second request shares the walk and raises its priority; the first handle then goes.
      entry.priority = priority;
      entry.walk = state.service.request(entry.location, priority);
    }
  } else if (
      inserted
      || entry.stale
      || !entry.complete
      || cutShort(entry, priority)
      || now - entry.measuredAt >= state.options.maxAge
  ) {
    state.startWalk(entry, priority);
  } else if (!entry.checking && now - entry.checkedAt >= state.options.checkAge) {
    entry.priority = priority;
    state.startCheck(entry);
  }
  return state.view(entry, entry.table && !entry.table->records.empty() ? 0 : kNoMeasureRecord);
}

std::shared_ptr<const luciole::MeasureTable> luciole::MeasureCache::amend(
    const Location& folder, const std::shared_ptr<const MeasureTable>& from,
    std::span<const MeasureAmendment> amendments
) {
  auto& state = *m_state;
  const auto found = state.entries.find(folder.uri());
  if (found == state.entries.end() || !from || found->second.table != from) {
    return nullptr;
  }
  auto& entry = found->second;
  if (!entry.complete || entry.stale || entry.walk.valid()) {
    return nullptr;
  }
  // Half the budget at most goes to one table: the entries of the folders amended share the rest.
  auto amended = amendedTable(*from, amendments, state.options.recordBudget / 2);
  if (!amended) {
    return nullptr;
  }
  entry.table = amended;
  state.recharge(entry);
  state.used(entry); // the newest use: an amendment that grows the table never evicts it
  state.touched();
  state.evict();
  state.notify();
  return amended;
}

void luciole::MeasureCache::discardBefore(const Location& folder, const Location& reference) {
  auto& state = *m_state;
  const auto found = state.entries.find(folder.uri());
  const auto newer = state.entries.find(reference.uri());
  const bool older = newer == state.entries.end()
      || found == state.entries.end()
      || found->second.measuredAt < newer->second.measuredAt;
  if (older && found != state.entries.end() && !found->second.walk.valid()) {
    state.erase(found);
    state.touched();
  }
}

luciole::MeasureFind luciole::MeasureCache::find(const Location& folder) const {
  const auto& state = *m_state;
  const auto found = luciole::measure_cache::locate(folder, [&state](const std::string& uri) -> const MeasureTable* {
    const auto entry = state.entries.find(uri);
    return entry != state.entries.end() ? entry->second.table.get() : nullptr;
  });
  return found ? state.view(state.entries.at(found->uri), found->record) : MeasureFind{};
}

luciole::MeasureFind luciole::MeasureCache::own(const Location& folder) const {
  const auto& state = *m_state;
  const auto found = state.entries.find(folder.uri());
  if (found == state.entries.end()) {
    return {};
  }
  const auto& table = found->second.table;
  if (table && !table->records.empty()) {
    return state.view(found->second, 0);
  }
  // A walk that has published no table yet is still told.
  MeasureFind walking;
  walking.measuring = found->second.walk.valid();
  return walking;
}

luciole::MeasureFind luciole::MeasureCache::inAncestor(const Location& folder) const {
  const auto& state = *m_state;
  const auto found = measure_cache::locate(
      folder,
      [&state](const std::string& uri) -> const MeasureTable* {
        const auto entry = state.entries.find(uri);
        return entry != state.entries.end() ? entry->second.table.get() : nullptr;
      },
      false
  );
  return found ? state.view(state.entries.at(found->uri), found->record) : MeasureFind{};
}

void luciole::MeasureCache::refresh(const Location& folder) {
  auto& state = *m_state;
  const auto found = state.entries.find(folder.uri());
  if (found == state.entries.end() || !found->second.table) {
    return;
  }
  auto& entry = found->second;
  const bool changed = !entry.stale;
  entry.stale = true;
  entry.changedDuringWalk = entry.walk.valid();
  if (changed) {
    state.touched();
    state.notify();
  }
}

std::shared_ptr<const luciole::MeasureView> luciole::MeasureCache::view() const {
  const auto& state = *m_state;
  if (!state.latestView) {
    auto view = std::make_shared<MeasureView>();
    view->m_tables.reserve(state.entries.size());
    for (const auto& [uri, entry] : state.entries) {
      if (entry.table) {
        view->m_tables.emplace(
            uri,
            MeasureFind{
                .table = entry.table,
                .record = 0,
                .stale = entry.stale,
                .measuring = entry.walk.valid(),
                .measured = entry.measuredAt,
                .ancestorBudget = entry.walked == MeasurePriority::Ancestor
            }
        );
      }
    }
    state.latestView = std::move(view);
  }
  return state.latestView;
}

luciole::MeasureFind luciole::MeasureView::find(const Location& folder) const {
  const auto found = luciole::measure_cache::locate(folder, [this](const std::string& uri) -> const MeasureTable* {
    const auto table = m_tables.find(uri);
    return table != m_tables.end() ? table->second.table.get() : nullptr;
  });
  if (!found) {
    return {};
  }
  auto result = m_tables.at(found->uri);
  result.record = found->record;
  return result;
}

void luciole::MeasureCache::invalidate(const Location& location) {
  bool changed = false;
  for (auto& [uri, entry] : m_state->entries) {
    if (entry.location == location || location.isInside(entry.location)) {
      changed = changed || !entry.stale;
      entry.stale = true;
      entry.changedDuringWalk = entry.walk.valid();
    }
  }
  if (changed) {
    m_state->touched();
    m_state->notify();
  }
}

void luciole::MeasureCache::clear() {
  auto& state = *m_state;
  state.entries.clear(); // the handles go with their entries, and the last handle of a walk cancels it
  state.charged = 0;
  state.recent.clear();
  state.walking.clear();
  ++state.dropped;
  state.touched();
  state.notify();
}

std::uint64_t luciole::MeasureCache::drops() const { return m_state->dropped; }

luciole::MeasureCache::Lease luciole::MeasureCache::lease(const Location& folder) {
  Lease lease;
  lease.m_state = m_state;
  lease.m_uri = folder.uri();
  ++m_state->leases[lease.m_uri];
  return lease;
}

luciole::MeasureCache::Lease::~Lease() { reset(); }

luciole::MeasureCache::Lease::Lease(Lease&& other) noexcept
    : m_state(std::move(other.m_state)), m_uri(std::exchange(other.m_uri, {})) {}

luciole::MeasureCache::Lease& luciole::MeasureCache::Lease::operator=(Lease&& other) noexcept {
  if (this != &other) {
    reset();
    m_state = std::move(other.m_state);
    m_uri = std::exchange(other.m_uri, {});
  }
  return *this;
}

void luciole::MeasureCache::Lease::reset() {
  if (m_uri.empty()) {
    return;
  }
  if (const auto state = m_state.lock()) {
    state->release(m_uri);
  }
  m_uri.clear();
  m_state.reset();
}

std::uint64_t luciole::MeasureCache::addListener(std::function<void()> changed) {
  const auto id = ++m_state->nextListener;
  m_state->listeners.emplace(id, std::move(changed));
  return id;
}

void luciole::MeasureCache::removeListener(std::uint64_t id) { m_state->listeners.erase(id); }

std::size_t luciole::MeasureCache::tables() const { return m_state->entries.size(); }

std::size_t luciole::MeasureCache::records() const { return m_state->charged; }
