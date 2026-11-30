#include "ui/workbench/column_preview_pdf.h"

#include "browser/location_presentation.h"
#include "fs/background_job.h"
#include "fs/cancel_token.h"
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
    constexpr std::string_view kLoading = "Loading…";
    constexpr std::string_view kReadError = "Read error";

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
        m_view.showMessage(std::string(kLoading));
        const auto path = m_location.nativePath();
        if (!path) {
          fail("Only local PDF files are shown page by page.", kReadError);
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
          fail("This PDF could not be read.", kReadError);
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
          fail("This PDF asks for a password, so its pages are not shown.", "Password needed");
          break;
        case PdfFailure::TooLarge:
          fail("This PDF is larger than the size limit for previews.", "Too large");
          break;
        case PdfFailure::Changed:
          fail("This file changed. Select it again.", "File changed");
          break;
        case PdfFailure::TimedOut:
          fail("This PDF took too long to read.", "Too slow");
          break;
        case PdfFailure::Unreadable:
          fail("This PDF could not be read.", "Damaged");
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
            {"Pages", std::to_string(info.pages)}, {"Page size", info.pageSize}
        };
        // Of a link, the link's place, then what it leads to.
        details.emplace_back("Location", locationEditText(m_linkedFrom.value_or(m_location)));
        if (m_linkedFrom) {
          details.emplace_back("Link target", locationEditText(m_location));
        }
        m_pages->setDocument(info, details);
        m_view.setContent(std::move(made));
        m_facts.pages = info.pages;
        badge(info.pages > info.shapes.size() ? "Truncated" : "");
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
