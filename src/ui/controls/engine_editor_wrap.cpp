#include "ui/controls/engine_editor_wrap.h"

#include "ui/controls/engine_editor_extras.h"
#include "ui/controls/engine_editor_folds.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <utility>

// Lines broken into rows: when a layout is asked for, and what stays in view when another one comes.
namespace {
  namespace editing = luciole::editing;
  namespace incant = luciole::incant;
  namespace request = luciole::incant::request;

  constexpr std::size_t kMostListed = 1000; // lines the engine follows in a layout

  std::uint32_t endOf(const incant::Row& row) { return row.position + static_cast<std::uint32_t>(row.text.size()); }
} // namespace

bool EngineEditorView::wrapped() const { return m_wrap && m_wrap->on; }

void EngineEditorView::startWrap() {
  m_wrap = std::make_unique<Wrap>();
  // Another view may have left the text in a layout.
  m_wrap->asked.layout.number = m_text.layoutNumber();
  m_wrap->shown.layout.number = rows().layout;
  m_wrap->lastNumber = std::max(m_text.layoutNumber(), rows().layout);
  m_text.onLayoutLost = [this] {
    m_wrap->lost = true;
    if (!laidOut()) {
      m_wrap->goal.reset(); // the view stands there already
    }
    m_dirty = true;
    needFrame();
  };
}

void EngineEditorView::setWrapped(bool wrapped) {
  if (wrapped == this->wrapped()) {
    return;
  }
  if (!m_wrap) {
    startWrap();
  }
  m_wrap->on = wrapped;
  m_wrap->lost = false;
  m_dirty = true;
  markLayoutDirty();
  needFrame();
}

bool EngineEditorView::wantsLayout() const { return m_wrap && m_wrap->on && !m_wrap->lost && mayWrap(); }

bool EngineEditorView::mayAskForRows() const {
  if (!m_wrap) {
    return true;
  }
  return !m_text.layoutUnanswered() && (wantsLayout() || !laidOut());
}

std::uint32_t EngineEditorView::rowsWanted() const {
  const double high = m_viewportHeight * m_scale / std::max(1, cellHeight());
  return static_cast<std::uint32_t>(std::clamp(std::ceil(high) + 1, 1.0, 1000.0)) + (2 * kLinesBeside);
}

EngineEditorView::Wrap::LaidOut EngineEditorView::Wrap::wanted(const EngineEditorView& view) const {
  // The room of the bar is left free, so that the width does not depend on whether there is one. One cell more takes
  // the blank or the caret after a full row.
  const double room =
      ((view.m_viewportWidth - Style::scrollbarWidth) * view.m_scale) - view.gutter() - (2.0 * view.margin());
  const double cells = std::floor(room / std::max(1, view.cellWidth())) - 1;
  LaidOut out{
      .layout =
          {.number = asked.layout.number,
           .width = static_cast<std::uint32_t>(std::clamp<double>(cells, request::kLeastWidth, request::kMostWidth)),
           .tab = view.m_tab,
           .hidden = {},
           .listed = {}},
      .listedFor = {},
  };
  if (view.m_folds) {
    out.layout.hidden.reserve(view.m_folds->closed.size());
    for (const auto& fold : view.m_folds->closed) {
      out.layout.hidden.emplace_back(fold.header + 1, fold.last);
    }
  }
  if (view.m_extras) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> below; // lines and elements
    for (const auto& element : view.m_extras->elements) {
      if (element.line && element.place == EditorElement::Place::Below && !view.lineHidden(*element.line)) {
        below.emplace_back(*element.line, element.id);
      }
    }
    std::ranges::sort(below);
    below.resize(std::min(below.size(), kMostListed));
    for (const auto& [line, id] : below) {
      out.layout.listed.push_back(line);
      out.listedFor.push_back(id);
    }
  }
  return out;
}

double EngineEditorView::leastWidth() const { return (2.0 * margin()) + ((request::kLeastWidth + 1.0) * cellWidth()); }

void EngineEditorView::askForLayout() {
  auto& wrap = *m_wrap;
  if (m_text.closed()) {
    return;
  }
  if (!wantsLayout()) {
    if (std::exchange(wrap.asked, {}).layout.number != 0) {
      const auto first = wrap.place.line - std::min(wrap.place.line, kLinesBeside);
      m_text.endLayout(first, rowsWanted());
    }
    return;
  }
  // One at a time. The next one starts from a place in the text as it is now, and from lines that are known.
  const bool known = (m_text.settled() && wrap.place.top == m_top && wrap.place.edits == m_text.answeredEdits())
      || rows().rows.empty()
      || (wrap.goal && m_text.settled());
  if (m_text.laysOut() || !known || !anchorsSettled() || cellWidth() == 0) {
    return;
  }
  auto next = wrap.wanted(*this);
  if (next.layout.number != 0 && next.layout == wrap.asked.layout) {
    return;
  }
  next.layout.number = ++wrap.lastNumber;
  wrap.asked = std::move(next);
  m_text.layOut(wrap.asked.layout, wrap.goal ? 0 : wrap.place.position, kLinesBeside, rowsWanted());
}

bool EngineEditorView::layoutOwed() const {
  if (!m_wrap || !visible() || m_viewportWidth <= 0 || cellWidth() == 0) {
    return false;
  }
  const auto& asked = m_wrap->asked.layout;
  if (!wantsLayout()) {
    return asked.number != 0 || laidOut(); // what is hidden is passed over by the lines in view
  }
  return asked.number == 0 || m_wrap->wanted(*this).layout != asked;
}

void EngineEditorView::seekLayout() {
  if (layoutOwed()) {
    measureRows();
    takePlace();
    askForLayout();
  }
}

void EngineEditorView::rowsHeard() {
  if (!m_wrap) {
    return;
  }
  auto& wrap = *m_wrap;
  const bool other = rows().layout != wrap.shown.layout.number;
  if (other) {
    // Nothing that is known by the rows from before holds for these.
    wrap.shown = laidOut() && rows().layout == wrap.asked.layout.number ? wrap.asked : Wrap::LaidOut{};
    wrap.shown.layout.number = rows().layout;
    wrap.seeks = true;
    m_cellTexts.clear();
    m_cells.clear();
    m_widest = 0;
    m_lineRows = {};
    if (m_folds) {
      m_folds->wanted.clear();
      dropFarRows();
    }
    if (!laidOut() && m_folds) {
      m_lineRows.setHidden(m_folds->hiddenLines());
    }
    m_lineRows.setGaps(gaps());
  } else if (!wrap.shown.listedFor.empty()) {
    rearrange([this] { m_lineRows.setGaps(gaps()); }); // an edit may have moved them
  }
  if (other || (laidOut() && !m_text.looking())) {
    const auto first = rows().firstRow;
    m_asked = {.first = first, .last = first + static_cast<std::uint32_t>(rows().rows.size())};
  }
  if (wrap.goal) {
    standAtGoal();
  }
  if (wrap.seeks) {
    standAtPlace();
  }
}

std::uint32_t EngineEditorView::goalLine() const {
  // Never past the last line, whose first row is where such a goal stands.
  const auto goal = std::min(*m_wrap->goal, rows().lineCount - 1);
  auto line = goal;
  if (m_folds) {
    for (const auto& fold : m_folds->closed) {
      if (fold.header < line && goal <= fold.last) {
        line = fold.header;
      }
    }
  }
  return line;
}

void EngineEditorView::standAtGoal() {
  const auto goal = goalLine();
  std::uint32_t row = m_lineRows.shownAt(goal);
  if (laidOut()) {
    const auto& known = rows().rows;
    auto at = std::ranges::upper_bound(known, goal, {}, &incant::Row::line);
    const bool later = at != known.end() || rows().firstRow + known.size() == rows().rowCount;
    while (at != known.begin() && std::prev(at)->goneOn) {
      --at;
    }
    if (at == known.begin()) {
      return; // askForRows() looks for it
    }
    // Its first row is enough, however many rows go on after the ones known.
    if (!later && std::prev(at)->line != goal) {
      return;
    }
    row = rows().firstRow + static_cast<std::uint32_t>(at - known.begin()) - 1;
  } else if (wantsLayout()) {
    return; // the layout that comes says where it is
  }
  m_wrap->goal.reset();
  m_wrap->seeks = false;
  m_top = goal > 0 ? textTop(row) + margin() : 0;
  m_shownTop = m_top;
}

void EngineEditorView::takePlace() {
  auto& place = m_wrap->place;
  const bool asKnown = m_text.settled() && m_measured == m_text.heard() && !rows().rows.empty() && cellHeight() > 0;
  const bool same = place.rowCount > 0 && place.top == m_top && place.edits == m_text.answeredEdits();
  if (same || !asKnown || m_wrap->seeks || m_wrap->goal) {
    return;
  }
  const auto number = std::min(rowUnder(m_top - margin()), rows().rowCount - 1);
  if (const auto index = indexOf(number)) {
    place = {
        .position = rowAt(*index).position,
        .line = rowAt(*index).line,
        .into = m_top - margin() - textTop(number),
        .top = m_top,
        .edits = m_text.answeredEdits(),
        .rowCount = rows().rowCount,
    };
  }
}

void EngineEditorView::standAtPlace() {
  auto& place = m_wrap->place;
  std::optional<std::uint32_t> row;
  if (!laidOut()) {
    row = m_lineRows.shownAt(std::min(place.line, rows().lineCount - 1));
  } else if (const auto index = indexHolding(place.position)) {
    const auto& found = rowAt(*index);
    const auto number = numberOf(*index);
    const bool inside = found.goesOn ? place.position < endOf(found) : place.position <= endOf(found);
    if (inside || *index + 1 < rows().rows.size() || number + 1 == rows().rowCount) {
      row = number;
    }
  }
  if (!row) {
    return; // askForRows() looks for it
  }
  m_wrap->seeks = false;
  // A scroll to rows that were not known yet goes on from there, as far as it went in the text.
  const double further = (m_top - place.top) * rows().rowCount / std::max(1U, place.rowCount);
  const double high = textTop(*row + 1) - textTop(*row);
  if (place.rowCount == 0) {
    place.into = -margin();
  }
  place.top = textTop(*row) + margin() + (place.into < high ? place.into : std::max(0.0, high - 1));
  place.rowCount = rows().rowCount;
  m_top = place.top + std::round(further);
  m_shownTop = m_top;
}

EngineEditorView::Stand EngineEditorView::stand() const {
  Stand out{.left = m_left, .top = m_top};
  const auto number = std::min(rowUnder(m_top - margin()), rows().rowCount - 1);
  // Without it the start of the text does: the caret is not in rows still to come, so it is shown in the middle anyway.
  if (const auto index = indexOf(number)) {
    out.position = rowAt(*index).position;
    out.line = rowAt(*index).line;
    out.into = m_top - margin() - textTop(number);
  }
  return out;
}

void EngineEditorView::standAgain(const Stand& at) {
  m_left = at.left;
  if (!m_wrap) {
    m_top = at.top;
    return;
  }
  m_wrap->goal.reset();
  m_wrap->place = {
      .position = at.position,
      .line = at.line,
      .into = at.into,
      .top = m_top,
      .edits = m_text.answeredEdits(),
      .rowCount = rows().rowCount,
  };
  m_wrap->seeks = true;
  standAtPlace();
}

void EngineEditorView::keepPlace(double before) {
  if (m_wrap && m_wrap->place.top == before) {
    m_wrap->place.top = m_top;
  }
}

bool EngineEditorView::linesChange() const {
  return m_wrap && laidOut() && wantsLayout() && m_text.laysOut() && !m_wrap->shown.sameLines(m_wrap->asked);
}

bool EngineEditorView::awaitsLayout() {
  if (!m_wrap) {
    return false;
  }
  auto& wrap = *m_wrap;
  const bool rowsCome = laidOut() && m_text.looking() && (wrap.seeks || wrap.goal || !known(rowsAt(m_shownTop)));
  if (m_text.closed() || !(rowsCome || linesChange())) {
    wrap.patience.stop();
    wrap.waitedEnough = false;
    return false;
  }
  if (!wrap.waitedEnough && !wrap.patience.active()) {
    wrap.patience.start(kPatience, [this] {
      m_wrap->waitedEnough = true;
      needFrame();
    });
  }
  return !wrap.waitedEnough;
}

bool EngineEditorView::wrapSettled() const {
  if (!m_wrap || m_text.closed()) {
    return true;
  }
  if (!wantsLayout()) {
    return !laidOut() && !m_text.looking();
  }
  const auto& wrap = *m_wrap;
  return !wrap.seeks
      && !wrap.goal
      && !m_text.laysOut()
      && !m_text.looking()
      && rows().layout == wrap.asked.layout.number
      && wrap.wanted(*this).layout == wrap.asked.layout;
}

std::vector<editing::LineRows::Gap> EngineEditorView::gaps() const {
  std::vector<editing::LineRows::Gap> out;
  if (!m_extras) {
    return out;
  }
  const auto high = [this](const Extras::Element& element) { return std::round(element.height * m_scale); };
  if (!laidOut()) {
    for (const auto& element : m_extras->elements) {
      if (element.line && element.place == EditorElement::Place::Below) {
        out.push_back({.line = *element.line, .height = high(element)});
      }
    }
    return out;
  }
  const auto& below = rows().below;
  const auto& listed = m_wrap->shown.listedFor;
  for (std::size_t i = 0; i < std::min(below.size(), listed.size()); ++i) {
    const auto element = std::ranges::find(m_extras->elements, listed[i], &Extras::Element::id);
    if (element != m_extras->elements.end()) {
      out.push_back({.line = below[i] - 1, .height = high(*element)});
    }
  }
  return out;
}

// Rows and the lines they are of.

bool EngineEditorView::lineHidden(std::uint32_t line) const {
  return laidOut() ? m_folds && m_folds->hides(line) : m_lineRows.hidden(line);
}

std::optional<std::uint32_t> EngineEditorView::lineFrom(std::uint32_t row) const {
  if (!laidOut()) {
    return row;
  }
  const auto index = indexOf(row);
  return index && !rowAt(*index).goneOn ? std::optional(rowAt(*index).line) : std::nullopt;
}

std::optional<std::uint32_t> EngineEditorView::lineTo(std::uint32_t row) const {
  if (!laidOut()) {
    return row;
  }
  const auto index = indexOf(row);
  return index && !rowAt(*index).goesOn ? std::optional(rowAt(*index).line) : std::nullopt;
}

std::optional<std::uint32_t> EngineEditorView::lastRowOf(std::uint32_t line) const {
  if (!laidOut()) {
    return m_lineRows.hidden(line) ? std::nullopt : std::optional(line);
  }
  const auto& known = rows().rows;
  const auto after = std::ranges::upper_bound(known, line, {}, &incant::Row::line);
  if (after == known.begin() || std::prev(after)->line != line || std::prev(after)->goesOn) {
    return std::nullopt;
  }
  return rows().firstRow + static_cast<std::uint32_t>(after - known.begin()) - 1;
}

std::uint32_t EngineEditorView::caretByte() const {
  if (!laidOut()) {
    return rows().caretColumn;
  }
  const auto index = caretIndex();
  return index ? rows().caretPosition - rowAt(*index).position : 0;
}

luciole::LinePlace EngineEditorView::topLine() const {
  if (m_wrap && m_wrap->goal) {
    return *m_wrap->goal;
  }
  const auto row = rowUnder(m_top - margin());
  if (!laidOut()) {
    return row;
  }
  const auto index = indexOf(row);
  luciole::LinePlace top = index ? rowAt(*index).line : m_wrap->place.line;
  if (index && rowAt(*index).goneOn) {
    top.position = rowAt(*index).position;
  }
  return top;
}

// The row that holds a share of a line is looked for by its position, which only the line's bytes tell.
void EngineEditorView::seekInside(std::uint32_t line, double part) {
  m_seeksInside = true;
  luciole::askLineSpan(
      m_text, line,
      [this, alive = std::weak_ptr<int>(m_alive), line, part,
       revision = m_text.revision()](std::optional<std::pair<std::uint32_t, std::uint32_t>> span) {
        // Not after a scroll meanwhile.
        if (alive.expired() || !std::exchange(m_seeksInside, false) || !span || revision != m_text.revision()) {
          return;
        }
        const auto [start, end] = *span;
        standAgain({
            .left = m_left,
            .top = m_top,
            .position = start + static_cast<std::uint32_t>(std::clamp(part, 0.0, 1.0) * (end - start)),
            .line = line,
        });
        m_dirty = true;
        markLayoutDirty();
        needFrame();
      }
  );
}

void EngineEditorView::scrollToLine(luciole::LinePlace to) {
  const auto line = to.line;
  m_seeksInside = false;
  if (!laidOut()) {
    scrollToDevice(m_left, line > 0 ? textTop(line) + margin() : 0);
  }
  if (!laidOut() && !wantsLayout()) {
    return;
  }
  m_wrap->goal = line;
  leaveCaret();
  needFrame();
  if (to.part > 0 && !lineHidden(line)) {
    seekInside(line, to.part);
  }
}

EngineEditorView::Around EngineEditorView::lineAround(std::size_t index) const {
  auto first = index;
  auto last = index;
  auto size = rowAt(index).text.size();
  const auto near = rows().rows.size();
  // Every pass but the last takes a row in, of at least one byte.
  for (bool grew = true; std::exchange(grew, false);) {
    if (rowAt(first).goneOn && first > 0 && size + rowAt(first - 1).text.size() <= kMostAround) {
      size += rowAt(--first).text.size();
      grew = true;
    }
    if (rowAt(last).goesOn && last + 1 < near && size + rowAt(last + 1).text.size() <= kMostAround) {
      size += rowAt(++last).text.size();
      grew = true;
    }
  }
  Around out{.position = rowAt(first).position, .text = {}};
  out.text.reserve(size);
  for (auto at = first; at <= last; ++at) {
    out.text += rowAt(at).text;
  }
  return out;
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> EngineEditorView::wholeLine(std::size_t index) const {
  if (!laidOut()) {
    const auto next = indexOf(numberOf(index) + 1);
    return std::pair(rowAt(index).position, next ? rowAt(*next).position : endOf(rowAt(index)));
  }
  const auto& known = rows().rows;
  auto first = index;
  while (known[first].goneOn && first > 0) {
    --first;
  }
  auto last = index;
  while (known[last].goesOn && last + 1 < known.size()) {
    ++last;
  }
  if (known[first].goneOn || known[last].goesOn) {
    return std::nullopt;
  }
  if (known[last].line + 1 == rows().lineCount) {
    return std::pair(known[first].position, endOf(known[last]));
  }
  // The next line may be hidden.
  const bool next = last + 1 < known.size() && known[last + 1].line == known[last].line + 1;
  return next ? std::optional(std::pair(known[first].position, known[last + 1].position)) : std::nullopt;
}
