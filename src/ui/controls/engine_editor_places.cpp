#include "i18n/i18n.h"
#include "ui/controls/drop_later.h"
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

void EngineEditorView::followName(Turn turn, std::uint32_t position) {
  if (!turn.valid() || sayClosed()) {
    return;
  }
  const auto revision = m_text.revision();
  m_text.ask(
      incant::request::follow(position),
      [this, alive = std::weak_ptr<int>(m_alive), turn = std::move(turn), revision,
       position](incant::Reply reply) mutable {
        if (alive.expired() || !visible()) {
          return;
        }
        if (revision != m_text.revision()) { // the file was taken over again, and the caret stayed on its text
          whenCalm(std::move(turn), [this](const Turn& turn) { followCaret(turn); });
        } else if (auto* places = std::get_if<incant::Places>(&reply); places != nullptr && !places->places.empty()) {
          followed(turn, std::move(*places), position);
        } else if (!sayClosed()) { // a place without a name is refused
          say(i18n::tr("editing.name.none"));
        }
      }
  );
}

void EngineEditorView::followed(const Turn& turn, incant::Places places, std::uint32_t position) {
  const auto imports = [](const incant::Place& place) { return place.kind == incant::PlaceKind::Import; };
  const bool declared = places.of == incant::PlacesOf::Declarations && !std::ranges::all_of(places.places, imports);
  if (!hooks.declarationWanted || declared) {
    choose(turn, std::move(places));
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
      [this, alive = std::weak_ptr<int>(m_alive), turn = turn, revision = m_text.revision(), position,
       places = std::move(places)](incant::Reply reply) mutable {
        if (alive.expired() || !visible()) {
          return;
        }
        if (revision != m_text.revision()) {
          whenCalm(std::move(turn), [this](const Turn& turn) { followCaret(turn); });
          return;
        }
        const auto* const uses = std::get_if<incant::Places>(&reply);
        const auto here = [&](const incant::Place& use) { return use.start <= position && position <= use.end; };
        const auto* const own = uses != nullptr ? std::to_address(std::ranges::find_if(uses->places, here)) : nullptr;
        const bool known = own != nullptr && own != uses->places.data() + uses->places.size();
        if (known && (own->kind == incant::PlaceKind::Use || own->kind == incant::PlaceKind::Import)) {
          hooks.declarationWanted(std::move(places.name));
        } else {
          choose(turn, std::move(places));
        }
      }
  );
}

void EngineEditorView::choose(const Turn& turn, incant::Places places) {
  if (places.places.size() == 1) {
    jump(turn, places.places.front().start);
    return;
  }
  closePlaces();
  const auto rows = std::min(places.places.size(), luciole::PlaceList::kMostRows);
  showList(turn, std::make_unique<luciole::PlaceList>(std::string(), rows));
  listPlaces(std::move(places));
}

void EngineEditorView::listPlaces(incant::Places places) {
  std::vector<luciole::PlaceList::Item> items;
  items.reserve(places.places.size());
  for (const auto& place : places.places) {
    items.push_back({.where = std::format("{}", place.line + 1), .text = trimmed(place.text)});
  }
  const auto count = std::format("{}", items.size());
  const bool declarations = places.of == incant::PlacesOf::Declarations;
  m_lists = declarations ? Listed::Declarations : Listed::Uses;
  m_places->setTitle(
      declarations ? i18n::tr("editing.places.declarations", "count", count, "name", places.name)
                   : i18n::tr("editing.places.uses", "count", count, "name", places.name)
  );
  m_listName = std::move(places.name);
  m_choices = std::move(places.places);
  m_places->replace(std::move(items));
  placeList();
}

void EngineEditorView::showList(const Turn& /*turn*/, std::unique_ptr<luciole::PlaceList> list) {
  list->onChosen = [this](std::size_t index) {
    if (m_listOwed || !m_text.settled()) {
      return; // a click on places from before the file was taken over again
    }
    const auto place = m_choices.at(index).start;
    closePlaces();
    jump(m_line->turn(), place);
  };
  list->onDismissed = [this] { closePlaces(); };
  closeNames();
  m_places = static_cast<luciole::PlaceList*>(addChild(std::move(list)));
  markLayoutDirty();
  needFrame();
  ++m_listed;
  m_listFrom = m_text.answeredEdits();
}

void EngineEditorView::placesHeard() {
  if (m_places == nullptr || std::exchange(m_listFrom, m_text.answeredEdits()) == m_text.answeredEdits()) {
    return;
  }
  // Nothing but the file taken over again changes the text while a list has the keys.
  if (m_lists == Listed::Lines) {
    m_places->setTitle(i18n::tr("editing.go-to-line.title", "count", rows().lineCount));
  } else if (!m_listOwed) {
    m_listOwed = true;
    whenSettled([this, number = m_listed] {
      if (m_places != nullptr && m_listed == number) {
        m_lists == Listed::Outline ? askOutline() : askPlaces();
      }
    });
  }
}

void EngineEditorView::askPlaces() {
  const auto revision = m_text.revision();
  auto question = m_lists == Listed::Uses ? incant::request::uses(caretAnywhere())
                                          : incant::request::follow(caretAnywhere()); // the caret stayed on its name
  m_text.ask(
      std::move(question),
      [this, alive = std::weak_ptr<int>(m_alive), number = m_listed, revision](incant::Reply reply) {
        if (alive.expired() || m_places == nullptr || m_listed != number) {
          return;
        }
        if (revision != m_text.revision()) {
          whenSettled([this, number] {
            if (m_places != nullptr && m_listed == number) {
              askPlaces();
            }
          });
          return;
        }
        m_listOwed = false;
        auto* const places = std::get_if<incant::Places>(&reply);
        if (places != nullptr && !places->places.empty() && places->name == m_listName) {
          listPlaces(std::move(*places));
        } else {
          closePlaces();
          if (!sayClosed()) {
            say(i18n::tr("editing.places.gone"));
          }
        }
        calmer();
        needFrame();
      }
  );
}

void EngineEditorView::openOutline(const Turn& turn) {
  if (!hooks.focusWanted || !turn.valid() || sayClosed()) {
    return; // the field could not be typed into
  }
  closePlaces();
  // Open before the answer, so that what is typed next goes to the field.
  auto list = std::make_unique<luciole::PlaceList>(i18n::tr("editing.outline.reading"), luciole::PlaceList::kMostRows);
  auto& field = list->filterBy(i18n::tr("editing.outline.filter"));
  showList(turn, std::move(list));
  m_lists = Listed::Outline;
  m_listOwed = true; // Enter and the arrows wait for it
  hooks.focusWanted(field);
  askOutline();
}

void EngineEditorView::askOutline() {
  const auto revision = m_text.revision();
  m_text.ask(
      incant::request::outline(),
      [this, alive = std::weak_ptr<int>(m_alive), number = m_listed, revision](incant::Reply reply) {
        if (alive.expired() || m_places == nullptr || m_listed != number) {
          return;
        }
        if (revision != m_text.revision()) { // the file was taken over again
          whenSettled([this, number] {
            if (m_places != nullptr && m_listed == number) {
              askOutline();
            }
          });
          return;
        }
        m_listOwed = false;
        const auto* const failure = std::get_if<incant::Failure>(&reply);
        if (auto* places = std::get_if<incant::Places>(&reply)) {
          fillOutline(std::move(*places));
        } else if (failure != nullptr && failure->reason == incant::FailureReason::Refused) {
          m_places->setTitle(failure->message);
        } else {
          closePlaces();
          (void)sayClosed();
        }
        calmer();
        needFrame();
      }
  );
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
  const bool again = m_places->count() > 0; // then what is marked stays so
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
  m_places->replace(std::move(items));
  placeList(); // a key may come before the next frame, and a page is what is seen
  m_places->startAt(around, !again);
}

void EngineEditorView::openGoToLine(const Turn& turn) {
  if (!goesToLines() || !turn.valid() || sayClosed()) {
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
    if (hooks.jumping) {
      hooks.jumping(caretAnywhere());
    }
    moveShown(m_line->turn(), incant::request::go(place->first, place->second));
  };
  showList(turn, std::move(list));
  m_lists = Listed::Lines;
  hooks.focusWanted(field);
}

void EngineEditorView::closePlaces() {
  if (m_places == nullptr) {
    return;
  }
  // The list may be what is calling, so it goes once it has returned.
  const auto* const field = m_places->filterArea();
  const bool typing = field != nullptr && field->focused();
  luciole::dropLater(removeChild(std::exchange(m_places, nullptr)));
  m_choices.clear();
  m_listName.clear();
  m_listOwed = false;
  calmer();
  if (typing && hooks.focusWanted) {
    hooks.focusWanted(*m_area);
  }
  markLayoutDirty();
  needFrame();
}
