#include "core/deferred_call.h"
#include "i18n/i18n.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/place_list.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <limits>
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

  // `12` or `12:5`, both counted from 1; a number too large for a text is as good as its end.
  std::optional<std::pair<std::uint32_t, std::uint32_t>> lineAndColumn(std::string_view text) {
    const auto start = text.find_first_not_of(' ');
    text = start == std::string_view::npos ? std::string_view()
                                           : text.substr(start, text.find_last_not_of(' ') + 1 - start);
    const auto number = [](std::string_view digits) -> std::optional<std::uint32_t> {
      std::uint32_t value = 0;
      const auto* const end = digits.data() + digits.size();
      const auto read = std::from_chars(digits.data(), end, value);
      if (read.ptr != end || read.ec == std::errc::invalid_argument) {
        return std::nullopt;
      }
      if (read.ec == std::errc::result_out_of_range) {
        return std::numeric_limits<std::uint32_t>::max() - 1;
      }
      return value > 0 ? std::optional(value - 1) : std::nullopt;
    };
    const auto colon = text.find(':');
    const auto line = number(text.substr(0, colon));
    const auto column = colon == std::string_view::npos ? std::optional(0U) : number(text.substr(colon + 1));
    return line && column ? std::optional(std::pair(*line, *column)) : std::nullopt;
  }
} // namespace

void EngineEditorView::followName(std::uint32_t position) {
  const auto revision = m_text.revision();
  m_text.ask(
      incant::request::follow(position),
      [this, alive = std::weak_ptr<int>(m_alive), revision, position](incant::Reply reply) {
        auto* places = std::get_if<incant::Places>(&reply);
        // A place without a name is refused, and places in a text that has changed since lead elsewhere.
        if (!alive.expired() && places != nullptr && visible() && revision == m_text.revision()) {
          followed(std::move(*places), position);
        }
      }
  );
}

void EngineEditorView::followed(incant::Places places, std::uint32_t position) {
  const auto imports = [](const incant::Place& place) { return place.kind == incant::PlaceKind::Import; };
  const bool declared = places.of == incant::PlacesOf::Declarations && !std::ranges::all_of(places.places, imports);
  if (!hooks.declarationWanted || declared || places.places.empty()) {
    choose(std::move(places));
    return;
  }
  if (places.of == incant::PlacesOf::Declarations) {
    hooks.declarationWanted(std::move(places.name));
    return;
  }
  // The uses are given for a name that is declared at this place, and for one that is not declared at all. Which of the
  // two it is, and whether the declaration is only an import, the uses of a scan tell.
  auto name = places.name;
  m_text.scan(
      std::move(name),
      [this, alive = std::weak_ptr<int>(m_alive), revision = m_text.revision(), position,
       places = std::move(places)](incant::Reply reply) mutable {
        if (alive.expired() || !visible() || revision != m_text.revision()) {
          return;
        }
        const auto* const uses = std::get_if<incant::Places>(&reply);
        const auto here = [&](const incant::Place& use) { return use.start <= position && position <= use.end; };
        const auto* const own = uses != nullptr ? std::to_address(std::ranges::find_if(uses->places, here)) : nullptr;
        const bool known = own != nullptr && own != uses->places.data() + uses->places.size();
        if (known && (own->kind == incant::PlaceKind::Use || own->kind == incant::PlaceKind::Import)) {
          hooks.declarationWanted(std::move(places.name));
        } else {
          choose(std::move(places));
        }
      }
  );
}

void EngineEditorView::choose(incant::Places places) {
  if (places.places.empty()) {
    return;
  }
  if (places.places.size() == 1) {
    jump(places.places.front().start);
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
  showList(std::move(list));
}

std::uint32_t EngineEditorView::showList(std::unique_ptr<luciole::PlaceList> list) {
  list->onChosen = [this, revision = m_text.revision()](std::size_t index) {
    const auto place = m_choices.at(index).start;
    closePlaces();
    if (revision == m_text.revision()) { // the file may have been taken over again meanwhile
      jump(place);
    }
  };
  list->onDismissed = [this] { closePlaces(); };
  closeNames();
  m_places = static_cast<luciole::PlaceList*>(addChild(std::move(list)));
  markLayoutDirty();
  needFrame();
  return ++m_listed;
}

void EngineEditorView::openOutline() {
  if (!hooks.focusWanted) {
    return; // the field could not be typed into
  }
  closePlaces();
  // Open before the answer, so that what is typed next goes to the field.
  auto list = std::make_unique<luciole::PlaceList>(i18n::tr("editing.outline.reading"), luciole::PlaceList::kMostRows);
  auto& field = list->filterBy(i18n::tr("editing.outline.filter"));
  const auto number = showList(std::move(list));
  hooks.focusWanted(field);
  // Every edit was sent, so the answer is for the text as it is now, or a failure once that changes.
  m_text.ask(incant::request::outline(), [this, alive = std::weak_ptr<int>(m_alive), number](incant::Reply reply) {
    if (alive.expired() || m_places == nullptr || m_listed != number) {
      return;
    }
    if (auto* places = std::get_if<incant::Places>(&reply)) {
      fillOutline(std::move(*places));
    } else if (
        const auto* failure = std::get_if<incant::Failure>(&reply);
        failure != nullptr && failure->reason == incant::FailureReason::Refused
    ) {
      m_places->setTitle(failure->message);
    } else {
      closePlaces();
    }
    needFrame();
  });
}

void EngineEditorView::fillOutline(incant::Places places) {
  constexpr std::size_t kMostPlaces = 10'000; // the engine stops there
  constexpr std::uint32_t kDeepest = 8;       // that is drawn deeper than the one around it
  const bool all = places.places.size() < kMostPlaces;
  // Several in one line have the same text, so the first one stands for them.
  const auto same = std::ranges::unique(places.places, {}, &incant::Place::line);
  places.places.erase(same.begin(), same.end());
  const auto count = places.places.size();
  m_places->setTitle(
      count == 0 ? i18n::tr("editing.outline.none")
                 : i18n::tr("editing.outline.count", "count", std::format("{}{}", count, all ? "" : "+"))
  );
  std::vector<luciole::PlaceList::Item> items;
  items.reserve(count);
  std::size_t around = 0;
  for (auto& place : places.places) {
    if (place.line <= rows().caretLine) {
      around = items.size();
    }
    items.push_back(
        {.where = std::format("{}", place.line + 1),
         .text = std::string(std::size_t{2} * std::min(place.depth, kDeepest), ' ') + trimmed(place.text)}
    );
    place.text = {};
  }
  m_choices = std::move(places.places);
  m_places->append(std::move(items));
  m_places->select(around);
}

void EngineEditorView::openGoToLine() {
  if (!goesToLines()) {
    return;
  }
  closePlaces();
  auto list = std::make_unique<luciole::PlaceList>(i18n::tr("editing.go-to-line.title", "count", rows().lineCount), 0);
  auto& field = list->filterBy(i18n::tr("editing.go-to-line.field"));
  list->onEntered = [this](const std::string& text) {
    const auto place = lineAndColumn(text);
    if (!place) {
      m_places->refuse();
      return;
    }
    closePlaces();
    if (const auto from = caretPosition(); from && hooks.jumping) {
      hooks.jumping(*from);
    }
    moveShown(incant::request::go(place->first, place->second));
  };
  showList(std::move(list));
  hooks.focusWanted(field);
}

void EngineEditorView::closePlaces() {
  if (m_places == nullptr) {
    return;
  }
  // The list may be what is calling, so it goes once it has returned.
  const auto* const field = m_places->filterArea();
  const bool typing = field != nullptr && field->focused();
  auto list = removeChild(std::exchange(m_places, nullptr));
  m_choices.clear();
  DeferredCall::callLater([list = std::shared_ptr<Node>(std::move(list))] {});
  if (typing && hooks.focusWanted) {
    hooks.focusWanted(*m_area);
  }
  markLayoutDirty();
  needFrame();
}
