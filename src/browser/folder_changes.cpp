#include "browser/workbench_services.h"
#include "fs/directory_watch.h"

#include <algorithm>
#include <filesystem>
#include <glib.h>
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct luciole::FolderChanges::State : std::enable_shared_from_this<State> {
  explicit State(std::chrono::milliseconds wait) : interval(wait) {}
  ~State() { clear(); }
  State(const State&) = delete;
  State& operator=(const State&) = delete;

  std::chrono::milliseconds interval;
  Changed changed;
  std::unique_ptr<DirectoryWatch> watch;
  std::filesystem::path folder;
  std::vector<std::string> names; // at most kNames + 1
  bool whole = false;
  GSource* timer = nullptr;

  void clear() {
    watch.reset();
    names.clear();
    whole = false;
    if (auto* source = std::exchange(timer, nullptr)) {
      g_source_destroy(source);
      g_source_unref(source);
    }
  }

  void collect(const std::filesystem::path& path) {
    if (path == folder) {
      whole = true;
    } else if (path.parent_path() == folder) {
      if (auto name = path.filename().string(); !whole && !std::ranges::contains(names, name)) {
        names.push_back(std::move(name));
        whole = names.size() > kNames;
      }
    } else {
      return;
    }
    if (timer == nullptr) {
      schedule();
    }
  }

  void schedule() {
    timer = g_timeout_source_new(static_cast<guint>(std::max<std::int64_t>(1, interval.count())));
    g_source_set_callback(
        timer,
        [](gpointer data) -> gboolean {
          const auto state = static_cast<std::weak_ptr<State>*>(data)->lock();
          if (state && state->timer != nullptr) {
            g_source_unref(std::exchange(state->timer, nullptr));
            state->handOver();
          }
          return G_SOURCE_REMOVE;
        },
        new std::weak_ptr<State>(weak_from_this()),
        [](gpointer data) { delete static_cast<std::weak_ptr<State>*>(data); }
    );
    g_source_attach(timer, g_main_context_default());
  }

  void handOver() {
    auto taken = std::exchange(names, {});
    const bool all = std::exchange(whole, false);
    if (all) {
      taken.clear();
    }
    const auto callback = changed;
    if (callback) {
      callback(taken, all);
    }
  }
};

luciole::FolderChanges::FolderChanges(std::chrono::milliseconds interval)
    : m_state(std::make_shared<State>(interval)) {}

luciole::FolderChanges::~FolderChanges() { stop(); }

void luciole::FolderChanges::watch(const Location& folder) {
  auto& state = *m_state;
  state.clear();
  const auto path = folder.nativePath();
  if (!path) {
    return;
  }
  state.folder = *path;
  state.watch = DirectoryWatch::start(state.folder, [weak = std::weak_ptr<State>(m_state)](const auto& changed) {
    if (const auto owner = weak.lock()) {
      owner->collect(changed);
    }
  });
}

void luciole::FolderChanges::stop() {
  m_state->clear();
  m_state->changed = {};
}

void luciole::FolderChanges::setChangedCallback(Changed changed) { m_state->changed = std::move(changed); }
