#include "app/wake_watch.h"

#include "core/log.h"

#include <cerrno>
#include <cstring>
#include <ctime>
#include <limits>
#include <sys/timerfd.h>
#include <unistd.h>
#include <utility>

namespace luciole {
  namespace {
    constexpr auto kLog = Logger("wake");
  }

  WakeWatch::ClockCalls WakeWatch::kernelClock() {
    return {
        .create = [] { return ::timerfd_create(CLOCK_REALTIME, TFD_NONBLOCK | TFD_CLOEXEC); },
        .arm =
            [](int fd) {
              itimerspec never{};
              never.it_value.tv_sec = std::numeric_limits<time_t>::max();
              const int flags = TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET;
              return ::timerfd_settime(fd, flags, &never, nullptr) == 0 ? 0 : errno;
            },
        .read =
            [](int fd) {
              std::uint64_t expirations = 0;
              return ::read(fd, &expirations, sizeof(expirations)) < 0 ? errno : 0;
            },
    };
  }

  WakeWatch::WakeWatch(std::function<void()> woke, ClockCalls calls)
      : m_woke(std::move(woke)), m_calls(std::move(calls)), m_fd(m_calls.create()) {
    if (m_fd < 0) {
      giveUp("create", errno);
      return;
    }
    arm();
  }

  WakeWatch::~WakeWatch() {
    if (m_fd >= 0) {
      ::close(m_fd);
    }
  }

  // ECANCELED tells that the clock was set since the last read, and the timer is armed all the same.
  void WakeWatch::arm() {
    if (const int error = m_calls.arm(m_fd); error != 0 && error != ECANCELED) {
      giveUp("arm", error);
    }
  }

  void WakeWatch::giveUp(const char* what, int error) {
    kLog.warn("cannot {} the timer that notices a wake: {}", what, std::strerror(error));
    if (m_fd >= 0) {
      ::close(m_fd);
      m_fd = -1;
    }
  }

  void WakeWatch::doAddPollFds(std::vector<pollfd>& fds) {
    if (m_fd >= 0) {
      fds.push_back({.fd = m_fd, .events = POLLIN, .revents = 0});
    }
  }

  void WakeWatch::dispatch(const std::vector<pollfd>& fds, std::size_t start) {
    if (m_fd < 0 || (fds[start].revents & (POLLIN | POLLERR | POLLHUP | POLLNVAL)) == 0) {
      return;
    }
    const int error = m_calls.read(m_fd);
    if (error == EAGAIN || error == EINTR) {
      return;
    }
    if (error != 0 && error != ECANCELED) {
      giveUp("read", error);
      return;
    }
    arm();
    if (error == ECANCELED) {
      m_woke();
    }
  }
} // namespace luciole
