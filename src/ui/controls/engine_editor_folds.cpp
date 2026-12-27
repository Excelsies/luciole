#include "ui/controls/engine_editor_folds.h"

#include "cursor-shape-v1-client-protocol.h"
#include "i18n/i18n.h"
#include "incant/line_places.h"
#include "ui/controls/engine_editor_extras.h"
#include "ui/controls/glyph_batch_node.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <string_view>
#include <utility>
#include <variant>

// Folding: which lines are hidden, and the rows below them.
namespace {
  namespace editing = luciole::editing;
  namespace incant = luciole::incant;
  namespace request = luciole::incant::request;

  constexpr std::string_view kOpenSign = "▾";
  constexpr std::string_view kClosedSign = "▸";
  constexpr std::string_view kHiddenSign = " ⋯ ";
  constexpr std::uint32_t kHiddenColumns = 3;
  constexpr double kSignCells = 1.5; // left of the text, that take a press on a sign

  incant::Token quiet(std::string_view text) {
    return {.start = 0, .end = static_cast<std::uint32_t>(text.size()), .kind = incant::TokenKind::Comment};
  }
} // namespace

std::vector<editing::LineRows::Range> EngineEditorView::Folds::hiddenLines() const {
  std::vector<editing::LineRows::Range> out;
  out.reserve(closed.size());
  for (const auto& fold : closed) {
    out.push_back({.first = fold.header + 1, .last = fold.last});
  }
  return out;
}

bool EngineEditorView::Folds::hides(std::uint32_t line) const {
  return std::ranges::any_of(closed, [line](const Closed& fold) { return fold.header < line && line <= fold.last; });
}

const EngineEditorView::Folds::Closed* EngineEditorView::Folds::closedAt(std::uint32_t line) const {
  const auto at = std::ranges::lower_bound(closed, line, {}, &Closed::header);
  return at != closed.end() && at->header == line ? &*at : nullptr;
}

const incant::Fold* EngineEditorView::Folds::knownAt(std::uint32_t line) const {
  const auto at = std::ranges::lower_bound(known, line, {}, &incant::Fold::firstLine);
  return at != known.end() && at->firstLine == line ? &*at : nullptr;
}

EngineEditorView::Folds::Hidden EngineEditorView::Folds::hiddenBy(std::size_t anchor) const {
  const auto& place = anchors.places()[anchor];
  return {.start = place.start, .end = place.toEnd ? UINT32_MAX : place.end}; // the end of the text is hidden as well
}

std::vector<EngineEditorView::Folds::Hidden> EngineEditorView::Folds::hidden() const {
  std::vector<Hidden> all;
  all.reserve(closed.size());
  const auto& held = anchors.anchors();
  for (std::size_t i = 0; i < held.size(); ++i) {
    if (held[i].joined) {
      all.push_back(hiddenBy(i));
    }
  }
  std::ranges::sort(all, {}, &Hidden::start);
  std::uint32_t end = 0;
  std::erase_if(all, [&](const Hidden& one) {
    const bool inside = end > 0 && one.end <= end;
    end = std::max(end, one.end);
    return inside;
  });
  return all;
}

EngineEditorView::Folds& EngineEditorView::folds() {
  if (!m_folds) {
    m_folds = std::make_unique<Folds>(m_text);
    m_folds->anchors.onMoved = [this] { foldsMoved(); };
    m_folds->anchors.onSettled = [this] {
      leaveHidden();
      calmer();
    };
  }
  return *m_folds;
}

bool EngineEditorView::foldsKnown() const { return m_folds && m_folds->revision == m_text.revision(); }

void EngineEditorView::withFolds(Turn turn, std::move_only_function<void(Turn turn)> action) {
  if (!turn.valid() || sayClosed()) {
    return;
  }
  auto& all = folds();
  if (foldsKnown() && m_text.settled()) {
    action(std::move(turn));
    return;
  }
  all.waiting.emplace_back([this, turn = std::move(turn), action = std::move(action)] mutable {
    withFolds(std::move(turn), std::move(action)); // asks again when the text has changed since
  });
  askFolds();
}

void EngineEditorView::askFolds() {
  if (std::exchange(folds().asking, true)) {
    return;
  }
  whenSettled([this] {
    const auto revision = m_text.revision();
    m_text.ask(request::folds(), [this, alive = std::weak_ptr<int>(m_alive), revision](incant::Reply reply) {
      if (alive.expired()) {
        return;
      }
      auto& all = *m_folds;
      all.asking = false;
      auto* found = std::get_if<incant::Folds>(&reply);
      all.known = found != nullptr ? std::move(found->folds) : std::vector<incant::Fold>();
      all.revision = revision;
      m_dirty = true;
      needFrame();
      for (auto& action : std::exchange(all.waiting, {})) {
        action();
      }
      calmer();
    });
  });
}

void EngineEditorView::closeFolds(std::vector<incant::Fold> wanted, bool movesCarets) {
  auto& all = folds();
  all.movesCarets = movesCarets;
  all.anchors.change([this, wanted = std::move(wanted), revision = m_text.revision()](auto& anchors) {
    if (revision != m_text.revision()) {
      return;
    }
    auto& all = *m_folds;
    auto count = all.closed.size();
    for (const auto& fold : wanted) {
      if (all.closedAt(fold.firstLine) != nullptr || fold.lastLine <= fold.firstLine || count >= Folds::kMostClosed) {
        continue;
      }
      ++count;
      const auto id = ++all.lastId;
      anchors.push_back({.id = id * 2, .first = fold.firstLine, .last = fold.firstLine});
      anchors.push_back({.id = (id * 2) + 1, .first = fold.firstLine + 1, .last = fold.lastLine, .joined = true});
    }
  });
}

template <typename Which> void EngineEditorView::openFolds(Which which) {
  std::vector<std::uint32_t> gone;
  for (const auto& fold : m_folds->closed) {
    if (which(fold)) {
      gone.push_back(fold.id);
    }
  }
  if (gone.empty()) {
    return;
  }
  std::ranges::sort(gone);
  std::erase_if(m_folds->closed, which);
  m_folds->anchors.change([gone = std::move(gone)](auto& anchors) {
    std::erase_if(anchors, [&](const auto& anchor) { return std::ranges::binary_search(gone, anchor.id / 2); });
  });
  hideLines();
}

void EngineEditorView::foldsMoved() {
  auto& all = *m_folds;
  auto anchors = all.anchors.anchors();
  std::ranges::sort(anchors, {}, &incant::LineAnchors::Anchor::id);
  all.closed.clear();
  bool broken = false;
  for (std::size_t i = 0; i < anchors.size(); ++i) {
    const auto& header = anchors[i];
    const bool whole = i + 1 < anchors.size() && anchors[i + 1].id == header.id + 1 && header.id % 2 == 0;
    if (whole) {
      ++i;
    }
    const auto& body = anchors[i];
    if (whole && body.first == header.first + 1 && !body.changed) {
      all.closed.push_back({.id = header.id / 2, .header = header.first, .last = body.last});
    } else {
      broken = true;
    }
  }
  std::ranges::sort(all.closed, {}, &Folds::Closed::header);
  hideLines();
  calmer();
  if (broken) {
    all.anchors.change([this](auto& held) {
      std::vector<std::uint32_t> whole;
      whole.reserve(m_folds->closed.size());
      std::ranges::transform(m_folds->closed, std::back_inserter(whole), &Folds::Closed::id);
      std::ranges::sort(whole);
      std::erase_if(held, [&](const auto& anchor) { return !std::ranges::binary_search(whole, anchor.id / 2); });
    });
  }
  leaveHidden();
}

void EngineEditorView::hideLines() {
  m_measured = 0; // the caret's row and the widest line are looked for again
  if (laidOut()) {
    m_dirty = true; // the engine leaves the lines out, in the next layout
    needFrame();
    return;
  }
  rearrange([this] { m_lineRows.setHidden(m_folds->hiddenLines()); });
}

void EngineEditorView::leaveHidden() {
  auto& all = *m_folds;
  if (!all.anchors.settled()) {
    return; // called again once the places are known
  }
  if (!m_text.settled()) {
    // The last answer to come may be a refusal, which moves nothing.
    if (!std::exchange(all.looksAgain, true)) {
      whenSettled([this] {
        m_folds->looksAgain = false;
        leaveHidden();
      });
    }
    return;
  }
  const bool moves = std::exchange(all.movesCarets, false);
  if (all.closed.empty()) {
    return;
  }
  const auto hidden = all.hidden();
  const auto holding = [&](std::uint32_t position) {
    const auto after = std::ranges::upper_bound(hidden, position, {}, &Folds::Hidden::start);
    const auto at = after == hidden.begin() ? hidden.end() : std::prev(after);
    return at != hidden.end() && at->holds(position) ? at : hidden.end();
  };
  std::vector<std::uint32_t> inside; // of the selections' ends
  std::vector<incant::Selection> wanted;
  std::optional<std::size_t> last;
  const auto caret = caretPosition();
  for (auto selection : rows().selections) {
    if (selection.head == caret) {
      last = wanted.size();
    }
    for (const auto position : {selection.anchor, selection.head}) {
      if (const auto at = holding(position); at != hidden.end()) {
        inside.push_back(position);
        selection = {.anchor = at->start, .head = at->start};
      }
    }
    wanted.push_back(selection);
  }
  if (inside.empty()) {
    return;
  }
  m_reveal = Reveal::Near;
  if (moves) {
    if (last) {
      std::swap(wanted[*last], wanted.back()); // the caret in view stays the one it was
    }
    send(request::select(wanted), false);
    return;
  }
  std::ranges::sort(inside);
  std::vector<std::uint32_t> ids;
  const auto& anchors = all.anchors.anchors();
  for (std::size_t i = 0; i < anchors.size(); ++i) {
    const auto range = all.hiddenBy(i);
    const auto next = std::ranges::upper_bound(inside, range.start);
    if (anchors[i].joined && next != inside.end() && range.holds(*next)) {
      ids.push_back(anchors[i].id / 2);
      if (m_find && m_find->opens) {
        m_find->opened.push_back(
            {.header = anchors[i].first - 1,
             .last = anchors[i].last,
             .hidden = {.start = range.start, .end = range.end}}
        );
      }
    }
  }
  std::ranges::sort(ids);
  openFolds([&](const Folds::Closed& fold) { return std::ranges::binary_search(ids, fold.id); });
}

void EngineEditorView::moveShown(const Turn& turn, incant::Request request) {
  if (turn.valid() && !m_text.closed()) {
    m_nextReveal = Reveal::Center;
  }
  act(turn, std::move(request), false);
}

void EngineEditorView::foldsHeard(Cause cause) {
  if (!m_folds) {
    return;
  }
  if (!foldsKnown()) {
    m_folds->known = {}; // asked for again when they are wanted
  }
  if (cause == Cause::Edit || m_folds->wantedOf != m_text.revision()) {
    m_folds->wanted.clear();
    dropFarRows(); // they are those from before
  }
  m_folds->anchors.heard();
  if (cause != Cause::Look) {
    leaveHidden();
  }
}

// What the commands and the pointer do.

void EngineEditorView::toggleFold(const Turn& turn, std::uint32_t line) {
  if (folds().closedAt(line) != nullptr) {
    openFolds([line](const Folds::Closed& fold) { return fold.header == line; });
  } else if (const auto* const fold = m_folds->knownAt(line)) {
    closeFolds({*fold}, true);
  }
  whenCalm(turn, [](const Turn& /*turn*/) {}); // the carets have left the hidden lines before anything else is done
}

void EngineEditorView::foldAtCaret(const Turn& turn) {
  withFolds(turn, [this](const Turn& turn) {
    const auto line = rows().caretLine;
    // The innermost one around the caret that is open: the last that starts at or before it and reaches it.
    const auto& known = m_folds->known;
    auto at = std::ranges::upper_bound(known, line, {}, &incant::Fold::firstLine);
    while (at != known.begin()) {
      --at;
      if (at->lastLine >= line && m_folds->closedAt(at->firstLine) == nullptr) {
        toggleFold(turn, at->firstLine);
        m_reveal = Reveal::Near;
        return;
      }
    }
    say(i18n::tr("editing.fold.none"));
  });
}

void EngineEditorView::unfoldAtCaret(const Turn& turn) {
  const auto line = rows().caretLine;
  if (m_folds && m_folds->closedAt(line) != nullptr) {
    toggleFold(turn, line);
  } else {
    say(i18n::tr("editing.fold.none-hidden"));
  }
}

void EngineEditorView::foldEvery(const Turn& turn) {
  withFolds(turn, [this](const Turn& turn) {
    if (m_folds->known.empty()) {
      say(i18n::tr("editing.fold.none"));
    }
    closeFolds(m_folds->known, true);
    m_reveal = Reveal::Near;
    whenCalm(turn, [](const Turn& /*turn*/) {});
  });
}

void EngineEditorView::unfoldEvery(const Turn& turn) {
  if (m_folds) {
    openFolds([](const Folds::Closed&) { return true; });
    m_reveal = Reveal::Near;
    whenCalm(turn, [](const Turn& /*turn*/) {});
  }
}

std::optional<std::uint32_t> EngineEditorView::foldSignAt(float x, float y) const {
  const auto number = rowAtHeight(y);
  const double top = rowTop(number);
  const double left = x * m_scale;
  if (!m_folds || y * m_scale < top || y * m_scale >= top + cellHeight()) {
    return std::nullopt;
  }
  if (left < gutter()) {
    const auto line = lineFrom(number);
    const bool sign =
        line && (m_folds->closedAt(*line) != nullptr || (foldsKnown() && m_folds->knownAt(*line) != nullptr));
    return sign && overSigns((left - gutter()) / std::max(1, cellWidth())) ? line : std::nullopt;
  }
  const auto line = lineTo(number);
  const auto index = line && m_folds->closedAt(*line) != nullptr ? indexOf(number) : std::nullopt;
  if (!index || m_measured != m_text.heard()) {
    return std::nullopt;
  }
  const double past = columnAt(x) - cellsAt(*index).columns();
  return past >= 0 && past < kHiddenColumns ? line : std::nullopt;
}

bool EngineEditorView::overSigns(double column) { return column < 0 && column >= -kSignCells; }

bool EngineEditorView::pressFold(
    const Turn& turn, const Place& place, std::move_only_function<void(Turn turn)> otherwise
) {
  const bool beside = place->starts && overSigns(place->inside);
  const bool behind = place->closed && place->inside >= 0 && place->past >= 0 && place->past < kHiddenColumns;
  if (!m_folds || !place->level || (!beside && !behind)) {
    return false;
  }
  if (beside && !foldsKnown()) {
    withFolds(turn, [this, place, otherwise = std::move(otherwise)](Turn turn) mutable {
      if (!pressFold(turn, place, {})) {
        otherwise(std::move(turn));
      }
    });
    return true;
  }
  const auto row = place->line ? rowWith(*place->line) : std::nullopt;
  const auto line = row ? std::optional(rowAt(*row).line) : std::nullopt;
  if (line && (m_folds->closedAt(*line) != nullptr || (beside && m_folds->knownAt(*line) != nullptr))) {
    toggleFold(turn, *line);
    return true;
  }
  return false;
}

void EngineEditorView::hoverFolds() {
  const bool over = m_pointer && m_pointer->first * m_scale < gutter() && m_places == nullptr;
  if (!over && !m_folds) {
    return;
  }
  auto& all = folds();
  if (std::exchange(all.hover, over) != over) {
    m_dirty = true;
    needFrame();
  }
  if (over && !foldsKnown()) {
    askFolds();
  }
  const bool onSign = m_pointer && foldSignAt(m_pointer->first, m_pointer->second);
  if (std::exchange(all.onSign, onSign) != onSign) {
    m_area->setCursorShape(onSign ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
  }
}

// What shows them.

void EngineEditorView::addFoldSigns(RowRange range) {
  if (!m_folds) {
    return;
  }
  const bool open = m_folds->hover && foldsKnown();
  for (auto number = range.first; number < range.last; number = nextShown(number)) {
    const auto line = lineFrom(number);
    const bool closed = line && m_folds->closedAt(*line) != nullptr;
    if (!closed && (!open || !line || m_folds->knownAt(*line) == nullptr)) {
      continue;
    }
    const auto sign = closed ? kClosedSign : kOpenSign;
    const editing::RowCells cells(sign);
    m_painter.addRow(
        *m_gutterBatch, {.text = sign, .cells = cells, .tokens = std::array{quiet(sign)}}, gutter() - cellWidth(),
        rowTop(number), gutter()
    );
  }
}

void EngineEditorView::addHiddenSigns(RowRange range) {
  if (!m_folds || m_folds->closed.empty()) {
    return;
  }
  const editing::RowCells cells(kHiddenSign);
  for (auto number = range.first; number < range.last; number = nextShown(number)) {
    const auto line = lineTo(number);
    const auto index = line && m_folds->closedAt(*line) != nullptr ? indexOf(number) : std::nullopt;
    if (index) {
      const double x = originOf(*index) + (static_cast<double>(shownRow(*index).cells.columns()) * cellWidth());
      // It stands on a selection that goes on past the line.
      auto selected = selectedColumns(*index);
      std::erase_if(selected, [](const auto& one) { return one.to != luciole::RowPainter::kRowEnd; });
      for (auto& one : selected) {
        one.from = 0;
      }
      m_painter.addRow(
          *m_textBatch,
          {.text = kHiddenSign, .cells = cells, .tokens = std::array{quiet(kHiddenSign)}, .selected = selected}, x,
          rowTop(number), m_viewportWidth * m_scale
      );
    }
  }
}

// Rows below hidden lines.

std::uint32_t EngineEditorView::nextShown(std::uint32_t row) const {
  return m_lineRows.hidesAny() ? m_lineRows.step(row, 1) : row + 1;
}

const incant::Row& EngineEditorView::rowAt(std::size_t index) const {
  const auto& near = rows().rows;
  return index < near.size() ? near[index] : m_folds->rows[index - near.size()];
}

const editing::RowCells& EngineEditorView::cellsAt(std::size_t index) const {
  const auto near = rows().rows.size();
  return index < near ? m_cells[index] : m_folds->cells[index - near];
}

std::uint32_t EngineEditorView::numberOf(std::size_t index) const {
  const auto near = rows().rows.size();
  return index < near ? rows().firstRow + static_cast<std::uint32_t>(index) : m_folds->lines[index - near];
}

std::size_t EngineEditorView::indexNear(std::uint32_t row) const {
  const auto& near = rows();
  if (m_folds && !m_folds->lines.empty() && row >= m_folds->lines.front()) {
    const auto after = std::ranges::upper_bound(m_folds->lines, row);
    return near.rows.size() + static_cast<std::size_t>(after - m_folds->lines.begin()) - 1;
  }
  const auto last = near.firstRow + static_cast<std::uint32_t>(near.rows.size()) - 1;
  return std::clamp(row, near.firstRow, last) - near.firstRow;
}

std::optional<std::size_t> EngineEditorView::indexHolding(std::uint32_t position) const {
  const auto& near = rows().rows;
  const bool far = m_folds && !m_folds->rows.empty() && position >= m_folds->rows.front().position;
  const auto& held = far ? m_folds->rows : near;
  const auto after = std::ranges::upper_bound(held, position, {}, &incant::Row::position);
  if (after == held.begin()) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(after - held.begin()) - 1 + (far ? near.size() : 0);
}

void EngineEditorView::dropFarRows() {
  auto& all = *m_folds;
  ++all.question;
  all.owed = false;
  all.lines = {};
  all.rows = {};
  all.cells = {};
  all.marks = {};
}

void EngineEditorView::measureFarRows() {
  m_folds->cells.clear();
  m_folds->cells.reserve(m_folds->rows.size());
  for (const auto& row : m_folds->rows) {
    m_folds->cells.emplace_back(row.text, m_tab);
    m_widest = std::max(m_widest, m_folds->cells.back().columns() + (row.cut ? 1 : 0));
  }
}

void EngineEditorView::askFarRows(std::vector<request::LineRange> wanted) {
  auto& all = *m_folds;
  if (wanted == all.wanted) {
    return;
  }
  all.wanted = std::move(wanted);
  if (all.wanted.empty()) {
    dropFarRows();
    return;
  }
  all.wantedOf = m_text.revision();
  all.owed = true;
  m_text.ask(
      request::read(all.wanted),
      [this, alive = std::weak_ptr<int>(m_alive), question = ++all.question](incant::Reply reply) {
        if (alive.expired() || question != m_folds->question) {
          return;
        }
        dropFarRows();
        auto* const given = std::get_if<incant::Lines>(&reply);
        if (given == nullptr) {
          return;
        }
        auto& all = *m_folds;
        for (auto& part : given->parts) {
          for (auto& row : part.rows) {
            if (!all.lines.empty() && row.line <= all.lines.back()) {
              continue; // a part past the end gives the last line again
            }
            all.lines.push_back(row.line);
            all.rows.push_back(std::move(row));
          }
          all.marks.insert(all.marks.end(), part.marks.begin(), part.marks.end());
        }
        measureFarRows();
        seekBracket();
        m_dirty = true;
        needFrame();
      }
  );
}

void EngineEditorView::askShownRows(RowRange range) {
  const auto count = rows().lineCount;
  const auto first = m_lineRows.step(range.first, -std::int64_t{kLinesBeside});
  const auto end = std::min(m_lineRows.step(range.last - 1, kLinesBeside), count - 1) + 1;
  // Asked again once only a few of the lines beside those in view are left.
  constexpr std::int64_t kSpare = kLinesBeside / 4;
  const auto wanted = [&](std::uint32_t line) {
    const auto& far = m_folds->wanted;
    return (line >= m_asked.first && line < m_asked.last) || std::ranges::any_of(far, [&](const auto& r) {
             return line >= r.firstLine && line - r.firstLine < r.lineCount;
           });
  };
  bool all = m_asked.last > 0;
  const auto last = std::min(m_lineRows.step(range.last - 1, kSpare), count - 1);
  for (auto line = m_lineRows.step(range.first, -kSpare); all && line <= last; line = nextShown(line)) {
    all = wanted(line) || m_lineRows.hidden(line);
  }
  if (all) {
    return;
  }
  const RowRange window{.first = first, .last = std::min(end, first + Folds::kMostTogether)};
  if (window.first != m_asked.first || window.last != m_asked.last) {
    m_asked = window;
    m_text.look(window.first, window.last - window.first);
  }
  std::vector<request::LineRange> far;
  std::uint32_t total = 0;
  auto line = m_lineRows.hidden(window.last) ? nextShown(window.last) : window.last;
  for (; line < end && total < incant::kReadLimit; line = nextShown(line), ++total) {
    if (!far.empty() && far.back().firstLine + far.back().lineCount == line) {
      ++far.back().lineCount;
    } else {
      far.push_back({.firstLine = line, .lineCount = 1});
    }
  }
  askFarRows(std::move(far));
}

bool EngineEditorView::awaitsFarRows() {
  if (!m_folds) {
    return false;
  }
  auto& all = *m_folds;
  if (!all.owed || m_text.closed() || known(rowsAt(m_shownTop))) {
    all.patience.stop();
    all.waitedEnough = false;
    return false;
  }
  if (!all.waitedEnough && !all.patience.active()) {
    all.patience.start(kPatience, [this] {
      m_folds->waitedEnough = true;
      needFrame();
    });
  }
  return !all.waitedEnough;
}
