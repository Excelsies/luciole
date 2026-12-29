#include "ui/controls/media_view.h"

#include <utility>

// Reading what the container says of the file. The first read has the probe's usual time limit. When it ends because
// the time ran out, which says nothing of the file, one more read follows with a longer limit, as the first one
// loaded GStreamer's plugins; the message says it is still reading meanwhile. When that times out too, the details
// stay unknown and the note says they took too long, and the file stays a player: only the silent check player, started
// at the first time-out and freed after the probe's time limit, can give a verdict on it. Never more than these two
// reads for a path, and none for a file that is not media, which ends at once. Choosing the file again after a failure
// reads again.
void MediaView::readFacts() {
  if (m_path.empty() || m_factsRead || !m_shown || m_probe.busy()) {
    return;
  }
  const auto limit = m_factsRetried ? m_retryLimit : m_firstLimit;
  m_probe.start(m_path, [this](std::optional<luciole::MediaFacts> facts) { factsArrived(std::move(facts)); }, limit);
}

// Keeps a playing time the player found when the container states none.
void MediaView::factsArrived(std::optional<luciole::MediaFacts> facts) {
  if (!facts && m_probe.timedOut()) {
    if (!m_factsRetried) {
      m_factsRetried = true;
      readFacts();
      m_checkWanted = true; // the silent player says what the probe could not, without waiting for the longer read
      preflight();
    } else {
      m_factsRead = true;
      m_factsFailed = true;
      m_checkWanted = true;
      preflight();
    }
    refreshControls();
    return;
  }
  m_factsRead = true;
  if (facts) {
    facts->seconds = facts->seconds > 0 ? facts->seconds : m_facts.seconds;
    m_facts = *facts;
  }
  m_checkWanted = !facts || (!facts->video && !facts->audio) || facts->seconds <= 0;
  judgeDecoders();
  preflight();
  refreshControls(); // also clears "still reading" when the retry ends with nothing
  if (facts && onFactsChanged) {
    onFactsChanged();
  }
}

// What the probe's registry lookup says before anyone presses Play: when no stream of the file has a decoder installed
// the whole-file sentence is the verdict, and no player is needed to find it; when only the picture has none while the
// sound has, the file stays a player and the note about the picture shows.
void MediaView::judgeDecoders() {
  m_pictureNote.clear();
  const bool noPicture = !m_facts.video || !m_facts.missingVideo.empty();
  const bool noSound = !m_facts.audio || !m_facts.missingAudio.empty();
  if (!m_facts.video && !m_facts.audio) {
    return;
  }
  if (noPicture && noSound) {
    m_checkWanted = false;
    if (m_preflight && !m_playAsked && onUnplayable) {
      onUnplayable(!m_facts.missingVideo.empty() ? m_facts.missingVideo : m_facts.missingAudio);
    }
    return;
  }
  m_pictureNote = m_facts.missingVideoNote;
}

// Opens the file in a silent player when the probe failed, timed out or found no stream or no length: the player says
// why, or finds the length. A file the probe described in full is not opened again. It is freed after the probe's time
// limit with no verdict.
void MediaView::preflight() {
  if (!m_preflight
      || !m_checkWanted
      || m_preflighted
      || m_checker
      || !m_shown
      || m_path.empty()
      || !luciole::MediaPlayer::available()) {
    return;
  }
  m_preflighted = true;
  m_checker = std::make_unique<luciole::MediaPlayer>(luciole::AudioOutput::Silent);
  m_checker->setChangedCallback([this] { checkChanged(); });
  m_checkLimit.start(luciole::MediaFactsProbe::kTimeLimit, [this] { dropChecker(); });
  (void)m_checker->open(m_path); // a refusal leaves the player in its Error state, which checkChanged reads
  checkChanged();
}

void MediaView::dropChecker() {
  m_checkLimit.stop();
  m_checkDone.stop();
  m_checker.reset();
}

// The checking player's state changed. It is freed from a timer, never from its own callback.
void MediaView::checkChanged() {
  if (!m_checker || m_checkDone.active()) {
    return;
  }
  const auto state = m_checker->state();
  if (state == luciole::MediaState::Loading || state == luciole::MediaState::Idle) {
    return;
  }
  m_checkDone.start(std::chrono::milliseconds{0}, [this] {
    m_checkLimit.stop();
    const auto checker = std::move(m_checker);
    if (!checker) {
      return;
    }
    if (checker->state() == luciole::MediaState::Error) {
      if (!m_playAsked && onUnplayable) {
        onUnplayable(checker->error());
      }
    } else if (checker->duration() > 0 && m_facts.seconds <= 0) {
      m_facts.seconds = checker->duration();
      refreshControls();
      if (onFactsChanged) {
        onFactsChanged();
      }
    }
  });
}
