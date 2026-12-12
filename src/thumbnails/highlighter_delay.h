#pragma once

#include <chrono>
#include <functional>

// When the external highlighter starts: not while the selection moves from file to file, only once the same file has
// stayed the selection.
namespace luciole {
  inline constexpr std::chrono::milliseconds kHighlighterDelay{150};

  // One start that waits on the main context. Arming it again, cancelling it or destroying it drops the start that
  // waited; a start that ran leaves nothing behind. Main context only.
  class HighlighterDelay {
  public:
    explicit HighlighterDelay(std::chrono::milliseconds delay = kHighlighterDelay);
    ~HighlighterDelay();
    HighlighterDelay(const HighlighterDelay&) = delete;
    HighlighterDelay& operator=(const HighlighterDelay&) = delete;
    HighlighterDelay(HighlighterDelay&&) = delete;
    HighlighterDelay& operator=(HighlighterDelay&&) = delete;

    // Runs `start` once the delay has passed, in place of a start that still waits.
    void arm(std::move_only_function<void()> start);
    void cancel();
    // A start waits.
    bool pending() const { return m_source != 0; }

  private:
    std::chrono::milliseconds m_delay;
    unsigned m_source = 0; // the main context's timeout source of the waiting start
    std::move_only_function<void()> m_start;
  };
} // namespace luciole
