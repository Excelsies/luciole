#include "ui/controls/diff_view.h"

#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "ui/controls/box.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/controls/page_text.h"
#include "ui/controls/scrollbar.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
  namespace editing = luciole::editing;
  namespace incant = luciole::incant;
  using News = luciole::DiffTexts::News;
  using RowKind = editing::DiffRowKind;

  constexpr double kCodeScale = 0.95;                  // code is a little smaller than prose, as in the preview
  constexpr double kMargin = luciole::kPageTextMargin; // above and below the rows
  constexpr std::uint32_t kLeastDigits = 2;
  constexpr int kLeastSideCells = 20;     // of text in each of two panes
  constexpr int kLeastNumberedCells = 40; // of text beside two columns of numbers
  constexpr std::uint32_t kAskStep = 8;   // rows asked for begin and end at multiples, so not every scroll asks
  constexpr std::uint32_t kMostRows = 900;
  constexpr double kBarExtent = 1e6; // the bars count in floats, so a longer content is told to them made smaller
} // namespace

DiffView::DiffView(incant::Document& older, incant::Document& newer, TextClipboard& clipboard)
    : m_clipboard(clipboard), m_texts(older, newer, [this](News news) { heard(news); }) {
  setClipChildren(true);
  m_background = static_cast<Box*>(addChild(std::make_unique<Box>()));
  m_background->setFill(colorSpecFromRole(ColorRole::SurfaceContainerLow));
  // Under the panes, whose characters may reach into it.
  m_foldBatch = static_cast<GlyphBatchNode*>(addChild(std::make_unique<GlyphBatchNode>()));
  m_foldBatch->setHitTestVisible(false);
  for (auto& pane : m_panes) {
    pane.layer = addChild(std::make_unique<Node>());
    pane.layer->setClipChildren(true);
    pane.layer->setHitTestVisible(false);
    pane.text = static_cast<GlyphBatchNode*>(pane.layer->addChild(std::make_unique<GlyphBatchNode>()));
    pane.gutter = static_cast<GlyphBatchNode*>(addChild(std::make_unique<GlyphBatchNode>()));
    pane.gutter->setHitTestVisible(false);
  }
  m_divider = static_cast<Box*>(addChild(std::make_unique<Box>()));
  m_divider->setFill(colorSpecFromRole(ColorRole::OutlineVariant));
  m_divider->setHitTestVisible(false);
  m_area = static_cast<InputArea*>(addChild(std::make_unique<InputArea>()));
  wirePointer();
  m_verticalBar = static_cast<Scrollbar*>(addChild(std::make_unique<Scrollbar>()));
  m_verticalBar->setOnScrollChanged([this](float offset) {
    const double content = overflow().second + (m_viewportHeight * m_scale);
    scrollToDevice(m_left, offset * std::max(1.0, content / m_scale / kBarExtent) * m_scale);
  });
  m_horizontalBar = static_cast<Scrollbar*>(addChild(std::make_unique<Scrollbar>()));
  m_horizontalBar->setOrientation(ScrollOrientation::Horizontal);
  m_horizontalBar->setOnScrollChanged([this](float offset) { scrollToDevice(offset * m_scale, m_top); });
  readPalette();
  m_paletteConn = paletteChanged().connect([this] {
    readPalette();
    m_dirty = true;
    needFrame();
  });
  m_texts.compare(m_ignoreBlanks);
}

DiffView::~DiffView() { m_patience.stop(); }

void DiffView::heard(News news) {
  if (news == News::Changes) {
    compared();
  } else if (news == News::Failure) {
    m_failure = m_texts.failure();
    m_next.reset();
    if (hooks.compared) {
      hooks.compared();
    }
  } else {
    m_dirty = true;
  }
  needFrame();
}

void DiffView::compared() {
  auto place = std::exchange(m_kept, std::nullopt);
  if (place && place->side == Side::Newer && m_texts.keptLine()) {
    place->line = *m_texts.keptLine();
  }
  m_selection.reset();
  m_pivot.reset();
  m_granularity = Granularity::None;
  m_goneTo.reset();
  m_widest = 0;
  if (!m_layout.setTexts(m_texts.lines(Side::Older), m_texts.lines(Side::Newer), m_texts.takeChanges())) {
    m_failure = "changes that do not fit the texts";
  }
  DiffSummary summary{.changes = m_layout.changes().size(), .onlyLineBreaks = !m_layout.changes().empty()};
  for (const auto& change : m_layout.changes()) {
    summary.added += change.newerCount;
    summary.removed += change.olderCount;
    summary.onlyLineBreaks = summary.onlyLineBreaks && change.kind == editing::DiffChangeKind::LineBreaks;
  }
  if (const bool newer = m_texts.startsWithMark(Side::Newer); newer != m_texts.startsWithMark(Side::Older)) {
    summary.startMark = newer ? DiffStartMark::Added : DiffStartMark::Removed;
  }
  m_summary = summary;
  keepReading(place);
  m_moved = true;
  markLayoutDirty();
  if (auto next = std::exchange(m_next, std::nullopt)) {
    replaceNewer(std::move(*next));
  }
  if (hooks.compared) {
    hooks.compared();
  }
}

void DiffView::replaceNewer(std::string text) {
  if (m_texts.comparing()) {
    m_next = std::move(text); // the places known are of a text that is going already
    return;
  }
  m_kept = reading(Side::Newer);
  std::optional<std::uint32_t> keep;
  if (m_kept) {
    if (const auto* line = m_texts.line(Side::Newer, m_kept->line)) {
      keep = line->row.position;
    }
  } else {
    m_kept = reading(); // only lines of the older text show, which stay
  }
  m_texts.replaceNewer(std::move(text), keep);
}

void DiffView::setIgnoreBlanks(bool ignore) {
  if (ignore == m_ignoreBlanks) {
    return;
  }
  m_ignoreBlanks = ignore;
  if (!m_texts.comparing()) {
    m_kept = reading();
  }
  m_texts.compare(ignore);
}

void DiffView::setSideBySide(bool wanted) {
  if (wanted != m_wantsSideBySide) {
    m_wantsSideBySide = wanted;
    applyLayoutChoice();
    needFrame();
  }
}

bool DiffView::sideBySideFits() const {
  const auto half = std::floor(m_viewportWidth * m_scale / 2);
  return cellWidth() == 0 || half >= (static_cast<int>(digits()) + 4 + kLeastSideCells) * cellWidth();
}

void DiffView::applyLayoutChoice() {
  const bool sideBySide = m_wantsSideBySide && sideBySideFits();
  if (sideBySide == m_layout.sideBySide()) {
    return;
  }
  const auto place = reading();
  m_selection.reset(); // it runs through both texts below each other, and through one side by side
  m_granularity = Granularity::None;
  m_layout.setSideBySide(sideBySide);
  keepReading(place);
  m_moved = true;
  markLayoutDirty();
}

std::optional<DiffView::Reading> DiffView::reading(std::optional<Side> side) const {
  const auto rows = rowsAt(m_top);
  for (auto at = rows.first; at < rows.last; ++at) {
    const auto row = m_layout.row(at);
    const auto of = side.value_or(row.newer ? Side::Newer : Side::Older);
    const auto line = row.line(of);
    if (line && (!side || (row.kind != RowKind::Fold && m_texts.line(of, *line) != nullptr))) {
      return Reading{.side = of, .line = *line, .above = m_top - m_layout.top(at, cellHeight())};
    }
  }
  return std::nullopt;
}

void DiffView::keepReading(const std::optional<Reading>& place) {
  if (!place || cellHeight() == 0) {
    return;
  }
  const auto count = m_layout.lines(place->side);
  if (const auto row = count > 0 ? m_layout.rowOf(place->side, std::min(place->line, count - 1)) : std::nullopt) {
    m_top = std::max(0.0, m_layout.top(*row, cellHeight()) + place->above);
  }
}

void DiffView::releaseGraphics() {
  m_painter.release();
  for (auto& pane : m_panes) {
    pane.text->clear();
    pane.gutter->clear();
  }
  m_foldBatch->clear();
  m_drawn = false;
}

void DiffView::setTextSize(float size) {
  const float clamped = std::isnan(size) ? kDefaultTextSize : std::clamp(size, kMinTextSize, kMaxTextSize);
  if (clamped != m_textSize) {
    m_textSize = clamped;
    m_dirty = true;
    markLayoutDirty();
    needFrame();
  }
}

void DiffView::setShown(bool shown) {
  if (shown == visible()) {
    return;
  }
  setVisible(shown);
  m_dirty = true;
  if (!shown) {
    m_patience.stop();
    m_granularity = Granularity::None;
    releaseGraphics();
    return;
  }
  needFrame();
}

void DiffView::update() { refresh(); }

void DiffView::needFrame() {
  if (hooks.frameNeeded && visible()) {
    hooks.frameNeeded();
  }
}

int DiffView::margin() const { return static_cast<int>(std::lround(kMargin * m_scale)); }

std::uint32_t DiffView::digits() const {
  std::uint32_t count = 1;
  // At most ten passes: a line count has no more digits.
  for (auto left = std::max(m_layout.lines(Side::Older), m_layout.lines(Side::Newer)); left >= 10; left /= 10) {
    ++count;
  }
  return std::max(count, kLeastDigits);
}

int DiffView::paneWidth() const {
  const auto width = static_cast<int>(std::floor(m_viewportWidth * m_scale));
  return m_layout.sideBySide() ? width / 2 : width;
}

int DiffView::paneLeft(std::size_t pane) const { return pane == 0 ? 0 : paneWidth(); }

bool DiffView::twoNumbers() const {
  return !m_layout.sideBySide()
      && paneWidth() >= (static_cast<int>(2 * digits()) + 5 + kLeastNumberedCells) * cellWidth();
}

int DiffView::gutter() const {
  // A blank, the number, a blank, the sign and a blank, with one more number and a blank for the other text.
  const auto cells = digits() + 4 + (twoNumbers() ? digits() + 1 : 0);
  return static_cast<int>(cells) * cellWidth();
}

std::pair<double, double> DiffView::overflow() const {
  if (cellHeight() == 0) {
    return {0, 0};
  }
  const double bar = Style::scrollbarWidth * m_scale;
  const double pastX = (static_cast<double>(m_widest + 1) * cellWidth()) - textWidth();
  const double pastY = (2.0 * margin()) + m_layout.total(cellHeight()) - (m_viewportHeight * m_scale);
  bool across = pastX > 0;
  const bool down = pastY + (across ? bar : 0) > 0;
  across = pastX + (down ? bar : 0) > 0;
  return {across ? pastX + (down ? bar : 0) : 0, down ? pastY + (across ? bar : 0) : 0};
}

DiffView::RowRange DiffView::rowsAt(double top) const {
  if (m_layout.rows() == 0 || cellHeight() == 0) {
    return {};
  }
  const double from = top - margin();
  return {
      .first = m_layout.rowAt(from, cellHeight()),
      .last = m_layout.rowAt(from + (m_viewportHeight * m_scale) - 1, cellHeight()) + 1,
  };
}

bool DiffView::known(RowRange rows) const {
  for (auto at = rows.first; at < rows.last; ++at) {
    const auto row = m_layout.row(at);
    if (row.kind == RowKind::Fold) {
      continue;
    }
    for (const auto side : {Side::Older, Side::Newer}) {
      const auto line = row.line(side);
      const bool drawn = line && (m_layout.sideBySide() || side == shownSide(row));
      if (drawn && m_texts.line(side, *line) == nullptr) {
        return false;
      }
    }
  }
  return true;
}

void DiffView::scrollTo(double x, double y) { scrollToDevice(x * m_scale, y * m_scale); }

void DiffView::scrollToDevice(double left, double top) {
  const auto most = overflow();
  left = std::isnan(left) ? 0 : std::clamp(std::round(left), 0.0, most.first);
  top = std::isnan(top) ? 0 : std::clamp(std::round(top), 0.0, most.second);
  if (left == m_left && top == m_top) {
    return;
  }
  m_left = left;
  m_top = top;
  markLayoutDirty();
  needFrame();
}

void DiffView::ensureFont() {
  const auto place = reading();
  const double before = cellHeight();
  if (!m_painter.setFont(*m_textures, m_textSize * kCodeScale, m_scale)) {
    return;
  }
  m_dirty = true;
  if (before > 0 && before != cellHeight() && place) {
    keepReading(Reading{.side = place->side, .line = place->line, .above = place->above / before * cellHeight()});
  }
}

void DiffView::ask() {
  if (m_layout.rows() == 0) {
    return;
  }
  const auto rows = rowsAt(m_top);
  const auto first = (rows.first - std::min(rows.first, kRowsBeside)) / kAskStep * kAskStep;
  const auto wanted = (rows.last + kRowsBeside + kAskStep - 1) / kAskStep * kAskStep;
  const auto last = std::min({wanted, m_layout.rows(), first + kMostRows});
  Texts::Wanted want;
  const auto add = [](std::vector<incant::request::LineRange>& ranges, std::uint32_t line, std::uint32_t count) {
    // One line more tells how the last one ends.
    if (!ranges.empty() && ranges.back().firstLine + ranges.back().lineCount >= line) {
      ranges.back().lineCount = line + count + 1 - ranges.back().firstLine;
    } else {
      ranges.push_back({.firstLine = line, .lineCount = count + 1});
    }
  };
  for (auto at = first; at < last;) {
    const auto row = m_layout.row(at);
    const auto end = std::min(m_layout.runEnd(at), last);
    if (row.kind != RowKind::Fold) {
      if (row.older && (m_layout.sideBySide() || shownSide(row) == Side::Older)) {
        add(want.older, *row.older, end - at);
      }
      if (row.newer) {
        add(want.newer, *row.newer, end - at);
      }
    }
    if (row.change && (want.words.empty() || want.words.back() != *row.change)) {
      want.words.push_back(*row.change);
    }
    at = end;
  }
  m_texts.want(std::move(want), m_layout.changes());
}

bool DiffView::follow() {
  if (!m_moved && m_shownLeft == m_left && m_shownTop == m_top) {
    m_patience.stop();
    m_waitedEnough = false;
    return true;
  }
  if (m_drawn && !m_waitedEnough && m_failure.empty() && !known(rowsAt(m_top))) {
    if (!m_patience.active()) {
      m_patience.start(kPatience, [this] {
        m_waitedEnough = true;
        needFrame();
      });
    }
    return false;
  }
  m_patience.stop();
  m_waitedEnough = false;
  m_moved = false;
  m_shownLeft = m_left;
  m_shownTop = m_top;
  m_dirty = true;
  markLayoutDirty();
  return true;
}

void DiffView::refresh() {
  if (!visible() || m_textures == nullptr || m_viewportWidth <= 0 || m_viewportHeight <= 0) {
    return;
  }
  ensureFont();
  applyLayoutChoice();
  const auto most = overflow();
  m_left = std::clamp(m_left, 0.0, most.first);
  m_top = std::clamp(m_top, 0.0, most.second);
  ask();
  if (follow() && (m_dirty || m_painter.missing() || !m_painter.whole())) {
    buildMeshes();
    markLayoutDirty(); // the bars follow the text
  }
  noteChangeInView();
}

bool DiffView::changeShows(std::size_t change) const {
  const auto rows = rowsAt(m_top);
  const auto [first, last] = m_layout.rowsOf(change);
  return first < rows.last && last > rows.first;
}

void DiffView::noteChangeInView() {
  std::optional<std::size_t> now;
  if (m_goneTo && changeShows(*m_goneTo)) {
    now = m_goneTo;
  } else {
    if (m_goneTo) {
      m_goneTo.reset();
      m_dirty = true; // its mark goes with the next rows drawn
    }
    const auto next = m_layout.changeFrom(rowsAt(m_top).first);
    if (next < m_layout.changes().size() && changeShows(next)) {
      now = next;
    }
  }
  if (now != m_inView) {
    m_inView = now;
    if (hooks.changeInView) {
      hooks.changeInView(now);
    }
  }
}

bool DiffView::stepChange(bool forward) {
  const auto count = m_layout.changes().size();
  std::size_t to = 0;
  if (m_goneTo && changeShows(*m_goneTo)) {
    if (!forward && *m_goneTo == 0) {
      return false;
    }
    to = forward ? *m_goneTo + 1 : *m_goneTo - 1;
  } else {
    // The first change that begins in the view or below it, and before it the last one that begins above.
    const auto top = rowsAt(m_top).first;
    to = m_layout.changeFrom(top);
    if (to < count && m_layout.rowsOf(to).first < top) {
      ++to;
    }
    if (!forward && to == 0) {
      return false;
    }
    to -= forward ? 0 : 1;
  }
  if (to >= count) {
    return false;
  }
  m_goneTo = to;
  m_dirty = true;
  const auto& change = m_layout.changes()[to];
  const auto side =
      change.newerCount > 0 && (m_layout.sideBySide() || change.olderCount == 0) ? Side::Newer : Side::Older;
  const auto [first, last] = m_layout.rowsOf(to);
  const double below = m_layout.top(last, cellHeight()) + (2.0 * margin()) - (m_viewportHeight * m_scale);
  if (m_layout.top(first, cellHeight()) < m_top || below > m_top) {
    reveal(side, change.first(side));
  }
  needFrame();
  return true;
}

void DiffView::reveal(Side side, std::uint32_t line) {
  m_layout.openTo(side, line);
  const auto row = m_layout.rowOf(side, line);
  if (!row) {
    return;
  }
  m_moved = true;
  // With the lines before it that tell where it is.
  const auto above = *row - std::min(*row, Layout::kContext);
  scrollToDevice(m_left, m_layout.top(above, cellHeight()) + (above > 0 ? margin() : 0));
  needFrame();
}

void DiffView::openFold(std::uint32_t row, Layout::Open how) {
  const auto place = reading();
  if (m_layout.open(row, how)) {
    keepReading(place);
    m_moved = true;
    markLayoutDirty();
    needFrame();
  }
}

bool DiffView::settled() const {
  return !visible()
      || !m_failure.empty()
      || (!m_dirty
          && !m_moved
          && m_summary
          && !m_painter.missing()
          && m_texts.complete()
          && m_shownTop == m_top
          && m_shownLeft == m_left
          && known(rowsAt(m_top)));
}

std::size_t DiffView::quads() const {
  std::size_t count = m_foldBatch->quads();
  for (const auto& pane : m_panes) {
    count += pane.text->quads() + pane.gutter->quads();
  }
  return count;
}

LayoutRect DiffView::rowRect(std::uint32_t row) const {
  return {
      .x = 0,
      .y = static_cast<float>(rowTop(row) / m_scale),
      .width = m_viewportWidth,
      .height = static_cast<float>(cellHeight() / m_scale),
  };
}

std::optional<LayoutRect> DiffView::cellRect(Side side, std::uint32_t line, std::uint32_t byte) const {
  const auto row = m_layout.rowOf(side, line);
  const auto* known = m_texts.line(side, line);
  if (!row || known == nullptr || m_layout.row(*row).kind == RowKind::Fold) {
    return std::nullopt;
  }
  const auto pane = m_layout.sideBySide() && side == Side::Newer ? std::size_t{1} : std::size_t{0};
  const double x =
      paneLeft(pane) + gutter() - m_shownLeft + (static_cast<double>(known->cells.columnAt(byte)) * cellWidth());
  return LayoutRect{
      .x = static_cast<float>(x / m_scale),
      .y = static_cast<float>(rowTop(*row) / m_scale),
      .width = static_cast<float>(cellWidth() / m_scale),
      .height = static_cast<float>(cellHeight() / m_scale),
  };
}

void DiffView::doLayout(Renderer& renderer) {
  if (!visible()) {
    return;
  }
  m_textures = &renderer.textureManager();
  const float scale = renderer.renderScale();
  const double pixelScale = std::isfinite(scale) && scale > 0 ? scale : 1.0;
  if (width() != m_viewportWidth || height() != m_viewportHeight || pixelScale != m_scale) {
    m_viewportWidth = width();
    m_viewportHeight = height();
    m_scale = pixelScale;
    m_moved = true;
    m_dirty = true;
    refresh();
    needFrame();
  }
  const auto logical = [this](int device) { return static_cast<float>(device / m_scale); };
  const bool sideBySide = m_layout.sideBySide();
  m_background->setFrameSize(m_viewportWidth, m_viewportHeight);
  for (std::size_t i = 0; i < m_panes.size(); ++i) {
    auto& pane = m_panes.at(i);
    const bool shown = i == 0 || sideBySide;
    pane.layer->setVisible(shown);
    pane.gutter->setVisible(shown);
    pane.gutter->setPosition(logical(paneLeft(i)), 0);
    pane.gutter->setFrameSize(logical(gutter()), m_viewportHeight);
    pane.layer->setPosition(logical(paneLeft(i) + gutter()), 0);
    pane.layer->setFrameSize(std::max(0.0F, logical(textWidth())), m_viewportHeight);
    pane.text->setFrameSize(pane.layer->width(), m_viewportHeight);
  }
  m_divider->setVisible(sideBySide);
  m_divider->setPosition(logical(paneWidth()), 0);
  m_divider->setFrameSize(Style::borderWidth, m_viewportHeight);
  m_foldBatch->setFrameSize(m_viewportWidth, m_viewportHeight);
  m_area->setFrameSize(m_viewportWidth, m_viewportHeight);
  layoutBars(renderer);
}

void DiffView::layoutBars(Renderer& renderer) {
  const float thickness = Style::scrollbarWidth;
  const auto past = overflow();
  const bool vertical = past.second > 0;
  const bool horizontal = past.first > 0;
  m_verticalBar->setVisible(vertical);
  m_horizontalBar->setVisible(horizontal);
  if (vertical) {
    const double content = (past.second / m_scale) + m_viewportHeight;
    const double shrink = std::max(1.0, content / kBarExtent);
    m_verticalBar->update(
        static_cast<float>(m_viewportHeight / shrink), static_cast<float>(content / shrink),
        static_cast<float>(m_top / m_scale / shrink)
    );
    m_verticalBar->arrange(
        renderer, {m_viewportWidth - thickness, 0, thickness, m_viewportHeight - (horizontal ? thickness : 0.0F)}
    );
  }
  if (horizontal) {
    // One bar for both panes, which scroll sideways together.
    m_horizontalBar->update(
        m_viewportWidth, static_cast<float>(past.first / m_scale) + m_viewportWidth,
        static_cast<float>(m_left / m_scale)
    );
    m_horizontalBar->arrange(
        renderer, {0, m_viewportHeight - thickness, m_viewportWidth - (vertical ? thickness : 0.0F), thickness}
    );
  }
}

void DiffView::doInvalidateGpuResources(Renderer& /*renderer*/) {
  m_painter.forget();
  m_dirty = true;
  markLayoutDirty();
  needFrame();
}
