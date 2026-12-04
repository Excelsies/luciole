#include "app/page/preview_edit_controller.h"
#include "i18n/i18n.h"

#include <string>
#include <string_view>

// What the edit bar under a text preview's header says: whether editing is offered, and why not.
namespace luciole {
  namespace {
    // Why a file shown as `encoding` is not edited. Showing a UTF-16 or UTF-32 file as UTF-8 is not possible, so
    // those do not say the file needs to be.
    std::string shownEncodingReason(const std::string& encoding) {
      return encoding.starts_with("UTF-")
          ? i18n::tr(
                "app.preview-edit-controller.this-file-is-shown-as-encoding-only-utf-8-is-edited", "encoding", encoding
            )
          : i18n::tr(
                "app.preview-edit-controller.this-file-is-shown-as-encoding-editing-needs-it", "encoding", encoding
            );
    }
  } // namespace

  void PreviewEditController::setShownEncoding(std::string_view encoding) {
    if (encoding != m_shownEncoding) {
      m_shownEncoding = encoding;
      refresh();
    }
  }

  ColumnPreviewEditBar PreviewEditController::bar() const {
    if (m_session) {
      return {
          .shown = true,
          .editing = true,
          .enableAvailable = false,
          .reason = {},
          .saveAvailable = m_gate.saveEnabled(),
          .unsaved = m_gate.dirty(),
          .notice = m_notice,
      };
    }
    if (!m_offer) {
      return {};
    }
    const auto reason = m_shownEncoding.empty() ? m_offer->reason : shownEncodingReason(m_shownEncoding);
    return {
        .shown = true,
        .editing = false,
        .enableAvailable = m_offer->checked && reason.empty() && !m_opening,
        .reason = reason,
        .saveAvailable = false,
        .unsaved = false,
        .notice = reason,
    };
  }
} // namespace luciole
