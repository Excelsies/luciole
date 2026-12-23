#include "ui/workbench/column_preview_picture.h"

#include "fs/cancel_token.h"
#include "fs/user_file_save.h"
#include "model/thumbnail_options.h"
#include "thumbnails/thumbnail_service.h"
#include "ui/controls/animated_image_view.h"
#include "ui/workbench/column_preview_card.h"
#include "ui/workbench/column_preview_notice.h"
#include "ui/workbench/column_preview_view.h"

#include <algorithm>
#include <cmath>
#include <expected>
#include <optional>
#include <string>
#include <utility>

namespace luciole {
  namespace {
    // Plays or shows the still; see startPictureLoad.
    class PictureLoad final : public ColumnPreviewLoad {
    public:
      PictureLoad(
          ColumnPreviewView& view, const ColumnPreviewRequest& request, ThumbnailService* thumbnails,
          std::function<void()> frameNeeded
      )
          : ColumnPreviewLoad(view, std::move(frameNeeded)), m_entry(request.entry), m_thumbnails(thumbnails),
            m_slotPixels(request.posterPixels), m_scale(request.scale), m_installed(request.installedOnly),
            m_vector(request.entry.contentType.value_or("").starts_with("image/svg")) {
        auto made = std::make_unique<AnimatedImageView>(kColumnPreviewSurface);
        m_image = made.get();
        m_image->setPreviewScale(m_scale);
        m_view.setContent(std::move(made));
        if (request.kind != ColumnPreviewKind::Animation) {
          askStill();
          return;
        }
        m_image->onStateChanged = [this](AnimationState state) {
          if (state == AnimationState::Animated) {
            m_status = ColumnPreviewStatus::Shown;
            if (const auto [width, height] = m_image->sourceSize(); width > 0 && height > 0) {
              m_facts.pixels = std::pair(width, height);
            }
          } else if (state == AnimationState::Still || state == AnimationState::Failed) {
            askStill(); // frames that do not move, or that cannot be read as frames, are decoded as one picture
          }
          needFrame();
        };
        m_image->setFile(m_entry.location());
      }
      ~PictureLoad() override {
        m_token.cancel();
        if (m_image != nullptr) {
          m_image->onStateChanged = {};
          m_image->setShown(false);
        }
      }
      PictureLoad(const PictureLoad&) = delete;
      PictureLoad& operator=(const PictureLoad&) = delete;
      PictureLoad(PictureLoad&&) = delete;
      PictureLoad& operator=(PictureLoad&&) = delete;

      void update() override {
        takeStill();
        showFailure();
      }
      void setSize(float /*textSize*/, float scale) override {
        m_scale = scale;
        if (m_image == nullptr) {
          return; // the sentence follows the size by itself
        }
        m_image->setPreviewScale(scale);
        // A size that needs another step of pixels asks again, smaller too, so a size is always the same picture.
        if (m_asked > 0 && sizeClass(wantedPixels()) != sizeClass(m_asked)) {
          askStill();
        }
      }

    private:
      static int sizeClass(int pixels) { return ThumbnailService::pixelSizeClass(pixels, ThumbnailPurpose::Preview); }

      // The slot's longest side at the scale, in buffer pixels.
      int wantedPixels() const {
        const double wanted = std::ceil(static_cast<double>(m_slotPixels) * m_scale);
        return static_cast<int>(std::clamp(std::isfinite(wanted) ? wanted : 1.0, 1.0, double{kMaxPreviewImageSide}));
      }

      void askStill() {
        if (m_thumbnails == nullptr) {
          m_status = ColumnPreviewStatus::Still;
          return;
        }
        m_asked = wantedPixels();
        m_pending = m_thumbnails->request(m_entry, m_asked, true, ThumbnailPurpose::Preview, m_installed);
        if (!m_pending) {
          unreadable(); // refused, as for a file without a modification time or while the cache is cleared
          return;
        }
        takeStill();
      }

      // No still to show: the page's own preview takes the file, unless a still is on screen already.
      void unreadable() {
        if (m_status != ColumnPreviewStatus::Shown) {
          m_status = ColumnPreviewStatus::Still;
        }
        needFrame();
      }

      // Replaces the picture with the sentence for why none came. Never called from the image view's own callbacks,
      // which would free the view under them.
      void showFailure() {
        if (!m_failure || m_image == nullptr) {
          return;
        }
        // A file the picture loader refuses whose name is a format with a notice says that notice, once its first bytes
        // carry the format's signature when it has one.
        const bool unsupported = *m_failure == ImageFailure::Unsupported;
        const bool refused = unsupported || *m_failure == ImageFailure::Unreadable;
        if (refused && namedFormatNeedsHead(m_entry.name, unsupported) && !m_head) {
          askHead();
          return;
        }
        const auto failure = *std::exchange(m_failure, std::nullopt);
        const auto named = refused
            ? namedFormatNotice(m_entry.name, m_head.value_or(""), unsupported, m_entry.contentType.value_or(""))
            : std::nullopt;
        const auto notice = named ? *named : noticeFor(failure);
        m_image->onStateChanged = {};
        m_image->setShown(false);
        m_image = nullptr;
        fail(notice.sentence, notice.badge);
        needFrame();
      }

      // Reads the file's first bytes once; the sentence follows on the next frame. A file that cannot be read has none.
      void askHead() {
        if (m_headAsked) {
          return;
        }
        m_headAsked = true;
        startUserFileRead(
            m_entry.location(), kNoticeHeadBytes, m_token,
            [this, alive = lifetime()](std::expected<UserFileContent, FileError> read) {
              if (alive.expired() || (!read && read.error().kind == FileErrorKind::Cancelled)) {
                return;
              }
              m_head = read ? std::move(read->bytes) : std::string{};
              needFrame();
            }
        );
      }

      static PreviewNotice noticeFor(ImageFailure failure) {
        switch (failure) {
        case ImageFailure::Unsupported:
          return unsupportedPictureNotice();
        case ImageFailure::TooLarge:
          return largePictureNotice();
        case ImageFailure::TimedOut:
          return timedOutPictureNotice();
        case ImageFailure::NoPicture:
          return noPicturePictureNotice();
        case ImageFailure::Refused:
          return refusedPictureNotice();
        case ImageFailure::Unreadable:
          break;
        }
        return unreadablePictureNotice();
      }

      // The picture on screen stays until the one asked for arrives, which then frees it.
      void takeStill() {
        if (m_image == nullptr || !m_pending || !m_pending->ready) {
          return;
        }
        const auto arrived = std::exchange(m_pending, nullptr);
        if (!arrived->pixels) {
          // A picture on screen stays; otherwise the decoder's reason is said once the frame's callbacks are done.
          if (m_status != ColumnPreviewStatus::Shown) {
            m_failure = arrived->failure;
          }
          needFrame();
          return;
        }
        m_image->setStill(arrived->pixels);
        m_shownStill = arrived;
        // A vector picture is drawn at the size asked for, which is not a size of its own.
        if (const auto [width, height] = m_image->sourceSize(); width > 0 && height > 0 && !m_vector && !m_installed) {
          m_facts.pixels = std::pair(width, height);
        }
        m_status = ColumnPreviewStatus::Shown;
        needFrame();
      }

      DirectoryEntry m_entry;
      ThumbnailService* m_thumbnails;
      int m_slotPixels;
      float m_scale;
      bool m_installed; // an installed thumbnailer's picture: it carries no pixel size of the file, so none is stated
      int m_asked = 0;  // the size the still was last asked for; 0 while the file plays or before
      std::shared_ptr<const FileIconImage> m_pending;
      std::shared_ptr<const FileIconImage> m_shownStill;
      AnimatedImageView* m_image = nullptr; // null once the sentence has taken its place
      std::optional<ImageFailure> m_failure;
      CancelToken m_token;
      bool m_headAsked = false;
      std::optional<std::string> m_head; // the file's first bytes, once read
      bool m_vector;
    };
  } // namespace

  std::unique_ptr<ColumnPreviewLoad> startPictureLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, ThumbnailService* thumbnails,
      std::function<void()> frameNeeded
  ) {
    return std::make_unique<PictureLoad>(view, request, thumbnails, std::move(frameNeeded));
  }
} // namespace luciole
