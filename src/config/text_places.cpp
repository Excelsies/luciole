#include "config/text_places.h"

#include "core/log.h"
#include "fs/background_job.h"

#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

namespace {
  constexpr Logger kLog("text-places");
}

// The jobs hold it strongly, so what was left before the service went is still written.
struct luciole::TextPlaceService::State : std::enable_shared_from_this<State> {
  struct Result {
    std::vector<TextPlaceEntry> entries;
    std::string error;
  };
  explicit State(std::filesystem::path path) : store(std::move(path)) {}
  TextPlaceStore store; // used only by the one running job
  std::vector<TextPlaceEntry> entries;
  std::vector<TextPlaceEntry> waiting; // left before the places were read
  std::string error;
  bool enabled = false;
  bool loaded = false;
  bool active = false;
  bool dirty = false;
  bool clearNeeded = false;
  std::vector<std::function<void()>> cleared; // who asked, until none is needed or runs

  void run(std::move_only_function<void()> work) {
    active = true;
    runJob<Result>(
        [owner = shared_from_this(), work = std::move(work)] mutable {
          work();
          const auto& issues = owner->store.issues();
          return Result{
              .entries = owner->store.entries(), .error = issues.empty() ? std::string{} : issues.front().format()
          };
        },
        [owner = shared_from_this()](JobResult<Result> result) { owner->done(std::move(result)); }
    );
  }

  void done(JobResult<Result> result) {
    active = false;
    error = result ? std::move(result->error) : result.error().message;
    if (!error.empty()) {
      kLog.warn("where edited files were left: {}", error);
    }
    if (!std::exchange(loaded, true)) {
      if (result && !clearNeeded) {
        entries = std::move(result->entries);
      }
      for (auto& entry : std::exchange(waiting, {})) {
        put(std::move(entry));
      }
    }
    if (!clearNeeded) {
      for (const auto& callback : std::exchange(cleared, {})) {
        callback();
      }
    }
    pump();
  }

  void pump() {
    if (active) {
      return;
    }
    if (std::exchange(clearNeeded, false)) {
      loaded = true; // there is nothing to read any more
      run([this] { store.clear(); });
    } else if (std::exchange(dirty, false)) {
      run([this, copy = entries] mutable { (void)store.save(std::move(copy)); });
    }
  }

  void put(TextPlaceEntry entry) {
    const bool atStart = entry.place == TextPlace{};
    const auto known = std::ranges::find(entries, entry.uri, &TextPlaceEntry::uri);
    if (known != entries.end() ? *known == entry && known + 1 == entries.end() : atStart) {
      return;
    }
    if (known != entries.end()) {
      entries.erase(known);
    }
    if (!atStart) {
      entries.push_back(std::move(entry));
    }
    if (entries.size() > TextPlaceStore::limit) {
      entries.erase(entries.begin());
    }
    dirty = true;
  }
};

luciole::TextPlaceService::TextPlaceService(std::filesystem::path path)
    : m_state(std::make_shared<State>(std::move(path))) {}

luciole::TextPlaceService::~TextPlaceService() = default;

void luciole::TextPlaceService::setEnabled(bool enabled) {
  m_state->enabled = enabled;
  if (enabled && !m_state->loaded && !m_state->active) {
    m_state->run([state = m_state.get()] { state->store.load(); });
  }
}

std::optional<luciole::TextPlace> luciole::TextPlaceService::lookup(const Location& file) const {
  const auto found = std::ranges::find(m_state->entries, file.uri(), &TextPlaceEntry::uri);
  return m_state->enabled && found != m_state->entries.end() ? std::optional(found->place) : std::nullopt;
}

void luciole::TextPlaceService::leave(const Location& file, TextPlace place) {
  if (!m_state->enabled) {
    return;
  }
  TextPlaceEntry entry{.uri = file.uri(), .place = place};
  if (m_state->loaded) {
    m_state->put(std::move(entry));
    m_state->pump();
  } else {
    m_state->waiting.push_back(std::move(entry));
  }
}

void luciole::TextPlaceService::clear(std::function<void()> cleared) {
  m_state->entries.clear();
  m_state->waiting.clear();
  m_state->dirty = false;
  m_state->clearNeeded = true;
  m_state->cleared.push_back(std::move(cleared));
  m_state->pump();
}

bool luciole::TextPlaceService::busy() const {
  return m_state->active || m_state->dirty || m_state->clearNeeded || !m_state->waiting.empty();
}

const std::string& luciole::TextPlaceService::error() const { return m_state->error; }
