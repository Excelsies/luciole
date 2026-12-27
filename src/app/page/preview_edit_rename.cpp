#include "app/page/preview_edit_rename.h"

#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_engine.h"
#include "core/deferred_call.h"
#include "core/log.h"
#include "fs/filename.h"
#include "fs/location_within.h"
#include "i18n/i18n.h"

#include <format>
#include <optional>
#include <utility>

// Renaming in the files of a project, from the edited one.
namespace luciole {
  namespace {
    constexpr Logger kLog("text-engine");
  } // namespace

  NameChange::NameChange(
      std::filesystem::path program, std::string from, Listener listener,
      std::function<void(const std::string& summary)> finished
  )
      : m_program(std::move(program)), m_from(std::move(from)), m_listener(std::move(listener)),
        m_finished(std::move(finished)) {}

  NameChange::~NameChange() = default;

  void NameChange::start(EngineEditSession& session, std::uint64_t revision, std::string name, RenameChoice choice) {
    m_choice = std::move(choice);
    if (m_choice.own.empty()) {
      changeOthers();
      return;
    }
    session.changePlaces(
        revision, m_from, m_choice.to, m_choice.own,
        [this, alive = std::weak_ptr<int>(m_alive), name = std::move(name)](bool changed) {
          if (alive.expired()) {
            return;
          }
          tell({
              .name = name,
              .changed = changed,
              .remark = i18n::tr(changed ? "editing.rename.unsaved" : "editing.rename.text-changed"),
          });
          if (alive.expired()) {
            return;
          }
          changeOthers();
          if (!changed) {
            m_others->stop();
          }
        }
    );
  }

  void NameChange::changeOthers() {
    m_others = std::make_unique<ProjectRename>(
        m_program,
        ProjectRename::Wanted{
            .root = m_choice.root, .from = m_from, .to = m_choice.to, .files = std::move(m_choice.files)
        },
        [this](const ProjectRename::Told& told) { tell(told); }, [this] { end(); }
    );
    if (m_left) {
      m_others->stop();
    }
  }

  void NameChange::leave() {
    m_left = true;
    m_listener = {};
    if (m_others) {
      m_others->stop();
    }
  }

  void NameChange::tell(const ProjectRename::Told& told) {
    ++(told.changed ? m_changed : m_unchanged);
    if (!told.changed) {
      kLog.warn("{} is not renamed in: {}", told.name, told.remark);
      if (m_firstUnchanged.empty()) {
        m_firstUnchanged = std::format("{}: {}", filenameDisplayText(told.name), told.remark);
      }
    }
    if (const auto listener = m_listener.told) {
      listener(told);
    }
  }

  void NameChange::end() {
    const std::weak_ptr<int> alive = m_alive;
    const auto finished = m_finished;
    std::string summary;
    if (m_left) {
      summary = i18n::tr("editing.rename.ended", "changed", m_changed, "unchanged", m_unchanged);
      if (!m_firstUnchanged.empty()) {
        summary += std::format(" · {}", m_firstUnchanged);
      }
    }
    if (const auto ended = m_listener.ended) {
      ended();
    }
    if (!alive.expired()) {
      finished(summary);
    }
  }

  void PreviewEditController::renameName(incant::Places places) {
    auto* const session = dynamic_cast<EngineEditSession*>(m_session.get());
    if (session == nullptr || !m_hooks.rename) {
      return;
    }
    if (m_nameChange) { // which ends with the file it is at
      remark(i18n::tr("editing.rename.still-running"));
      m_line->turn().giveUp(); // what was typed is for the window
      return;
    }
    if (!opensWindow()) {
      return;
    }
    const std::weak_ptr<int> alive = m_alive;
    m_hooks.rename({
        .file = *m_file,
        .places = std::move(places),
        .program = session->text().program(),
        .start =
            [this, alive, file = *m_file, revision = session->revision(),
             program =
                 session->text().program()](std::string from, RenameChoice choice, NameChange::Listener listener) {
              auto* const edited = alive.expired() ? nullptr : dynamic_cast<EngineEditSession*>(m_session.get());
              if (edited == nullptr || m_file != file || m_nameChange) {
                listener.ended();
                return;
              }
              m_nameChange = std::make_unique<NameChange>(
                  program, std::move(from), std::move(listener), [this](const std::string& summary) {
                    // It is what is calling, so it goes once it has returned.
                    DeferredCall::callLater([change = std::shared_ptr<NameChange>(std::move(m_nameChange))] {});
                    if (!summary.empty() && m_session) {
                      m_notice = summary;
                      refresh();
                      m_hooks.frameNeeded();
                    }
                  }
              );
              m_nameChange->start(*edited, revision, m_name, std::move(choice));
            },
        .stop =
            [this, alive] {
              if (!alive.expired() && m_nameChange) {
                m_nameChange->leave();
              }
            },
    });
  }

  bool PreviewEditController::renamingIn(const Location& root) const {
    return m_nameChange
        && !m_nameChange->root().empty()
        && locationWithin(Location::fromPath(m_nameChange->root().native()), root);
  }
} // namespace luciole
