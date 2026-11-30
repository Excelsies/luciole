#include "ui/workbench/column_preview_notice.h"

#include "formats/extension.h"
#include "fs/cancel_token.h"
#include "fs/user_file_save.h"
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
    constexpr std::string_view kUnsupported = "Unsupported";

    using Head = std::string_view;

    bool zip(Head head) { return head.starts_with("PK\x03\x04"); }
    bool fits(Head head) { return head.starts_with("SIMPLE  ="); }
    bool miff(Head head) { return head.starts_with("id=ImageMagick"); }
    bool pam(Head head) { return head.starts_with("P7\n") || head.starts_with("P7\r\n"); }
    bool mng(Head head) { return head.starts_with("\x8aMNG\r\n\x1a\n"); }
    bool trueHd(Head head) { return head.size() >= 8 && head.substr(4, 4) == "\xF8\x72\x6F\xBA"; }
    bool mlp(Head head) { return head.size() >= 8 && head.substr(4, 4) == "\xF8\x72\x6F\xBB"; }
    bool adx(Head head) { return head.starts_with(Head("\x80\x00", 2)) && head.substr(0, 256).contains("(c)CRI"); }
    bool postscript(Head head) { return head.starts_with("%!PS") || head.starts_with("\xC5\xD0\xD3\xC6"); }
    bool flash(Head head) { return head.starts_with("FWS") || head.starts_with("CWS") || head.starts_with("ZWS"); }

    // A picture, sound or video format that no loader or player here reads and that the system may type as text or
    // not at all. A format with no signature is told by its name where the system's type says nothing.
    struct FormatRow {
      Head extensions; // space separated, lowercase
      Head what;       // with its article
      Head verb;       // "show" or "play"
      bool (*matches)(Head);
    };

    constexpr std::array kFormats{
        FormatRow{"kra", "a Krita picture", "show", zip},
        FormatRow{"fits fts", "a FITS picture", "show", fits},
        FormatRow{"miff", "an ImageMagick picture", "show", miff},
        FormatRow{"pam", "a PAM picture", "show", pam},
        FormatRow{"mng", "an MNG animation", "show", mng},
        FormatRow{"ps eps", "a PostScript document", "show", postscript},
        FormatRow{"ai", "an Illustrator file", "show", postscript},
        FormatRow{"thd", "a Dolby TrueHD sound file", "play", trueHd},
        FormatRow{"mlp", "a Meridian Lossless Packing sound file", "play", mlp},
        FormatRow{"adx", "a CRI ADX sound file", "play", adx},
        FormatRow{"swf", "a Flash movie", "play", flash},
        FormatRow{"dfpwm", "a DFPWM sound file", "play", nullptr},
        FormatRow{"g722", "a G.722 sound file", "play", nullptr},
        FormatRow{"obu", "an AV1 video stream", "play", nullptr},
    };

    // What a name says it is, in one lookup over the 3D formats without a reader and the table above.
    struct Named {
      std::string what;
      Head verb;
      bool (*matches)(Head);
    };

    std::optional<Named> named(std::string_view fileName) {
      if (const auto model = modelFormat(fileName); model && !model->reader) {
        return Named{std::string(model->model), "show", model->matches};
      }
      const auto extension = formats::lowerExtension(fileName);
      const auto* const row = std::ranges::find_if(kFormats, [&](const FormatRow& candidate) {
        return formats::wordListed(candidate.extensions, extension);
      });
      return row != kFormats.end() ? std::optional(Named{std::string(row->what), row->verb, row->matches})
                                   : std::nullopt;
    }

    bool unknownType(std::string_view type) { return type.empty() || type == "application/octet-stream"; }

    PreviewNotice cannot(const Named& format) {
      return {
          std::format("This is {}, which this build cannot {}.", format.what, format.verb), std::string(kUnsupported)
      };
    }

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
          m_inner = startColumnPreviewLoad(m_view, request, m_workers, m_frameNeeded);
          m_status = ColumnPreviewStatus::Loading;
        } catch (const std::invalid_argument&) {
          fail("This file could not be previewed.", "Read error");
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

  std::optional<PreviewNotice> unsupportedFormatNotice(std::string_view fileName) {
    const auto format = named(fileName);
    return format ? std::optional(cannot(*format)) : std::nullopt;
  }

  bool formatNoticeMayApply(std::string_view fileName, std::string_view contentType) {
    const auto format = named(fileName);
    return format && (format->matches != nullptr || unknownType(contentType));
  }

  bool formatNoticePrecedesArchive(std::string_view fileName) { return formats::lowerExtension(fileName) == "blend"; }

  std::optional<PreviewNotice>
  confirmedFormatNotice(std::string_view fileName, std::string_view head, std::string_view contentType) {
    const auto format = named(fileName);
    if (!format) {
      return std::nullopt;
    }
    const bool confirmed = format->matches != nullptr ? format->matches(head) : unknownType(contentType);
    return confirmed ? std::optional(cannot(*format)) : std::nullopt;
  }

  std::optional<PreviewNotice> namedFormatNotice(std::string_view fileName, std::string_view head) {
    const auto format = named(fileName);
    if (!format || (format->matches != nullptr && !format->matches(head))) {
      return std::nullopt;
    }
    return cannot(*format);
  }

  bool namedFormatNeedsHead(std::string_view fileName) {
    const auto format = named(fileName);
    return format && format->matches != nullptr;
  }

  PreviewNotice unsupportedPictureNotice() {
    return {"This picture format is not supported.", std::string(kUnsupported)};
  }

  PreviewNotice unreadablePictureNotice() {
    return {"This picture is damaged or uses a variant this build does not decode.", "Read error"};
  }

  PreviewNotice timedOutPictureNotice() { return {"This picture took too long to read.", "Timed out"}; }

  PreviewNotice largePictureNotice() { return {"This picture is too large to preview.", "Too large"}; }

  std::unique_ptr<ColumnPreviewLoad> startNoticeLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
      std::function<void()> frameNeeded
  ) {
    return std::make_unique<NoticeLoad>(view, request, workers, std::move(frameNeeded));
  }
} // namespace luciole
