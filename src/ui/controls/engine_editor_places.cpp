#include "core/deferred_call.h"
#include "i18n/i18n.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/place_list.h"

#include <format>
#include <memory>
#include <utility>
#include <variant>

namespace {
  namespace incant = luciole::incant;

  // A line's text without the blanks before it.
  std::string trimmed(std::string_view text) {
    const auto start = text.find_first_not_of(" \t");
    return std::string(start == std::string_view::npos ? std::string_view() : text.substr(start));
  }
} // namespace

void EngineEditorView::followName(std::uint32_t position) {
  const auto revision = m_text.revision();
  m_text.ask(
      incant::request::follow(position), [this, alive = std::weak_ptr<int>(m_alive), revision](incant::Reply reply) {
        auto* places = std::get_if<incant::Places>(&reply);
        // A place without a name is refused, and places in a text that has changed since lead elsewhere.
        if (!alive.expired() && places != nullptr && visible() && revision == m_text.revision()) {
          choose(std::move(*places));
        }
      }
  );
}

void EngineEditorView::choose(incant::Places places) {
  if (places.places.empty()) {
    return;
  }
  if (places.places.size() == 1) {
    jump(places.places.front());
    return;
  }
  closePlaces();
  std::vector<luciole::PlaceList::Item> items;
  items.reserve(places.places.size());
  for (const auto& place : places.places) {
    items.push_back({.where = std::format("{}", place.line + 1), .text = trimmed(place.text)});
  }
  const auto count = std::format("{}", items.size());
  auto title = places.of == incant::PlacesOf::Declarations
      ? i18n::tr("editing.places.declarations", "count", count, "name", places.name)
      : i18n::tr("editing.places.uses", "count", count, "name", places.name);
  m_choices = std::move(places.places);
  auto list = std::make_unique<luciole::PlaceList>(std::move(title), std::move(items));
  list->onChosen = [this](std::size_t index) {
    const auto place = m_choices.at(index);
    closePlaces();
    jump(place);
  };
  list->onDismissed = [this] { closePlaces(); };
  m_places = static_cast<luciole::PlaceList*>(addChild(std::move(list)));
  markLayoutDirty();
  needFrame();
}

void EngineEditorView::jump(const incant::Place& place) {
  m_nextReveal = Reveal::Center;
  act(incant::request::select({{.anchor = place.start, .head = place.start}}), false);
}

void EngineEditorView::closePlaces() {
  if (m_places == nullptr) {
    return;
  }
  // The list may be what is calling, so it goes once it has returned.
  auto list = removeChild(std::exchange(m_places, nullptr));
  m_choices.clear();
  DeferredCall::callLater([list = std::shared_ptr<Node>(std::move(list))] {});
  markLayoutDirty();
  needFrame();
}
