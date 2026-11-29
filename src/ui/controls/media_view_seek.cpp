#include "ui/controls/label.h"
#include "ui/controls/media_view.h"

#include <algorithm>
#include <utility>

namespace {
  using luciole::MediaState;
  using luciole::SeekMode;
} // namespace

// The note that a seek is taking time. A seek that settles within kSeekNoticeDelay shows nothing; one in flight for
// longer puts "Seeking..." in the message label beside the time, until it settles, fails, or the player stops. Each
// new seek starts the wait again.
void MediaView::watchSeek() {
  m_seekSince = std::chrono::steady_clock::now();
  if (m_seekShown) {
    m_seekShown = false;
    refreshControls();
  }
  if (!m_seekWatch.active()) {
    m_seekWatch.startRepeating(kSeekWatchInterval, [this] { seekTick(); });
  }
}

void MediaView::seekTick() {
  // A parked file opening again has its seek pending until it has loaded.
  const bool inFlight = m_player
      && (m_player->seeking() || (m_parked && m_player->state() == luciole::MediaState::Loading))
      && m_player->state() != luciole::MediaState::Error;
  const bool late = inFlight && std::chrono::steady_clock::now() - m_seekSince >= m_seekNoticeDelay;
  if (late != m_seekShown) {
    m_seekShown = late;
    refreshControls();
  }
  if (!inFlight) {
    m_seekWatch.stop();
  }
}

void MediaView::clearSeek() {
  m_seekWatch.stop();
  if (std::exchange(m_seekShown, false)) {
    refreshControls();
  }
}

void MediaView::seekBy(double seconds) {
  if (!wake()) {
    return;
  }
  const auto state = m_player->state();
  if (state == MediaState::Error || (state == MediaState::Loading && !m_parked)) {
    return;
  }
  // From where the player stands, which while a parked file opens is the place it was asked for last.
  double target = m_player->position() + seconds;
  if (const double length = knownDuration(); length > 0) {
    target = std::min(target, length);
  }
  target = std::max(target, 0.0);
  m_player->seek(target);
  if (m_awaiting) {
    m_awaiting = target; // the place a reopened file goes on from is where the latest seek asked
  }
  watchSeek();
  refreshPosition();
  watchIdle(); // the seek is use: it drops the old deadline, and its settling starts a new one
}

void MediaView::scrub(double fraction, SeekMode mode, bool done) {
  if (m_parked) {
    (void)wake();
  }
  const double duration = knownDuration();
  if (!m_player || duration <= 0) {
    return;
  }
  m_dragging = !done;
  m_dragSeconds = std::clamp(fraction, 0.0, 1.0) * duration;
  if (m_player->state() != MediaState::Loading) {
    m_awaiting.reset(); // a seek on a file that has loaded flushes what came before it
  } else if (m_awaiting) {
    m_awaiting = m_dragSeconds;
  }
  m_player->seek(m_dragSeconds, mode);
  watchSeek();
  refreshPosition();
  watchIdle();
}
