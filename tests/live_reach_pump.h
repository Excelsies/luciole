#pragma once

#include "event_loop/glib_poll_source.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <poll.h>
#include <source_location>
#include <vector>

namespace luciole::test {
  // Runs the main context of the test: its timers, workers and file monitors, as the application's loop does.
  // `each` runs after every step, as the page does once per frame.
  class Pump {
  public:
    explicit Pump(std::function<void()> each = {}) : m_each(std::move(each)) {}

    void until(const std::function<bool()>& done, std::source_location where = std::source_location::current()) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
      while (!done()) {
        if (std::chrono::steady_clock::now() >= deadline) {
          failCheck("the wait ended", where);
        }
        once();
      }
    }
    void once() {
      std::vector<pollfd> fds;
      const auto start = m_source.addPollFds(fds);
      const int requested = m_source.pollTimeoutMs();
      check(::poll(fds.data(), fds.size(), requested < 0 ? 10 : std::min(requested, 10)) >= 0, "poll");
      m_source.dispatch(fds, start);
      if (m_each) {
        m_each();
      }
    }
    void quiet(int steps = 30) {
      for (int i = 0; i < steps; ++i) {
        once();
      }
    }

  private:
    GlibPollSource m_source;
    std::function<void()> m_each;
  };
} // namespace luciole::test
