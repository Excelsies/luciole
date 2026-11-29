#include "ui/workbench/column_preview_media.h"

#include "formats/file_kind.h"
#include "model/thumbnail_options.h"
#include "thumbnails/thumbnail_service.h"
#include "ui/controls/media_view.h"
#include "ui/workbench/column_preview_card.h"
#include "ui/workbench/column_preview_view.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace luciole {
  namespace {
    // The entry the poster is asked for: a file played by its name, whose type the system does not call video or
    // audio, is asked for as the kind its name says, so the poster takes the video path.
    DirectoryEntry posterEntry(DirectoryEntry entry) {
      const auto type = entry.contentType.value_or("");
      if (!type.starts_with("video/") && !type.starts_with("audio/")) {
        const auto kind = formats::fileKind(entry.name).content;
        if (kind == formats::ContentKind::Video) {
          entry.contentType = "video/x-generic";
        } else if (kind == formats::ContentKind::Audio) {
          entry.contentType = "audio/x-generic";
        }
      }
      return entry;
    }

    // Playback controls over the still, which stands as the poster until Play.
    class MediaLoad final : public ColumnPreviewLoad {
    public:
      MediaLoad(
          ColumnPreviewView& view, const ColumnPreviewRequest& request, ThumbnailService* thumbnails,
          std::function<void()> frameNeeded
      )
          : ColumnPreviewLoad(view, std::move(frameNeeded)), m_entry(posterEntry(request.entry)),
            m_thumbnails(thumbnails), m_slotPixels(request.posterPixels) {
        auto made = std::make_unique<MediaView>(kColumnPreviewSurface);
        m_media = made.get();
        m_media->onFactsChanged = [this] {
          factsChanged();
          needFrame();
        };
        m_media->setPreflight(true);
        m_media->onUnplayable = [this](const std::string& reason) {
          m_unplayable = reason; // shown by update(), which is not inside the view's own callbacks
          needFrame();
        };
        m_media->setSource(request.entry.location().nativePath().value_or(""));
        m_media->setTextSize(request.textSize);
        m_media->setPreviewScale(request.scale);
        m_media->audioVisual().setChoice(request.audioVisual);
        m_media->audioVisual().setModifiers(request.modifiers);
        m_media->audioVisual().onChosen = request.audioVisualChosen;
        m_media->setLoop(request.mediaLoop);
        m_media->onLoopChosen = request.mediaLoopChosen;
        m_view.setContent(std::move(made));
        m_scale = request.scale;
        askPoster();
        m_status = ColumnPreviewStatus::Shown;
        takePoster();
      }
      ~MediaLoad() override { release(); }
      MediaLoad(const MediaLoad&) = delete;
      MediaLoad& operator=(const MediaLoad&) = delete;
      MediaLoad(MediaLoad&&) = delete;
      MediaLoad& operator=(MediaLoad&&) = delete;

      void update() override {
        takePoster();
        showUnplayable();
      }
      void setSize(float textSize, float scale) override {
        if (m_media == nullptr) {
          return; // the sentence follows the size by itself
        }
        m_media->setTextSize(textSize);
        m_media->setPreviewScale(scale);
        m_scale = scale;
        if (sizeClass(wantedPixels()) != sizeClass(m_asked)) {
          askPoster();
        }
      }
      void setAudioVisual(const AudioVisualChoice& choice) override {
        if (m_media != nullptr) {
          m_media->audioVisual().setChoice(choice);
        }
      }
      void setMediaLoop(bool loop) override {
        if (m_media != nullptr) {
          m_media->setLoop(loop);
        }
      }

    private:
      static int sizeClass(int pixels) { return ThumbnailService::pixelSizeClass(pixels, ThumbnailPurpose::Preview); }

      // The slot's longest side at the scale, in buffer pixels.
      int wantedPixels() const {
        const double wanted = std::ceil(static_cast<double>(m_slotPixels) * m_scale);
        return static_cast<int>(std::clamp(std::isfinite(wanted) ? wanted : 1.0, 1.0, double{kMaxPreviewImageSide}));
      }

      // The player is let go and the file's failure stands in its place.
      void showUnplayable() {
        if (m_unplayable.empty() || m_media == nullptr) {
          return;
        }
        const auto reason = std::exchange(m_unplayable, {});
        release();
        m_poster.reset();
        fail(reason, "Cannot play");
        needFrame();
      }

      void release() {
        if (m_media == nullptr) {
          return;
        }
        m_media->onFactsChanged = {};
        m_media->onUnplayable = {};
        m_media->audioVisual().onChosen = {};
        m_media->onLoopChosen = {};
        m_media->setShown(false);
        m_media = nullptr;
      }

      void askPoster() {
        if (m_thumbnails != nullptr) {
          m_asked = wantedPixels();
          m_poster = m_thumbnails->request(m_entry, m_asked, true, ThumbnailPurpose::Preview);
        }
      }

      // The playing time and picture size as soon as the container or the player states them.
      void factsChanged() {
        if (m_media == nullptr) {
          return;
        }
        const auto& facts = m_media->facts();
        if (facts.seconds > 0) {
          m_facts.seconds = facts.seconds;
        }
        if (facts.video && facts.width > 0 && facts.height > 0) {
          m_facts.pixels = std::pair(facts.width, facts.height);
        }
      }

      void takePoster() {
        if (m_media != nullptr && m_poster && m_poster->ready) {
          if (m_poster->pixels) {
            m_media->setPoster(m_poster->pixels);
          }
          m_poster.reset();
        }
      }

      DirectoryEntry m_entry;
      ThumbnailService* m_thumbnails;
      int m_slotPixels;
      float m_scale = 1;
      int m_asked = 0;              // the size the poster was last asked for
      MediaView* m_media = nullptr; // null once the sentence has taken its place
      std::string m_unplayable;
      std::shared_ptr<const FileIconImage> m_poster;
    };
  } // namespace

  std::unique_ptr<ColumnPreviewLoad> startMediaLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, ThumbnailService* thumbnails,
      std::function<void()> frameNeeded
  ) {
    return std::make_unique<MediaLoad>(view, request, thumbnails, std::move(frameNeeded));
  }
} // namespace luciole
