#include "app/page/preview_edit_controller.h"
#include "config/text_places.h"

#include <algorithm>
#include <chrono>
#include <optional>
#include <utility>

// Going to places in texts, in the edited file and in others, and back again.
namespace luciole {
  namespace {
    constexpr std::size_t kMostPlacesBack = 50;
    // A file that is not shown and read by then no longer opens by itself.
    constexpr auto kPatience = std::chrono::seconds(10);
  } // namespace

  void PreviewEditController::goTo(const Location& file, std::uint32_t position) {
    travel({.file = file, .position = position, .name = {}}, false);
  }

  void PreviewEditController::findUses(incant::Places places) {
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
    auto away = [this, alive = std::weak_ptr<int>(m_alive), to = std::move(to), from = std::move(from), back] {
      if (alive.expired()) {
        return; // the page went
      }
      if (m_session) {
        m_editorComes.reset(); // the question was closed without an answer: the changes stay, and so does the user
        return;
      }
      left(from, back);
      m_destination = Destination{.place = to, .until = std::chrono::steady_clock::now() + kPatience};
      m_hooks.open(to.file);
    };
    if (leave(away, true)) {
      away();
    }
  }

  void PreviewEditController::left(std::optional<TextTarget> from, bool back) {
    if (back) {
      if (!m_history.empty()) {
        m_history.pop_back();
      }
    } else if (from) {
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
