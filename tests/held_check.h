#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>

namespace luciole::test {
  // The check a count or a walk makes before it reads a folder (upstream's seam for network folders): a folder named
  // `name` ("*" for any) waits here until released, so the job stays running while the test changes the listing.
  // `entries` counts the jobs that reached the check for a held name, so a repeat of a job can be told from one.
  class HeldCheck {
  public:
    bool check(const std::string& path) {
      std::unique_lock lock(m_mutex);
      if (m_name.empty() || (m_name != "*" && !path.ends_with("/" + m_name))) {
        return false;
      }
      m_entered = true;
      ++m_entries;
      const auto turn = m_turn;
      m_changed.wait_for(lock, std::chrono::seconds(10), [&] { return m_name.empty() || m_turn != turn; });
      return false;
    }
    void on(const std::string& name) {
      const std::scoped_lock lock(m_mutex);
      m_name = name;
      m_entered = false;
      m_entries = 0;
    }
    // The jobs held now go on; the name stays held for the jobs that come after.
    void letPass() {
      {
        const std::scoped_lock lock(m_mutex);
        ++m_turn;
      }
      m_changed.notify_all();
    }
    void release() {
      {
        const std::scoped_lock lock(m_mutex);
        m_name.clear();
      }
      m_changed.notify_all();
    }
    bool entered() {
      const std::scoped_lock lock(m_mutex);
      return m_entered;
    }
    int entries() {
      const std::scoped_lock lock(m_mutex);
      return m_entries;
    }
    ~HeldCheck() { release(); }

  private:
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::string m_name;
    bool m_entered = false;
    int m_entries = 0;
    int m_turn = 0;
  };
} // namespace luciole::test
