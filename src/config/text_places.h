#pragma once

#include "config/text_place_store.h"
#include "fs/location.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace luciole {
  // Where the files edited last were left, for all pages. It is read and written on a serial background worker, and
  // answers from memory; until it is read no file has a place. Main thread only.
  class TextPlaceService {
  public:
    explicit TextPlaceService(std::filesystem::path path);
    // A write that is due still happens; the worker keeps its state alive until it finishes.
    ~TextPlaceService();
    TextPlaceService(const TextPlaceService&) = delete;
    TextPlaceService& operator=(const TextPlaceService&) = delete;

    // Off until this turns it on, which reads the places. Off, no file has a place, and none is kept or written.
    void setEnabled(bool enabled);
    // None for a file that is not known, or was left at its start.
    std::optional<TextPlace> lookup(const Location& file) const;
    // Written at once, unless it is what is known.
    void leave(const Location& file, TextPlace place);
    // Forgets all places, on or off, and the file goes. `cleared` hears from the main loop once that is done or has
    // failed, which error() then says.
    void clear(std::function<void()> cleared);
    // A read or a write runs, or a place waits for one.
    bool busy() const;
    // The problem of the last read or write, or empty.
    const std::string& error() const;

  private:
    struct State;
    std::shared_ptr<State> m_state;
  };
} // namespace luciole
