#pragma once

#include "core/timer_manager.h"
#include "media/media_player.h"
#include "media/media_probe.h"
#include "render/core/texture_handle.h"
#include "render/scene/node.h"
#include "ui/controls/audio_visual_view.h"
#include "ui/controls/media_bar_keys.h"
#include "ui/palette.h"
#include "ui/signal.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

class Button;
class Flex;
class ImageNode;
namespace luciole {
  class PreviewFrame;
}
class InputArea;
class Label;
class MediaPositionBar;
struct LoadedImageFile;

// A video or audio file in a preview: the owner's poster until Play is pressed, then the decoded frames, with play
// and pause, a position bar that seeks by click and drag, elapsed and total time, and mute. A sound file without a
// cover shows a large sound glyph; while it plays, or is paused after playing, its visual takes the stage unless the
// visualizer is off, and two buttons beside Mute turn the visualizer on and off and choose the visual. A loop button
// beside Mute, for video and sound alike, makes a file that reaches its end play again from the start. In a row too
// narrow for them the times give way first, then the visual button, so the position bar keeps its room. A click on
// the picture plays or pauses, before the first Play too, and takes the keyboard; Space then toggles. Left and Right
// seek five seconds. A click on any control of the bar takes the keyboard the same way; Tab reaches the buttons, which
// Enter and Space then press. Before Play the view reads only the container's facts, off the main context. The pipeline
// stops and is freed when the view is hidden, its file changes or it is destroyed. Without playback in the build, only
// the poster shows. A sound file that fails shows the reason on the stage and the bar as before Play; any other failure
// replaces the time with its reason.
class MediaView final : public Node {
public:
  static constexpr float kMinScale = 0.1F;
  static constexpr float kMaxScale = 4.0F;
  static constexpr double kSeekStep = 5;
  // How often the time and the position bar follow playback; nothing runs while paused.
  static constexpr std::chrono::milliseconds kClockInterval{250};
  // A seek in flight this long shows "Seeking..." beside the time; the watch looks every kSeekWatchInterval.
  static constexpr std::chrono::milliseconds kSeekNoticeDelay{300};
  static constexpr std::chrono::milliseconds kSeekWatchInterval{100};
  // A frame this much before the place a reopened file goes on from still counts as at it.
  static constexpr double kFrameSlack = 0.5;

  // A video that sits paused or ended this long gives its pipeline back; its last frame, time and bar stay.
  static constexpr std::chrono::milliseconds kIdleRelease{30'000};

  // `surface` is the role of the background the view sits on; the picture's frame rounds into it.
  explicit MediaView(ColorRole surface, luciole::AudioOutput audio = luciole::AudioOutput::System);
  ~MediaView() override;

  MediaView(const MediaView&) = delete;
  MediaView& operator=(const MediaView&) = delete;
  MediaView(MediaView&&) = delete;
  MediaView& operator=(MediaView&&) = delete;

  // The absolute path of the file to play. Another path stops playback, drops the poster and reads the new file's
  // facts while the view is shown.
  void setSource(const std::string& path);
  // Shown until Play and whenever playback stops; empty shows none. Rows are width * 4 bytes of RGBA.
  void setPoster(std::shared_ptr<const LoadedImageFile> poster);
  // The owner says when the view leaves the screen: it then stops, frees its pipeline, drops a facts read and
  // releases its textures. A view whose ancestor is hidden while it plays stops the same way.
  void setShown(bool shown);
  void setTextSize(float size);
  // The picture's size as a factor: 1 fits the stage, a larger one enlarges the picture, the poster and the playing
  // frames alike, past the stage, and a smaller one shrinks it. Clamped to [kMinScale, kMaxScale]; a scale that is not
  // finite and positive is ignored. A picture larger than the stage scrolls with the wheel and pans when dragged, a
  // click without a drag still plays and pauses, and a new scale keeps the point at the stage's center in place. The
  // sound glyph follows the scale.
  void setPreviewScale(float scale);
  // Logical pixels, clamped to the picture.
  void scrollTo(float x, float y);
  // Whether the file plays again from the start when it ends. It shows on the loop button and applies at once to a
  // playing file and to each file played later; the owner's call does not run onLoopChosen. Off at first.
  void setLoop(bool loop);

  // Runs when facts() changed. It must not destroy the view.
  std::function<void()> onFactsChanged;
  // With preflight on, the file is opened in a player that makes no sound as soon as its details are read, so a file
  // that cannot be played says why before anyone presses Play, and a playing time the container does not state is
  // found. `onUnplayable` then runs once, with the player's own words, unless Play was asked first; the view's owner
  // may replace the view in answer, but not from inside the callback.
  void setPreflight(bool on) { m_preflight = on; }
  // The silent player of that check is open.
  bool checking() const noexcept { return m_checker != nullptr; }
  std::function<void(const std::string& reason)> onUnplayable;
  // Runs after the loop button changed the choice, which is already applied. It must not destroy the view.
  std::function<void(bool)> onLoopChosen;

  // The player while one exists: from Play until the view stops.
  const luciole::MediaPlayer* player() const noexcept { return m_player.get(); }
  // The time limits of the first facts read and of the one more try after it timed out; for tests.
  void setProbeLimits(std::chrono::milliseconds first, std::chrono::milliseconds retry) {
    m_firstLimit = first;
    m_retryLimit = retry;
  }
  // How long a seek takes before "Seeking..." shows; for tests.
  void setSeekNoticeDelay(std::chrono::milliseconds delay) { m_seekNoticeDelay = delay; }
  // How long a paused or ended video waits before it gives its pipeline back; for tests.
  void setIdleRelease(std::chrono::milliseconds idle) { m_idleRelease = idle; }
  // The pipeline was given back and the view shows the last frame; Play or a seek opens the file again.
  bool parked() const noexcept { return m_parked.has_value(); }
  // The details could not be read in time, also on the one more try.
  bool detailsUnread() const noexcept { return m_factsFailed; }
  // What is known of the file: its container's facts, and the playing time the player found.
  const luciole::MediaFacts& facts() const noexcept { return m_facts; }
  float previewScale() const noexcept { return m_scale; }
  float scrollX() const noexcept { return m_scrollX; }
  float scrollY() const noexcept { return m_scrollY; }
  // 0 while the picture fits that way.
  float maxScrollX() const noexcept { return std::max(0.0F, m_shownSize.first - m_boxSize.first); }
  float maxScrollY() const noexcept { return std::max(0.0F, m_shownSize.second - m_boxSize.second); }
  // The picture's frame, whose visible part and outline tests read.
  const luciole::PreviewFrame& frame() const noexcept { return *m_frame; }
  // Whether the picture shows a decoded frame rather than the poster.
  bool showsFrame() const noexcept { return m_showingFrame; }
  bool showsPoster() const noexcept { return !m_showingFrame && m_posterTexture.valid(); }
  // Whether the stage shows the sound glyph: a file with sound only, no cover, no error and no visual.
  bool showsSoundGlyph() const noexcept { return m_visual->showsGlyph(); }
  // The pixel size of the frame shown; zeros while none shows.
  std::pair<int, int> framePixels() const noexcept {
    return m_showingFrame ? std::pair(m_frameTexture.width, m_frameTexture.height) : std::pair(0, 0);
  }
  Button& playButton() const noexcept { return *m_play; }
  Button& muteButton() const noexcept { return *m_mute; }
  Button& loopButton() const noexcept { return *m_loopButton; }
  bool loop() const noexcept { return m_looping; }
  MediaPositionBar& positionBar() const noexcept { return *m_bar; }
  InputArea& stageArea() const noexcept { return *m_stageArea; }
  const Label& elapsedLabel() const noexcept { return *m_elapsed; }
  const Label& totalLabel() const noexcept { return *m_total; }
  // An error in place of the time, or the note that no sound device was found beside it.
  const Label& messageLabel() const noexcept { return *m_message; }
  // The reason a sound file failed, in the middle of the stage where its glyph was; hidden otherwise.
  const Label& stageNotice() const noexcept { return *m_notice; }
  // The sound visualizer: its choice, its two buttons and whether it takes the stage.
  AudioVisualView& audioVisual() const noexcept { return *m_visual; }

private:
  void doLayout(Renderer& renderer) override;
  void doInvalidateGpuResources(Renderer& renderer) override;

  void togglePlay();
  void preflight();
  void judgeDecoders();
  void checkChanged();
  void dropChecker();
  void onKey(const InputArea::KeyData& key);
  bool openPlayer();
  void start();
  void stop();
  bool idleVideo() const;
  void watchIdle();
  void park();
  bool wake();
  double knownDuration() const;
  void seekBy(double seconds);
  void scrub(double fraction, luciole::SeekMode mode, bool done);
  void playerChanged();
  void refreshControls();
  void refreshMessage(bool failed);
  void refreshNotice(bool shown);
  void fitTimes(Renderer& renderer, float width);
  void showTimes();
  void refreshPosition();
  void watchSeek();
  void seekTick();
  void clearSeek();
  void followClock();
  void readFacts();
  void factsArrived(std::optional<luciole::MediaFacts> facts);
  void scheduleCatchUp();
  void catchUp();
  bool onScreen() const;
  bool soundOnly() const;
  void uploadPoster();
  void showFrame(const luciole::MediaFrame& frame);
  void showPoster();
  // Frames the picture in the stage less the room for its shadow, fitted by the texture's shape; returns the box.
  std::pair<float, float> placePicture(Renderer& renderer, float width, float stage);
  void releaseFrame();
  void releasePoster();
  void wireStage();
  void pressStage(float x, float y, bool pressed);
  void dragStage(float x, float y);

  luciole::AudioOutput m_audio;
  MediaBarKeys m_barKeys;
  std::string m_path;
  std::shared_ptr<const LoadedImageFile> m_poster;
  std::unique_ptr<luciole::MediaPlayer> m_player;
  luciole::MediaFactsProbe m_probe;
  luciole::MediaFacts m_facts;
  luciole::PreviewFrame* m_frame = nullptr;
  ImageNode* m_picture = nullptr;
  AudioVisualView* m_visual = nullptr;
  InputArea* m_stageArea = nullptr;
  Flex* m_controls = nullptr;
  Button* m_play = nullptr;
  Label* m_elapsed = nullptr;
  MediaPositionBar* m_bar = nullptr;
  Label* m_total = nullptr;
  Label* m_message = nullptr;
  Label* m_notice = nullptr;
  Button* m_mute = nullptr;
  Button* m_loopButton = nullptr;
  Renderer* m_renderer = nullptr;
  TextureHandle m_posterTexture;
  TextureHandle m_frameTexture;
  std::pair<int, int> m_stagePixels{0, 0};
  std::pair<int, int> m_askedPixels{-1, -1};
  Timer m_clock;     // follows playback while it plays
  Timer m_seekWatch; // runs while a seek is in flight
  std::chrono::steady_clock::time_point m_seekSince;
  bool m_seekShown = false; // the seek note shows
  Timer m_catchUp;          // the work a frame notice, a poster or a new size leaves for the next turn of the main loop
  float m_textSize;
  float m_scale = 1;
  float m_scrollX = 0;
  float m_scrollY = 0;
  std::pair<float, float> m_shownSize{0, 0}; // the picture at the scale, and the box it is seen in, in logical pixels
  std::pair<float, float> m_boxSize{0, 0};
  std::optional<std::pair<float, float>> m_anchor; // the picture's point, in fractions, to keep at the box's center
  float m_panX = 0;
  float m_panY = 0;
  bool m_panning = false;
  bool m_panned = false; // the last press moved the picture, so its click does not play
  double m_dragSeconds = 0;
  long long m_shownSecond = -1;
  bool m_factsRead = false;    // a facts read finished for this path
  bool m_factsRetried = false; // the first read timed out and the one more try was made
  bool m_factsFailed = false;  // the one more try timed out too: the details stay unknown
  std::chrono::milliseconds m_firstLimit{luciole::MediaFactsProbe::kTimeLimit};
  std::chrono::milliseconds m_retryLimit{luciole::MediaFactsProbe::kRetryLimit};
  // Where the file stood when its pipeline was given back, until the player that took its place has loaded.
  struct Parked {
    double at = 0;
    double duration = 0;
    bool ended = false;
  };
  std::optional<Parked> m_parked;
  // While a parked file opens again: where it goes on from. Frames from before that place are not shown.
  std::optional<double> m_awaiting;
  Timer m_idle; // waits kIdleRelease after the video paused or ended
  std::chrono::milliseconds m_idleRelease = kIdleRelease;
  std::chrono::milliseconds m_seekNoticeDelay = kSeekNoticeDelay;
  bool m_shown = true;
  bool m_muted = false;
  bool m_looping = false;
  bool m_timesWanted = true;   // the elapsed and total time show unless the file failed
  bool m_timesFit = true;      // the row has room for them beside a usable position bar
  bool m_choiceWanted = false; // a sound file shows the visual button, unless it failed
  bool m_choiceFit = true;     // the row has room for it once the times are gone
  bool m_dragging = false;
  bool m_playRequested = false;                    // Play was asked for and not paused since
  bool m_preflight = false;                        // open the file paused once its details are read
  bool m_preflighted = false;                      // that open was made for this path
  std::unique_ptr<luciole::MediaPlayer> m_checker; // the player of that open, until it settles
  Timer m_checkDone;
  Timer m_checkLimit;         // frees the check player with no verdict after the probe's time limit
  std::string m_pictureNote;  // the probe found no decoder for the picture while the sound has one
  bool m_checkWanted = false; // the probe left something the check player can find out
  bool m_playAsked = false;   // Play was asked for this path
  bool m_posterPending = false;
  bool m_showingFrame = false;
  Signal<>::ScopedConnection m_paletteConn;
};
