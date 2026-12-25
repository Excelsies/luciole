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
    travel({.file = file, .position = position}, false);
  }

  void PreviewEditController::findUses(incant::Places places) {
    m_hooks.uses({
        .file = *m_file,
        .places = std::move(places),
        .choose = [this, alive = std::weak_ptr<int>(m_alive)](const Location& file, std::uint32_t position) {
          if (!alive.expired()) {
            goTo(file, position);
          }
        },
    });
  }

  void PreviewEditController::goBack() {
    if (!m_history.empty()) {
      travel(m_history.back(), true);
    }
  }

  void PreviewEditController::travel(TextPlace to, bool back) {
    std::optional<TextPlace> from;
    if (const auto caret = m_session ? m_session->caret() : std::nullopt) {
      from = TextPlace{.file = *m_file, .position = *caret};
    }
    if (m_session && m_file == to.file) {
      left(std::move(from), back);
      m_session->goTo(to.position);
      return;
    }
    auto away = [this, alive = std::weak_ptr<int>(m_alive), to = std::move(to), from = std::move(from), back] {
      if (alive.expired() || m_session) {
        return; // the page went, or the question was closed without an answer: the changes stay, and so does the user
      }
      left(from, back);
      m_destination = Destination{.place = to, .until = std::chrono::steady_clock::now() + kPatience};
      m_hooks.open(to.file);
    };
    if (leave(away, true)) {
      away();
    }
  }

  void PreviewEditController::left(std::optional<TextPlace> from, bool back) {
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
      m_session->goTo(m_destination->place.position);
    } else if (const auto place = m_places != nullptr ? m_places->lookup(*m_file) : std::nullopt) {
      m_session->restore(*place);
    }
    m_destination.reset(); // another file is edited now
  }

  void PreviewEditController::keepPlace() {
    if (const auto place = m_places != nullptr && m_session ? m_session->place() : std::nullopt) {
      m_places->leave(*m_file, *place);
    }
  }
} // namespace luciole
