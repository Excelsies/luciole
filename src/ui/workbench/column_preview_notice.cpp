#include "ui/workbench/column_preview_notice.h"

#include "formats/extension.h"
#include "fs/cancel_token.h"
#include "fs/user_file_save.h"
#include "i18n/i18n.h"
#include "imaging/content_signature.h"
#include "thumbnails/magick_picture.h"
#include "thumbnails/mesh_preview.h"
#include "thumbnails/thumbnail_service.h"
#include "ui/workbench/column_preview_view.h"

#include <algorithm>
#include <array>
#include <format>
#include <stdexcept>
#include <utility>

namespace luciole {
  namespace {
    constexpr std::string_view kUnsupportedKey = "ui.column-preview-content.unsupported";

    using Head = std::string_view;

    bool miff(Head head) { return head.starts_with("id=ImageMagick"); }
    bool tiff(Head head) {
      const auto found = detectContent(head);
      return found && found->mime == "image/tiff";
    }
    bool psd(Head head) { return head.starts_with("8BPS"); }
    bool jng(Head head) { return head.starts_with("\x8bJNG\r\n\x1a\n"); }
    bool photoCd(Head head) { return head.size() >= 2055 && head.substr(2048, 7) == "PCD_IPI"; }
    bool mng(Head head) { return head.starts_with("\x8aMNG\r\n\x1a\n"); }
    bool trueHd(Head head) { return head.size() >= 8 && head.substr(4, 4) == "\xF8\x72\x6F\xBA"; }
    bool mlp(Head head) { return head.size() >= 8 && head.substr(4, 4) == "\xF8\x72\x6F\xBB"; }
    bool adx(Head head) { return head.starts_with(Head("\x80\x00", 2)) && head.substr(0, 256).contains("(c)CRI"); }
    bool postscript(Head head) { return head.starts_with("%!PS") || head.starts_with("\xC5\xD0\xD3\xC6"); }
    bool flash(Head head) { return head.starts_with("FWS") || head.starts_with("CWS") || head.starts_with("ZWS"); }

    // A picture, sound or video format that no loader or player here reads and that the system may type as text or
    // not at all. A format with no signature is told by its name where the system's type says nothing.
    struct FormatRow {
      Head extensions;  // space separated, lowercase
      Head sentenceKey; // the catalog key of "This is an ImageMagick picture, which this build cannot show."
      bool (*matches)(Head);
      bool imageMagick = false; // a picture ImageMagick reads: the sentence says what it needs, while that is missing
      Head onlyType = {};       // when set, the row is found by its bytes only for a file of this content type
    };

    constexpr std::array kFormats{
        FormatRow{"miff", "ui.column-preview-notice.imagemagick-picture", miff, true},
        FormatRow{"psd", "ui.column-preview-notice.photoshop-picture", psd, true},
        FormatRow{"jng", "ui.column-preview-notice.jng-picture", jng, true},
        FormatRow{"pcd", "ui.column-preview-notice.photo-cd-picture", photoCd, true},
        FormatRow{"pict pct pic", "ui.column-preview-notice.macintosh-pict-picture", nullptr, true},
        // No name: a TIFF the loaders read needs nothing, so this row is found only by the bytes of a TIFF refused as
        // unsupported (the form is one only ImageMagick reads, and it cannot run).
        FormatRow{"", "ui.column-preview-notice.tiff-picture", tiff, true, "image/tiff"},
        FormatRow{"mng", "ui.column-preview-notice.mng-animation", mng},
        FormatRow{"ps eps", "ui.column-preview-notice.postscript-document", postscript},
        FormatRow{"ai", "ui.column-preview-notice.illustrator-file", postscript},
        FormatRow{"thd", "ui.column-preview-notice.dolby-truehd-sound-file", trueHd},
        FormatRow{"mlp", "ui.column-preview-notice.meridian-lossless-packing-sound-file", mlp},
        FormatRow{"adx", "ui.column-preview-notice.cri-adx-sound-file", adx},
        FormatRow{"swf", "ui.column-preview-notice.flash-movie", flash},
        FormatRow{"dfpwm", "ui.column-preview-notice.dfpwm-sound-file", nullptr},
        FormatRow{"g722", "ui.column-preview-notice.g-722-sound-file", nullptr},
        FormatRow{"obu", "ui.column-preview-notice.av1-video-stream", nullptr},
    };

    // What a name says it is, in one lookup over the 3D formats without a reader and the table above.
    struct Named {
      std::string sentenceKey;
      bool (*matches)(Head);
    };

    // `unsupported`: the picture decoder refused the file as unsupported, which for a format ImageMagick reads means
    // the sandbox could not run it.
    std::optional<Named> named(std::string_view fileName, bool unsupported = false) {
      if (const auto model = modelFormat(fileName); model && !model->reader) {
        return Named{std::string(model->noticeKey), model->matches};
      }
      const auto extension = formats::lowerExtension(fileName);
      const auto* const row = std::ranges::find_if(kFormats, [&](const FormatRow& candidate) {
        return formats::wordListed(candidate.extensions, extension);
      });
      // A picture ImageMagick reads here needs no sentence until a load says it could not be run.
      if (row == kFormats.end() || (row->imageMagick && !unsupported && magickAvailable())) {
        return std::nullopt;
      }
      return Named{std::string(row->sentenceKey), row->matches};
    }

    // The ImageMagick row whose signature the first bytes carry, for a file whose name is no row's. A row tied to a
    // content type is found for a file of that type only: another type with the same bytes (a camera raw file in a
    // TIFF structure) is not helped by installing ImageMagick.
    std::optional<Named> bySignature(Head head, Head contentType) {
      const auto* const row = std::ranges::find_if(kFormats, [&](const FormatRow& candidate) {
        return candidate.imageMagick
            && candidate.matches != nullptr
            && (candidate.onlyType.empty() || candidate.onlyType == contentType)
            && candidate.matches(head);
      });
      return row == kFormats.end() ? std::nullopt : std::optional(Named{std::string(row->sentenceKey), row->matches});
    }

    PreviewNotice cannot(const Named& format) { return {i18n::tr(format.sentenceKey), i18n::tr(kUnsupportedKey)}; }

    // Shows the sentence once the first bytes confirm the format, else the load the file had before.
    class NoticeLoad final : public ColumnPreviewLoad {
    public:
      NoticeLoad(
          ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
          std::function<void()> frameNeeded
      )
          : ColumnPreviewLoad(view, frameNeeded), m_request(request), m_workers(workers),
            m_frameNeeded(std::move(frameNeeded)) {
        const auto format = named(request.entry.name);
        if (!format) {
          throw std::invalid_argument("a notice preview needs a file named as a format known by name");
        }
        const std::string type(request.entry.contentType.value_or(""));
        if (format->matches == nullptr) {
          decide(std::string{}, type);
          return;
        }
        startUserFileRead(
            request.entry.location(), kNoticeHeadBytes, m_token,
            [this, alive = lifetime(), type](std::expected<UserFileContent, FileError> read) {
              if (!alive.expired() && !(!read && read.error().kind == FileErrorKind::Cancelled)) {
                decide(read ? read->bytes : std::string{}, type);
              }
            }
        );
      }
      ~NoticeLoad() override { m_token.cancel(); }
      NoticeLoad(const NoticeLoad&) = delete;
      NoticeLoad& operator=(const NoticeLoad&) = delete;
      NoticeLoad(NoticeLoad&&) = delete;
      NoticeLoad& operator=(NoticeLoad&&) = delete;

      void update() override {
        if (m_waitingForHelpers) {
          settle();
        }
        if (m_inner) {
          m_inner->update();
          m_status = m_inner->status();
          m_facts = m_inner->facts();
          m_showsText = m_inner->showsText();
          m_showsTable = m_inner->showsTable();
          // The helper's picture did not come: the sentence says what the file is.
          if (m_helperPicture && (m_status == ColumnPreviewStatus::Failed || m_status == ColumnPreviewStatus::Still)) {
            m_inner.reset();
            m_helperPicture = false;
            m_facts = {};
            fail(m_notice.sentence, m_notice.badge);
          }
        }
      }
      void setSize(float textSize, float scale) override {
        if (m_inner) {
          m_inner->setSize(textSize, scale);
        }
      }
      void setAudioVisual(const AudioVisualChoice& choice) override {
        if (m_inner) {
          m_inner->setAudioVisual(choice);
        }
      }
      void setMediaLoop(bool loop) override {
        if (m_inner) {
          m_inner->setMediaLoop(loop);
        }
      }

    private:
      void decide(const std::string& head, const std::string& type) {
        // An Illustrator file that starts like a PDF is one: its pages are shown.
        if (formats::lowerExtension(m_request.entry.name) == "ai" && head.starts_with("%PDF")) {
          startInner(ColumnPreviewKind::Pdf);
        } else if (const auto notice = confirmedFormatNotice(m_request.entry.name, head, type)) {
          m_notice = *notice;
          m_type = type;
          settle();
        } else if (m_request.fallback == ColumnPreviewKind::Still) {
          m_status = ColumnPreviewStatus::Still;
        } else {
          startInner(m_request.fallback);
        }
        // A notice waiting for the helpers' answer asks for no frame: the service calls back when it is known.
        if (m_frameNeeded && !m_waitingForHelpers) {
          m_frameNeeded();
        }
      }

      // The file is a format this build cannot show: an installed thumbnailer's picture when one is registered for its
      // type, else the sentence. The preview waits, loading, until the service knows which; update() asks again.
      void settle() {
        const auto helper =
            m_workers.thumbnails != nullptr ? m_workers.thumbnails->installedThumbnailer(m_type) : std::optional(false);
        m_waitingForHelpers = !helper.has_value();
        if (!helper) {
          m_status = ColumnPreviewStatus::Loading;
        } else if (*helper) {
          m_helperPicture = true;
          startInner(ColumnPreviewKind::Picture);
        } else {
          fail(m_notice.sentence, m_notice.badge);
        }
        // While it waits no frame is asked for: the service calls back once the answer is known.
        if (helper && m_frameNeeded) {
          m_frameNeeded();
        }
      }

      // Starts the preview of `kind`; one that cannot start is told in a sentence, as nothing may throw out of the
      // read's callback.
      void startInner(ColumnPreviewKind kind) {
        auto request = m_request;
        request.kind = kind;
        request.installedOnly = m_helperPicture;
        try {
          // An installed thumbnailer's picture that fails says the notice: no second look at the bytes follows.
          m_inner = m_helperPicture ? startKindLoad(m_view, request, m_workers, m_frameNeeded)
                                    : startColumnPreviewLoad(m_view, request, m_workers, m_frameNeeded);
          m_status = ColumnPreviewStatus::Loading;
        } catch (const std::invalid_argument&) {
          fail(
              i18n::tr("ui.column-preview-link.this-file-could-not-be-previewed"),
              i18n::tr("thumbnails.preview-service.read-error")
          );
        }
      }

      ColumnPreviewRequest m_request;
      WorkbenchPreviewWorkers m_workers;
      std::function<void()> m_frameNeeded;
      CancelToken m_token;
      std::unique_ptr<ColumnPreviewLoad> m_inner;
      PreviewNotice m_notice;
      std::string m_type;
      bool m_waitingForHelpers = false;
      bool m_helperPicture = false;
    };
  } // namespace

  bool unknownContentType(std::string_view type) { return type.empty() || type == "application/octet-stream"; }

  std::optional<PreviewNotice> unsupportedFormatNotice(std::string_view fileName) {
    const auto format = named(fileName);
    return format ? std::optional(cannot(*format)) : std::nullopt;
  }

  bool formatNoticeMayApply(std::string_view fileName, std::string_view contentType) {
    const auto format = named(fileName);
    return format && (format->matches != nullptr || unknownContentType(contentType));
  }

  bool formatNoticePrecedesArchive(std::string_view fileName) { return formats::lowerExtension(fileName) == "blend"; }

  std::optional<PreviewNotice>
  confirmedFormatNotice(std::string_view fileName, std::string_view head, std::string_view contentType) {
    const auto format = named(fileName);
    if (!format) {
      return std::nullopt;
    }
    const bool confirmed = format->matches != nullptr ? format->matches(head) : unknownContentType(contentType);
    return confirmed ? std::optional(cannot(*format)) : std::nullopt;
  }

  std::optional<PreviewNotice>
  namedFormatNotice(std::string_view fileName, std::string_view head, bool unsupported, std::string_view contentType) {
    auto format = named(fileName, unsupported);
    if (!format && unsupported) {
      format = bySignature(head, contentType);
    }
    if (!format || (format->matches != nullptr && !format->matches(head))) {
      return std::nullopt;
    }
    return cannot(*format);
  }

  bool namedFormatNeedsHead(std::string_view fileName, bool unsupported) {
    const auto format = named(fileName, unsupported);
    // A name no row has may still be a picture ImageMagick reads: the bytes tell.
    return format ? format->matches != nullptr : unsupported;
  }

  PreviewNotice unsupportedPictureNotice() {
    return {i18n::tr("ui.column-preview-notice.this-picture-format-is-not-supported"), i18n::tr(kUnsupportedKey)};
  }

  PreviewNotice unreadablePictureNotice() {
    return {
        i18n::tr("ui.column-preview-notice.this-picture-is-damaged-or-uses-variant"),
        i18n::tr("thumbnails.preview-service.read-error")
    };
  }

  PreviewNotice timedOutPictureNotice() {
    return {
        i18n::tr("ui.column-preview-notice.this-picture-took-too-long-to-read"),
        i18n::tr("ui.column-preview-notice.timed-out")
    };
  }

  PreviewNotice noPicturePictureNotice() {
    return {
        i18n::tr("ui.column-preview-notice.this-file-holds-no-picture-in-its-first-part"),
        i18n::tr("ui.column-preview-content.no-picture")
    };
  }

  PreviewNotice largePictureNotice() {
    return {
        i18n::tr("ui.column-preview-notice.this-picture-is-too-large-to-preview"),
        i18n::tr("ui.column-preview-content.too-large")
    };
  }

  std::unique_ptr<ColumnPreviewLoad> startNoticeLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
      std::function<void()> frameNeeded
  ) {
    return std::make_unique<NoticeLoad>(view, request, workers, std::move(frameNeeded));
  }
} // namespace luciole
