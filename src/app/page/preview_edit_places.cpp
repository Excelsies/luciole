#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_engine.h"
#include "config/text_places.h"
#include "i18n/i18n.h"
#include "ui/controls/engine_editor_view.h"

#include <algorithm>
#include <chrono>
#include <optional>
#include <utility>

// Going to places in texts, in the edited file and in others, and back again.
namespace luciole {
  namespace {
    constexpr std::size_t kMostPlacesBack = EngineEditorView::kMostSpots; // each has a mark in the view
    // A file that is not shown and read by then no longer opens by itself.
    constexpr auto kPatience = std::chrono::seconds(10);

    // The Incant editor among a slot's content, if it is there.
    EngineEditorView* editorIn(Node* node) {
      if (auto* const found = dynamic_cast<EngineEditorView*>(node); found != nullptr || node == nullptr) {
        return found;
      }
      for (const auto& child : node->children()) {
        if (auto* const found = editorIn(child.get())) {
          return found;
        }
      }
      return nullptr;
    }
  } // namespace

  void PreviewEditController::goTo(const Location& file, std::uint32_t position) {
    travel({.file = file, .position = position, .name = {}}, false);
  }

  void PreviewEditController::findUses(incant::Places places) {
    if (!opensWindow()) {
      return;
    }
    const bool declarations = places.of == incant::PlacesOf::Declarations;
    auto listed = std::make_shared<bool>(false);
    m_declarationListed = listed;
    const std::weak_ptr<int> alive = m_alive;
    m_hooks.uses({
        .file = *m_file,
        .places = std::move(places),
        .choose =
            [this, alive, file = *m_file, revision = m_session->revision()](TextTarget target) {
              if (alive.expired()) {
                return;
              }
              if (!target.identity && target.file == file) {
                target.editedRevision = revision;
              }
              travel(std::move(target), false);
            },
        .turn = declarations ? std::optional(m_line->turn()) : std::nullopt,
        .listed = [listed = std::move(listed)] { *listed = true; },
    });
  }

  void PreviewEditController::goBack() {
    if (!m_history.empty()) {
      travel(m_history.back(), true);
    }
  }

  void PreviewEditController::travel(TextTarget to, bool back) {
    std::optional<TextTarget> from;
    if (const auto caret = m_session ? m_session->caret() : std::nullopt) {
      from = TextTarget{.file = *m_file, .position = *caret, .name = {}};
    }
    if (m_session && m_file == to.file) {
      left(std::move(from), back);
      auto* const editor = to.spot && m_view != nullptr ? editorIn(m_view->content()) : nullptr;
      if (editor != nullptr && editor->goToSpot(*to.spot)) {
        return;
      }
      const bool same =
          to.editedRevision ? *to.editedRevision == m_session->revision() : !to.identity || *to.identity == m_identity;
      if (same || to.name.empty()) {
        m_session->goTo(to.position);
      } else {
        m_session->goToName(to.name, to.line);
      }
      return;
    }
    waitForEditor();
    if (!m_session) {
      depart(std::move(to), std::move(from), back);
      return;
    }
    // The text stays when the other file cannot be edited: that is looked for first, on a worker.
    if (m_looksAhead) {
      m_looksAhead->cancel();
    }
    m_looksAhead = CancelToken{};
    const auto file = to.file;
    startEditLook(
        file, m_hooks.leftOut ? m_hooks.leftOut() : NamesLeftOut{}, *m_looksAhead,
        [this, alive = std::weak_ptr<int>(m_alive), token = *m_looksAhead, to = std::move(to), from = std::move(from),
         back](const std::optional<std::string>& refusal) mutable {
          if (alive.expired() || token.cancelled()) {
            return;
          }
          m_looksAhead.reset();
          if (!waitsForEditor()) {
            return; // it took too long
          }
          if (refusal && m_session) {
            goesNowhere(*refusal);
          } else {
            depart(std::move(to), std::move(from), back);
          }
        }
    );
  }

  void PreviewEditController::depart(TextTarget to, std::optional<TextTarget> from, bool back) {
    auto away = [this, alive = std::weak_ptr<int>(m_alive), to = std::move(to), from = std::move(from), back] {
      if (alive.expired()) {
        return; // the page went
      }
      if (m_session) {
        // The question was closed without an answer: the changes stay, and so does the user. What was typed meanwhile
        // was for the other file.
        stopWaiting();
        return;
      }
      left(from, back);
      m_destination = Destination{.place = to, .until = std::chrono::steady_clock::now() + kPatience};
      m_hooks.open(to.file, std::nullopt);
    };
    if (leave(away)) {
      away();
    }
  }

  void PreviewEditController::left(std::optional<TextTarget> from, bool back) {
    if (back) {
      if (!m_history.empty()) {
        m_history.pop_back();
      }
    } else if (from) {
      auto* const editor =
          m_session && m_file == from->file && m_view != nullptr ? editorIn(m_view->content()) : nullptr;
      if (editor != nullptr) {
        from->spot = editor->keepSpot(from->position);
      }
      if (m_history.size() == kMostPlacesBack) {
        m_history.erase(m_history.begin());
      }
      m_history.push_back(std::move(*from));
    }
  }

  bool PreviewEditController::awaits(const Location& file) const {
    return m_destination
        && m_destination->place.file == file
        && std::chrono::steady_clock::now() < m_destination->until;
  }

  std::string PreviewEditController::missing(const Location& file) {
    m_destination.reset();
    goesNowhere(i18n::tr("editing.target.not-listed", "name", file.displayName().value_or(std::string())));
    return m_remark;
  }

  void PreviewEditController::arrive() {
    if (awaits(*m_file)) {
      const auto& to = m_destination->place;
      if (to.name.empty() || (to.identity && *to.identity == m_identity)) {
        m_session->goTo(to.position);
      } else {
        m_session->goToName(to.name, to.line); // the file changed since it was searched
      }
    } else if (const auto place = m_places != nullptr ? m_places->lookup(*m_file) : std::nullopt) {
      m_session->restore(*place);
    }
    m_destination.reset(); // another file is edited now
    m_editorComes.reset();
  }

  void PreviewEditController::keepPlace() {
    if (const auto place = m_places != nullptr && m_session ? m_session->place() : std::nullopt) {
      m_places->leave(*m_file, *place);
    }
  }
} // namespace luciole
