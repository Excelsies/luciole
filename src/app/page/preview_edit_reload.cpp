#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_engine.h"
#include "core/deferred_call.h"
#include "ui/controls/engine_editor_view.h"

#include <memory>
#include <utility>

namespace luciole {
  void PreviewEditController::cancelReload() {
    if (m_reload) {
      m_reload->cancel();
      m_reload.reset();
    }
  }

  void PreviewEditController::takeReloaded(std::expected<EngineFile, std::string> file) {
    m_reload.reset();
    if (file && file->identity == m_identity) {
      return; // a listing from before the last save: the text is what the file holds
    }
    // The name leads to another file, which is not to be edited as this one.
    if (file && file->place != m_place) {
      m_fileShape = FileShape{};
      failed(leadsElsewhere(file->place));
      refresh();
      m_hooks.frameNeeded();
      return;
    }
    // Typing may have begun meanwhile, and the file may be one the editor does not take.
    if (!file || !m_session->mayReload() || m_gate.saving()) {
      m_fileShape = FileShape{};
      apply(m_gate.changedOnDisk());
    } else {
      m_identity = file->identity;
      m_fileMode = file->mode;
      m_notice.clear();
      m_refusal.clear();
      m_fileShape = m_session->shape(file->bytes);
      m_session->reload(std::move(file->bytes));
      refresh();
    }
    m_hooks.frameNeeded();
  }

  void PreviewEditController::changedElsewhere() {
    cancelReload(); // of the change before this one
    if (!m_session->mayReload()) {
      m_fileShape = FileShape{}; // what the file holds now is not read
      apply(m_gate.changedOnDisk());
      updateQuestion();
      return;
    }
    m_reload = CancelToken{};
    startEngineFileRead(
        *m_file, *m_reload, false,
        [this, alive = std::weak_ptr<int>(m_alive), token = *m_reload](std::expected<EngineFile, std::string> file) {
          if (alive.expired() || token.cancelled()) {
            return;
          }
          // When it is given up in the line, the change is still there to be taken over.
          auto again = std::shared_ptr<void>(nullptr, [this, alive, token](void*) {
            DeferredCall::callLater([this, alive, token] {
              if (!alive.expired() && !token.cancelled() && m_reload) {
                changedElsewhere();
              }
            });
          });
          // After what was typed before it, which may still wait and edit the text.
          auto take = [this, alive, token, again = std::move(again),
                       file = std::move(file)](const EditorLine::Turn& /*turn*/) mutable {
            if (!alive.expired() && !token.cancelled()) {
              token.cancel(); // it is not given up
              takeReloaded(std::move(file));
            }
          };
          auto* const session = dynamic_cast<EngineEditSession*>(m_session.get());
          if (session != nullptr && session->view() != nullptr) {
            session->view()->inLine(std::move(take));
          } else {
            m_line->run(std::move(take));
          }
        }
    );
  }
} // namespace luciole
