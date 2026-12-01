#include "i18n/i18n.h"
#include "media/media_player_state.h"

luciole::MediaPlayer::MediaPlayer(AudioOutput audio) : m_state(std::make_unique<State>(audio)) {}

luciole::MediaPlayer::~MediaPlayer() { m_state->closePipeline(); }

bool luciole::MediaPlayer::available() noexcept { return true; }

bool luciole::MediaPlayer::stopsPending() noexcept { return media::pipelineThreadBusy(); }

bool luciole::MediaPlayer::open(const std::string& path) {
  close();
  auto& s = *m_state;
  gchar* uri =
      path.starts_with('/') && !path.contains('\0') ? g_filename_to_uri(path.c_str(), nullptr, nullptr) : nullptr;
  if (uri == nullptr) {
    s.state = MediaState::Error;
    s.error = i18n::tr("media.media-player-gstreamer.only-absolute-paths-of-local-files-are");
    return false;
  }
  s.pipeline = std::make_shared<media::Pipeline>();
  auto& p = *s.pipeline;
  p.path = path;
  p.uri = uri;
  g_free(uri);
  p.audio = s.audio;
  p.volume = s.volume;
  p.muted = s.muted;
  p.boxWidth = s.boxWidth;
  p.boxHeight = s.boxHeight;
  if (s.tapRate > 0) {
    s.tap = media::makeAudioTap(s.tapRate, s.tapLength);
    p.tap = s.tap;
  }
  s.listen();
  s.state = MediaState::Loading;
  media::start(s.pipeline);
  return true;
}

void luciole::MediaPlayer::close() {
  m_state->closePipeline();
  m_state->state = MediaState::Idle;
  m_state->error.clear();
}

void luciole::MediaPlayer::play() {
  auto& s = *m_state;
  if (!s.pipeline) {
    return;
  }
  if (s.state == MediaState::Ended) {
    s.requestSeek(0, SeekMode::Exact);
  }
  s.lastRestart.reset();
  s.wantPlay = true;
  s.request([](media::Pipeline& p) { p.target = GST_STATE_PLAYING; });
  if (s.state == MediaState::Paused || s.state == MediaState::Ended) {
    s.state = MediaState::Playing;
  }
}

void luciole::MediaPlayer::pause() {
  auto& s = *m_state;
  if (!s.pipeline) {
    return;
  }
  s.wantPlay = false;
  s.request([](media::Pipeline& p) { p.target = GST_STATE_PAUSED; });
  if (s.state == MediaState::Playing) {
    s.state = MediaState::Paused;
  }
}

void luciole::MediaPlayer::seek(double seconds, SeekMode mode) {
  auto& s = *m_state;
  if (!s.pipeline || std::isnan(seconds)) {
    return;
  }
  seconds = std::max(seconds, 0.0);
  if (s.duration > 0) {
    seconds = std::min(seconds, s.duration);
  }
  if (s.state == MediaState::Loading) {
    s.pendingSeek = std::pair{seconds, mode};
    s.lastPosition = seconds;
    return;
  }
  if (s.state == MediaState::Ended) {
    s.state = MediaState::Paused;
  }
  s.lastRestart.reset();
  s.restarting = false;
  s.requestSeek(seconds, mode);
}

void luciole::MediaPlayer::setVolume(double volume) {
  if (std::isnan(volume)) {
    return;
  }
  m_state->volume = std::clamp(volume, 0.0, 1.0);
  m_state->request([volume = m_state->volume](media::Pipeline& p) { p.volume = volume; });
}

void luciole::MediaPlayer::setMuted(bool muted) {
  m_state->muted = muted;
  m_state->request([muted](media::Pipeline& p) { p.muted = muted; });
}

void luciole::MediaPlayer::setLoop(bool loop) { m_state->loop = loop; }

void luciole::MediaPlayer::setFrameSize(int width, int height) {
  m_state->boxWidth = std::clamp(width, 0, kMaxMediaFrameSide);
  m_state->boxHeight = std::clamp(height, 0, kMaxMediaFrameSide);
  m_state->request([w = m_state->boxWidth, h = m_state->boxHeight](media::Pipeline& p) {
    p.boxWidth = w;
    p.boxHeight = h;
  });
}

std::optional<luciole::MediaFrame> luciole::MediaPlayer::takeFrame() {
  return m_state->pipeline ? media::takeFrame(*m_state->pipeline) : std::nullopt;
}

bool luciole::MediaPlayer::startAudioTap(int rate, int length) {
  auto& s = *m_state;
  if (rate < kMinAudioTapRate || rate > kMaxAudioTapRate || length < 1 || length > rate) {
    stopAudioTap();
    return false;
  }
  if (rate == s.tapRate && length == s.tapLength) {
    return true;
  }
  s.tapRate = rate;
  s.tapLength = length;
  s.tap = s.pipeline ? media::makeAudioTap(rate, length) : nullptr;
  s.request([tap = s.tap](media::Pipeline& p) { p.tap = tap; });
  return true;
}

void luciole::MediaPlayer::stopAudioTap() {
  auto& s = *m_state;
  s.tapRate = 0;
  s.tapLength = 0;
  if (s.tap) {
    s.tap.reset();
    s.request([](media::Pipeline& p) { p.tap.reset(); });
  }
}

luciole::AudioWindow luciole::MediaPlayer::copyAudioWindow(std::span<float> samples) {
  auto& s = *m_state;
  if (!s.tap || !s.pipeline || samples.empty() || s.state == MediaState::Loading) {
    return {};
  }
  std::optional<std::int64_t> heard;
  if (GstElement* element = media::elementRef(*s.pipeline)) {
    gint64 at = 0;
    if (gst_element_query_position(element, GST_FORMAT_TIME, &at) != FALSE && at >= 0) {
      heard = at;
    }
    gst_object_unref(element);
  }
  return media::copyAudioWindow(*s.tap, heard, samples);
}

luciole::MediaState luciole::MediaPlayer::state() const noexcept { return m_state->state; }

const std::string& luciole::MediaPlayer::error() const noexcept { return m_state->error; }

double luciole::MediaPlayer::duration() const noexcept { return m_state->duration; }

double luciole::MediaPlayer::position() const {
  const auto& s = *m_state;
  if (!s.pipeline) {
    return 0;
  }
  if (s.state == MediaState::Ended) {
    return s.duration;
  }
  if (s.seeking || s.state == MediaState::Loading) {
    return s.lastPosition;
  }
  if (const auto at = s.queryPosition()) {
    s.lastPosition = *at;
  }
  return s.lastPosition;
}

double luciole::MediaPlayer::volume() const noexcept { return m_state->volume; }

bool luciole::MediaPlayer::muted() const noexcept { return m_state->muted; }

bool luciole::MediaPlayer::loop() const noexcept { return m_state->loop; }

bool luciole::MediaPlayer::hasVideo() const noexcept { return m_state->video; }

bool luciole::MediaPlayer::soundDeviceMissing() const noexcept { return m_state->soundMissing; }

bool luciole::MediaPlayer::reopensInPlace() const {
  return !m_state->pipeline || media::reopensInPlace(*m_state->pipeline);
}

bool luciole::MediaPlayer::seeking() const noexcept { return m_state->seeking; }

void luciole::MediaPlayer::setChangedCallback(std::function<void()> callback) {
  m_state->changed = std::move(callback);
}

void luciole::MediaPlayer::setFrameCallback(std::function<void()> callback) { m_state->frame = std::move(callback); }

const std::string& luciole::MediaPlayer::missingPicture() const noexcept { return m_state->missingPicture; }
