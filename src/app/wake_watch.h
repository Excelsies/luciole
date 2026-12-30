#pragma once

#include "core/poll_source.h"

#include <functional>

namespace luciole {
  // Tells the event loop when the computer woke from sleep, without ever waking it itself: a timer on the real time
  // clock that never expires, which the kernel cancels when that clock is set and on every resume. A change of the
  // clock by hand or by time synchronization reads the same way.
  class WakeWatch final : public PollSource {
  public:
    // The kernel's side, which a test replaces as setting the clock takes privileges. `create` gives a nonblocking
    // descriptor, or -1 with errno; `arm` and `read` give 0 or the error number.
    struct ClockCalls {
      std::function<int()> create;
      std::function<int(int)> arm;
      std::function<int(int)> read;
    };
    static ClockCalls kernelClock();

    // Without a timer the reason is logged and `woke` is never called.
    explicit WakeWatch(std::function<void()> woke, ClockCalls calls = kernelClock());
    ~WakeWatch() override;
    WakeWatch(const WakeWatch&) = delete;
    WakeWatch& operator=(const WakeWatch&) = delete;

    void dispatch(const std::vector<pollfd>& fds, std::size_t start) override;

  protected:
    void doAddPollFds(std::vector<pollfd>& fds) override;

  private:
    void arm();
    void giveUp(const char* what, int error);

    std::function<void()> m_woke;
    ClockCalls m_calls;
    int m_fd = -1;
  };
} // namespace luciole
