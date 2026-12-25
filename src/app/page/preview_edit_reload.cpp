#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_engine.h"

#include <memory>
#include <utility>

namespace luciole {
  void PreviewEditController::cancelReload() {
    if (m_reload) {
      m_reload->cancel();
      m_reload.reset();
    }
  }

  void PreviewEditController::changedElsewhere() {
    cancelReload(); // of the change before this one
    if (!m_session->mayReload()) {
      apply(m_gate.changedOnDisk());
      return;
    }
    m_reload = CancelToken{};
    startEngineFileRead(
        *m_file, *m_reload, false,
        [this, alive = std::weak_ptr<int>(m_alive), token = *m_reload](std::expected<EngineFile, std::string> file) {
          if (alive.expired() || token.cancelled()) {
            return;
          }
          m_reload.reset();
          if (file && file->identity == m_identity) {
            return; // a listing from before the last save: the text is what the file holds
          }
          // Typing may have begun meanwhile, and the file may be one the editor does not take.
          if (!file || !m_session->mayReload() || m_gate.saving()) {
            apply(m_gate.changedOnDisk());
          } else {
            m_identity = file->identity;
            m_fileMode = file->mode;
            m_notice.clear();
            if (m_savedShape) {
              m_savedShape = m_session->shape(file->bytes);
            }
            m_session->reload(std::move(file->bytes));
            refresh();
          }
          m_hooks.frameNeeded();
        }
    );
  }
} // namespace luciole
