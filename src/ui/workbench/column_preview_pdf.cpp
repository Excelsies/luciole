#include "ui/workbench/column_preview_pdf.h"

#include "browser/location_presentation.h"
#include "fs/background_job.h"
#include "fs/cancel_token.h"
#include "i18n/i18n.h"
#include "thumbnails/pdf_pages.h"
#include "thumbnails/thumbnail_service.h"
#include "ui/workbench/column_preview_view.h"
#include "ui/workbench/pdf_pages_view.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace luciole {
  namespace {
    constexpr std::string_view kLoadingKey = "ui.miller-view.loading";
    constexpr std::string_view kReadErrorKey = "thumbnails.preview-service.read-error";

    using Info = std::expected<PdfInfo, PdfFailure>;

    // The pages of the file, drawn by a PdfPagesView once the document's shapes are read.
    class PdfLoad final : public ColumnPreviewLoad {
    public:
      PdfLoad(
          ColumnPreviewView& view, const ColumnPreviewRequest& request, ThumbnailService* thumbnails,
          std::function<void()> frameNeeded
      )
          : ColumnPreviewLoad(view, std::move(frameNeeded)), m_location(request.entry.location()),
            m_linkedFrom(request.linkedFrom), m_textSize(request.textSize * request.scale), m_zoom(request.scale) {
        m_view.showMessage(i18n::tr(kLoadingKey));
        const auto path = m_location.nativePath();
        if (!path) {
          fail(i18n::tr("ui.column-preview-pdf.only-local-pdf-files-are-shown-page"), i18n::tr(kReadErrorKey));
          return;
        }
        m_source = {.path = *path, .size = request.entry.size, .modified = request.entry.modifiedSeconds};
        if (thumbnails != nullptr) {
          m_source.maxBytes = static_cast<std::uint64_t>(thumbnails->options().maxFileMiB) * 1024U * 1024U;
        }
        runJob<Info>(
            m_token, [source = m_source, token = m_token] { return readPdfInfo(source, token); },
            [this, alive = lifetime()](JobResult<Info> info) {
              if (!alive.expired()) {
                arrived(std::move(info));
              }
            }
        );
      }
      ~PdfLoad() override {
        m_token.cancel();
        if (m_pages != nullptr) {
          m_pages->onFrameNeeded = {};
          m_pages->setShown(false);
        }
      }
      PdfLoad(const PdfLoad&) = delete;
      PdfLoad& operator=(const PdfLoad&) = delete;
      PdfLoad(PdfLoad&&) = delete;
      PdfLoad& operator=(PdfLoad&&) = delete;

      void update() override {
        if (m_pages != nullptr) {
          m_pages->update();
        }
      }
      void setSize(float textSize, float scale) override {
        m_textSize = textSize * scale;
        m_zoom = scale;
        if (m_pages != nullptr) {
          m_pages->setTextSize(m_textSize);
          m_pages->setZoom(scale);
        }
      }

    private:
      void arrived(JobResult<Info> info) {
        if (!info) {
          fail(i18n::tr("ui.column-preview-pdf.this-pdf-could-not-be-read"), i18n::tr(kReadErrorKey));
        } else if (!*info) {
          refuse(info->error());
        } else {
          show(**info);
        }
        needFrame();
      }

      void refuse(PdfFailure failure) {
        switch (failure) {
        case PdfFailure::Encrypted:
          fail(
              i18n::tr("ui.column-preview-pdf.this-pdf-asks-for-password-so-its"),
              i18n::tr("ui.column-preview-content.password-needed")
          );
          break;
        case PdfFailure::TooLarge:
          fail(
              i18n::tr("ui.column-preview-pdf.this-pdf-is-larger-than-size-limit"),
              i18n::tr("ui.column-preview-content.too-large")
          );
          break;
        case PdfFailure::Changed:
          fail(
              i18n::tr("ui.column-preview-pdf.this-file-changed-select-it-again"),
              i18n::tr("thumbnails.preview-service.file-changed")
          );
          break;
        case PdfFailure::TimedOut:
          fail(
              i18n::tr("ui.column-preview-pdf.this-pdf-took-too-long-to-read"),
              i18n::tr("ui.column-preview-pdf.too-slow")
          );
          break;
        case PdfFailure::Unreadable:
          fail(
              i18n::tr("ui.column-preview-pdf.this-pdf-could-not-be-read"),
              i18n::tr("ui.column-preview-content.damaged")
          );
          break;
        case PdfFailure::Cancelled:
          break;
        }
      }

      void show(const PdfInfo& info) {
        auto made = std::make_unique<PdfPagesView>(m_source);
        m_pages = made.get();
        m_pages->onFrameNeeded = [this] { needFrame(); };
        m_pages->setTextSize(m_textSize);
        m_pages->setZoom(m_zoom);
        std::vector<std::pair<std::string, std::string>> details{
            {i18n::tr("thumbnails.metadata-parse.pages"), std::to_string(info.pages)},
            {i18n::tr("thumbnails.metadata-parse.page-size"), info.pageSize}
        };
        // Of a link, the link's place, then what it leads to.
        details.emplace_back(i18n::tr("common.location"), locationEditText(m_linkedFrom.value_or(m_location)));
        if (m_linkedFrom) {
          details.emplace_back(i18n::tr("ui.column-preview-pdf.link-target"), locationEditText(m_location));
        }
        m_pages->setDocument(info, details);
        m_view.setContent(std::move(made));
        m_facts.pages = info.pages;
        badge(info.pages > info.shapes.size() ? i18n::tr("thumbnails.preview-service.truncated") : "");
        m_status = ColumnPreviewStatus::Shown;
      }

      Location m_location;
      std::optional<Location> m_linkedFrom;
      PdfSource m_source;
      CancelToken m_token;
      PdfPagesView* m_pages = nullptr;
      float m_textSize;
      float m_zoom;
    };
  } // namespace

  std::unique_ptr<ColumnPreviewLoad> startPdfLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, ThumbnailService* thumbnails,
      std::function<void()> frameNeeded
  ) {
    return std::make_unique<PdfLoad>(view, request, thumbnails, std::move(frameNeeded));
  }
} // namespace luciole
