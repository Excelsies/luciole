#include "app/page/preview_edit_controller.h"

#include <format>
#include <string>
#include <string_view>

// What the edit bar under a text preview's header says: whether editing is offered, and why not.
namespace luciole {
  void PreviewEditController::setShownEncoding(std::string_view charset) {
    if (charset != m_shownEncoding) {
      m_shownEncoding = charset;
      restartProbe();
    }
  }

  ColumnPreviewEditBar PreviewEditController::bar() const {
    if (m_session) {
      return {
          .shown = true,
          .editing = true,
          .enableAvailable = false,
          .reason = {},
          .saveAvailable = m_gate.saveEnabled() && !m_session->losesChanges(),
          .unsaved = m_gate.dirty(),
          .notice = !m_remark.empty() ? m_remark
              : !m_refusal.empty()    ? m_refusal
                                      : m_notice,
          .formatted = m_session->formatted(),
      };
    }
    if (!m_offer) {
      // What was typed for a file that is no text or never came was dropped.
      ColumnPreviewEditBar bar;
      bar.shown = !m_remark.empty();
      bar.notice = m_remark;
      return bar;
    }
    const auto& reason = m_offer->reason;
    const bool both = !reason.empty() && !m_remark.empty();
    return {
        .shown = true,
        .editing = false,
        .enableAvailable = m_offer->checked && reason.empty() && !m_opening,
        .reason = reason,
        .saveAvailable = false,
        .unsaved = false,
        .notice = both ? std::format("{} {}", reason, m_remark) : reason + m_remark,
    };
  }
} // namespace luciole
