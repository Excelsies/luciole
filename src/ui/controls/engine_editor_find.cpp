#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "i18n/i18n.h"
#include "incant/pattern_search.h"
#include "ui/controls/drop_later.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/find_bar.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/controls/place_list.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <utility>
#include <variant>

// Find and replace: the bar under the text, the matches, and going from one to the next. Nothing of it exists before
// the bar is opened or after it is closed.
namespace {
  namespace incant = luciole::incant;
  namespace request = luciole::incant::request;
  using i18n::tr;

  constexpr std::size_t kMostMatches = 10'000; // the engine stops there
  constexpr std::size_t kMostQueryBytes = 200; // of a selection taken as what to look for
  // Typing in the text goes on for this long before the matches are looked for again.
  constexpr auto kRest = std::chrono::milliseconds(150);
} // namespace

void EngineEditorView::openFind(const Turn& turn, bool replace) {
  if (!hooks.focusWanted || !turn.valid() || sayClosed()) {
    return; // the field could not be typed into
  }
  if (!m_find) {
    m_find = std::make_unique<Find>();
    auto made = std::make_unique<luciole::FindBar>();
    made->onQuery = [this] {
      m_find->step.reset();
      m_find->turn.reset();
      m_find->towardOrigin = true;
      m_find->replaces = false;
      m_find->wished = m_text.revision();
      seekMatches();
    };
    made->onStep = [this](bool forward) { stepMatch(m_line->turn(), forward); };
    made->onReplace = [this](bool everywhere) { replaceMatch(m_line->turn(), everywhere); };
    made->onClose = [this] { closeFind(); };
    made->onFocus = [this](InputArea& area) { hooks.focusWanted(area); };
    m_find->bar = static_cast<luciole::FindBar*>(addChild(std::move(made)));
    markLayoutDirty();
    needFrame();
  }
  if (replace) {
    m_find->bar->showReplacement();
  }
  m_find->edits = m_text.answeredEdits();
  m_find->caret = rows().selections.empty() ? 0 : rows().selections.front().start();
  m_find->caretLine = rows().caretLine;
  auto query = m_find->bar->query();
  if (m_find->bar->focused() != nullptr || matchSelected()) {
    m_find->bar->setQuery(query); // it goes on, with its pattern rather than the match selected for it
    hooks.focusWanted(m_find->bar->queryArea());
    return;
  }
  // A selection within one line is what to look for, else what was looked for last.
  const auto& selections = rows().selections;
  if (selections.size() == 1) {
    const auto& selection = selections.front();
    m_find->origin = selection.start();
    m_find->view = stand();
    const auto row = caretIndex();
    if (m_text.settled() && row && !selection.empty() && selection.end() - selection.start() <= kMostQueryBytes) {
      const auto line = lineAround(*row);
      if (selection.start() >= line.position && selection.end() <= line.position + line.text.size()) {
        query = line.text.substr(selection.start() - line.position, selection.end() - selection.start());
      }
    }
  }
  m_find->bar->setQuery(query);
  m_find->step.reset();
  m_find->turn.reset();
  hooks.focusWanted(m_find->bar->queryArea());
  askMatches();
}

void EngineEditorView::closeFind() {
  if (!m_find) {
    return;
  }
  // The bar may be what is calling, so it goes once it has returned.
  luciole::dropLater(removeChild(m_find->bar));
  m_find.reset();
  calmer();
  m_dirty = true;
  markLayoutDirty();
  if (hooks.focusWanted) {
    hooks.focusWanted(*m_area);
  }
  needFrame();
}

InputArea& EngineEditorView::keyArea() const {
  auto* const field = m_find ? m_find->bar->focused() : nullptr;
  if (field != nullptr) {
    return *field;
  }
  auto* const filter = m_places != nullptr ? m_places->filterArea() : nullptr;
  return filter != nullptr && filter->focused() ? *filter : *m_area;
}

float EngineEditorView::findHeight(Renderer& renderer) {
  if (!m_find) {
    return 0;
  }
  LayoutConstraints constraints;
  constraints.setExactWidth(width());
  return std::min(std::ceil(m_find->bar->measure(renderer, constraints).height), height());
}

void EngineEditorView::seekMatches() {
  if (!m_find->bar->options().pattern || m_find->bar->query().empty()) {
    askMatches();
    return;
  }
  m_find->known = false;
  m_find->matches.clear();
  m_find->search.reset();
  m_find->again = m_find->waiting; // the answer on its way is not for this question
  m_find->rest.start(kRest, [this] { askMatches(); });
  m_dirty = true;
  needFrame();
}

// The answer on its way has come, and is not for what is asked by now.
bool EngineEditorView::askedAnew() {
  m_find->waiting = false;
  if (!std::exchange(m_find->again, false)) {
    return false;
  }
  if (!m_find->rest.active()) {
    askMatches();
  }
  return true;
}

void EngineEditorView::askMatches() {
  m_find->rest.stop();
  m_find->known = false;
  m_find->matches.clear();
  m_find->search.reset();
  m_find->again = m_find->waiting; // the answer on its way is not for this question
  if (!visible()) {
    m_find->turn.reset();
    return; // asked once it is shown
  }
  m_find->revision = m_text.revision();
  m_dirty = true;
  needFrame();
  if (m_find->bar->query().empty()) {
    if (std::exchange(m_find->towardOrigin, false)) {
      showOrigin(m_line->turn());
    }
    m_find->turn.reset();
    m_find->bar->say({}, false);
    return;
  }
  if (m_find->waiting) {
    return; // one at a time
  }
  m_find->waiting = true;
  if (m_find->bar->options().pattern) {
    askPattern();
    return;
  }
  m_text.ask(
      request::find(m_find->bar->query(), m_find->bar->options()),
      [this, bar = std::weak_ptr<int>(m_find->alive)](incant::Reply reply) {
        if (bar.expired()) {
          return; // closed, and perhaps opened anew
        }
        if (!askedAnew()) {
          foundMatches(std::move(reply));
        }
        calmer();
      }
  );
}

// In an engine of its own, so a slow pattern keeps no text waiting, and with a limit on its time.
void EngineEditorView::askPattern() {
  m_text.copy([this, bar = std::weak_ptr<int>(m_find->alive)](auto content) {
    if (bar.expired()) {
      return;
    }
    if (!askedAnew() && content && visible()) {
      m_find->search = std::make_unique<incant::PatternSearch>(
          m_text.program(), std::move(*content), m_find->bar->query(), m_find->bar->options(),
          [this](incant::Reply reply) {
            m_find->search.reset(); // with its engine, before anything else is done
            foundMatches(std::move(reply));
          }
      );
    }
  });
}

void EngineEditorView::foundMatches(incant::Reply reply) {
  if (std::holds_alternative<incant::Places>(reply) && m_find->revision != m_text.revision()) {
    return; // the text went on; it is asked again
  }
  // Once the text was typed in again, the caret stays there.
  const bool counts = m_find->wished == m_text.revision();
  const auto turn = std::exchange(m_find->turn, std::nullopt).value_or(m_line->turn());
  const auto step = counts ? std::exchange(m_find->step, std::nullopt) : std::nullopt;
  const bool towardOrigin = std::exchange(m_find->towardOrigin, false) && counts;
  if (const auto* failure = std::get_if<incant::Failure>(&reply)) {
    m_find->replaces = false;
    if (failure->reason == incant::FailureReason::Stopped && !m_text.stopped()) {
      m_find->bar->say(tr("editing.find.gave-up"), false);
      needFrame();
    } else if (failure->reason == incant::FailureReason::Refused) {
      m_find->bar->say(failure->message, true);
      needFrame();
    }
    return;
  }
  const auto* places = std::get_if<incant::Places>(&reply);
  if (places == nullptr) {
    return;
  }
  m_find->matches.reserve(places->places.size());
  for (const auto& place : places->places) {
    m_find->matches.push_back({.start = place.start, .end = place.end});
  }
  m_find->known = true;
  m_dirty = true;
  if (std::exchange(m_find->replaces, false) && counts) {
    replaceMatch(turn, true);
    return;
  }
  if (step) {
    stepMatch(turn, *step);
  } else if (towardOrigin && m_find->matches.empty()) {
    showOrigin(turn);
  } else if (towardOrigin) {
    m_nextFrom = m_find->view;
    const auto next = std::ranges::lower_bound(m_find->matches, m_find->origin, {}, &Find::Match::start);
    const auto index = static_cast<std::size_t>(next - m_find->matches.begin()) % m_find->matches.size();
    showMatch(turn, index);
    closePassed(m_find->matches[index]);
  }
  countMatches();
  needFrame();
}

void EngineEditorView::showMatch(const Turn& turn, std::size_t index) {
  const auto& match = m_find->matches[index];
  m_find->opens = false;
  selectShown(turn, {.anchor = match.start, .head = match.end});
}

// What was found for the letters before the last ones does not stay selected or in view: both depend on what is looked
// for, and not on how fast it was typed.
void EngineEditorView::showOrigin(const Turn& turn) {
  m_nextFrom = m_find->view;
  selectShown(turn, {.anchor = m_find->origin, .head = m_find->origin});
  closePassed({.start = m_find->origin, .end = m_find->origin});
}

// The same goes for the folds it was in: those that do not hold what is shown now close again.
void EngineEditorView::closePassed(const Find::Match& shown) {
  std::vector<incant::Fold> passed;
  std::erase_if(m_find->opened, [&](const Find::Opened& fold) {
    const bool holds = std::ranges::any_of(std::array{shown.start, shown.end}, [&](std::uint32_t end) {
      return end > fold.hidden.start && end < fold.hidden.end;
    });
    if (!holds) {
      passed.push_back({.firstLine = fold.header, .lastLine = fold.last});
    }
    return !holds;
  });
  m_find->opens = true;
  if (!passed.empty()) {
    closeFolds(std::move(passed), false);
  }
}

std::optional<std::size_t> EngineEditorView::matchSelected() const {
  if (!m_find || !m_find->known || rows().selections.size() != 1) {
    return std::nullopt;
  }
  const auto& selection = rows().selections.front();
  const auto at = std::ranges::lower_bound(m_find->matches, selection.start(), {}, &Find::Match::start);
  const bool same = at != m_find->matches.end() && at->start == selection.start() && at->end == selection.end();
  return same ? std::optional(static_cast<std::size_t>(at - m_find->matches.begin())) : std::nullopt;
}

void EngineEditorView::countMatches() {
  if (!m_find || !m_find->known) {
    return;
  }
  const auto count = m_find->matches.size();
  const auto all = count >= kMostMatches ? std::format("{}+", count) : std::to_string(count);
  if (count == 0) {
    m_find->bar->say(tr("editing.find.none"), false);
  } else if (const auto selected = matchSelected()) {
    m_find->bar->say(tr("editing.find.position", "index", *selected + 1, "count", all), false);
  } else {
    m_find->bar->say(tr("editing.find.count", "count", all), false);
  }
}

void EngineEditorView::wishStep(const Turn& turn, bool forward) {
  m_find->step = forward;
  m_find->turn = turn; // what is typed next comes after it
  m_find->wished = m_text.revision();
}

void EngineEditorView::stepMatch(const Turn& turn, bool forward) {
  if (!m_find->known) {
    wishStep(turn, forward);
    if (!m_find->waiting && !m_find->search) {
      askMatches(); // it waited for a rest in typing, or gave up before
    }
    return;
  }
  if (m_find->matches.empty() || rows().selections.empty()) {
    return;
  }
  const auto count = m_find->matches.size();
  const auto& selection = rows().selections.back();
  std::size_t next = 0;
  if (const auto selected = matchSelected()) {
    next = forward ? *selected + 1 : *selected + count - 1;
  } else {
    // The first that starts at the caret or after it, or the one before that.
    const auto from = forward ? selection.end() : selection.start();
    const auto at = std::ranges::lower_bound(m_find->matches, from, {}, &Find::Match::start);
    next = static_cast<std::size_t>(at - m_find->matches.begin()) + (forward ? 0 : count - 1);
  }
  showMatch(turn, next % count);
}

void EngineEditorView::replaceMatch(const Turn& turn, bool everywhere) {
  if (!everywhere && (!m_find->known || !matchSelected())) {
    stepMatch(turn, true); // shows what would be replaced first
    return;
  }
  if (m_find->bar->query().empty() || (m_find->known && m_find->matches.empty())) {
    return;
  }
  const auto& bar = *m_find->bar;
  if (everywhere && bar.options().pattern && !m_find->known) {
    m_find->replaces = true; // the text's engine is given only a pattern that was found in time
    m_find->turn = turn;
    m_find->wished = m_text.revision();
    if (!m_find->rest.active() && !m_find->waiting && !m_find->search) {
      askMatches(); // it gave up before
    }
    return;
  }
  if (everywhere && bar.options().pattern && m_find->matches.size() >= kMostMatches) {
    m_find->bar->say(tr("editing.find.too-many"), false); // nobody knows how long it takes on the rest of the text
    needFrame();
    return;
  }
  act(turn, request::replace(bar.query(), bar.options(), bar.replacement(), !everywhere), true);
  if (!everywhere) {
    wishStep(turn, true);
  }
  askMatches();
}

bool EngineEditorView::findKey(const Turn& turn, const InputArea::KeyData& key, bool ctrl, bool shift) {
  const auto is = [&](char lower) {
    return key.sym == static_cast<std::uint32_t>(lower) || key.sym == static_cast<std::uint32_t>(lower - 'a' + 'A');
  };
  if (ctrl && !shift && (is('f') || is('h'))) {
    openFind(turn, is('h'));
  } else if (!ctrl && key.sym == XKB_KEY_F3) {
    if (m_find) {
      stepMatch(turn, !shift);
    } else {
      openFind(turn, false);
    }
  } else if (m_find && m_find->bar->focused() != nullptr) {
    m_find->bar->key(key);
  } else {
    return false;
  }
  return true;
}

void EngineEditorView::findHeard(Cause cause) {
  if (!m_find) {
    return;
  }
  // The file taken over again under the field: the caret stayed on its text, and the origin goes along with it, as does
  // what was in view around it.
  const auto caret = rows().selections.empty() ? 0 : rows().selections.front().start();
  const auto before = std::exchange(m_find->caret, caret);
  const auto lineBefore = std::exchange(m_find->caretLine, rows().caretLine);
  if (std::exchange(m_find->edits, m_text.answeredEdits()) != m_text.answeredEdits() && m_find->bar->focused()) {
    const auto along = [](std::uint32_t at, std::uint32_t from, std::uint32_t to) {
      return to >= from ? at + (to - from) : at - std::min(from - to, at);
    };
    m_find->origin = along(m_find->origin, before, caret);
    auto& view = m_find->view;
    view.position = along(view.position, before, caret);
    view.line = along(view.line, lineBefore, rows().caretLine);
    const double lines = static_cast<double>(rows().caretLine) - lineBefore;
    view.top = std::max(0.0, view.top + (lines * cellHeight()));
    m_find->opened.clear(); // of other lines
  }
  if (m_find->revision != m_text.revision()) {
    // Where the matches are now is not known: they are not shown until it is.
    m_find->known = false;
    m_find->matches.clear();
    m_find->search.reset();
    // Only the file taken over again comes before what is being looked for is found.
    if (m_find->turn || (m_find->towardOrigin && !m_find->bar->options().pattern)) {
      m_find->wished = m_text.revision();
      askMatches();
    } else {
      m_find->rest.start(kRest, [this] { askMatches(); });
    }
  } else if (cause != Cause::Look) {
    countMatches();
  }
}

void EngineEditorView::addMatches(RowRange range) {
  if (!m_find || m_find->matches.empty()) {
    return;
  }
  const double thick = std::max(1.0, std::round(m_scale));
  for (auto number = range.first; number < range.last; number = nextShown(number)) {
    const auto index = indexOf(number);
    if (!index) {
      continue;
    }
    const auto& row = rowAt(*index);
    const auto& cells = shownRow(*index).cells;
    const auto end = row.position + static_cast<std::uint32_t>(row.text.size());
    // Matches do not overlap, so their ends are in order as well.
    auto match = std::ranges::lower_bound(m_find->matches, row.position, {}, &Find::Match::end);
    for (; match != m_find->matches.end() && match->start <= end; ++match) {
      // The end of a row that goes on is the start of the next one.
      if (row.goneOn && match->end == row.position && match->start < match->end) {
        continue;
      }
      if (row.goesOn && match->start == end) {
        break;
      }
      const auto from = std::max(match->start, row.position) - row.position;
      const auto to = std::min(match->end, end) - row.position;
      const double x = originOf(*index) + (static_cast<double>(cells.columnAt(from)) * cellWidth());
      const double w = std::max(thick, static_cast<double>(cells.columnAt(to) - cells.columnAt(from)) * cellWidth());
      const double y = rowTop(number);
      if (x > m_viewportWidth * m_scale) {
        break;
      }
      // A frame: the characters keep the background their colors are readable on.
      m_textBatch->addRect(x, y, w, thick, m_caretColor);
      m_textBatch->addRect(x, y + cellHeight() - thick, w, thick, m_caretColor);
      m_textBatch->addRect(x, y, thick, cellHeight(), m_caretColor);
      m_textBatch->addRect(x + w - thick, y, thick, cellHeight(), m_caretColor);
    }
  }
}
