#include "ui/controls/engine_editor_view.h"

#include "i18n/i18n.h"
#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "ui/controls/box.h"
#include "ui/controls/engine_editor_completion.h"
#include "ui/controls/engine_editor_extras.h"
#include "ui/controls/engine_editor_folds.h"
#include "ui/controls/engine_editor_markdown.h"
#include "ui/controls/engine_editor_wrap.h"
#include "ui/controls/find_bar.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/controls/page_text.h"
#include "ui/controls/place_list.h"
#include "ui/controls/scrollbar.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/text_input_service.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
  namespace editing = luciole::editing;
  namespace incant = luciole::incant;
  namespace request = luciole::incant::request;

  constexpr double kCodeScale = 0.95; // code is a little smaller than prose, as in the preview
  constexpr double kMargin = luciole::kPageTextMargin;
  constexpr double kCaretWidth = 1.25;
  constexpr std::uint32_t kLeastDigits = 3;
  constexpr std::uint32_t kMostRows = 2000; // the engine gives no more at once
  constexpr auto kBlinkInterval = std::chrono::milliseconds(530);
  constexpr auto kBlinkResume = std::chrono::milliseconds(650);
  constexpr double kBarExtent = 1e6; // the bars count in floats, so a longer content is told to them made smaller
} // namespace

EngineEditorView::EngineEditorView(
    incant::EditedText& text, TextClipboard& clipboard, std::shared_ptr<luciole::EditorLine> line
)
    : m_text(text), m_clipboard(clipboard), m_line(std::move(line)) {
  if (!m_line) {
    m_line = std::make_shared<luciole::EditorLine>();
    m_line->onKey = [this](const InputArea::KeyData& pressed) { return visible() && (key(pressed), true); };
    m_line->onText = [this](const TextInputEdit& edit) {
      auto* const client = visible() ? keyArea().textInputClient() : nullptr;
      return client != nullptr && (client->textInputApplyEdit(edit), true);
    };
    m_line->onGivenUp = [this](std::size_t) { say(i18n::tr("editing.keys.given-up")); };
  }
  setClipChildren(true);
  m_background = static_cast<Box*>(addChild(std::make_unique<Box>()));
  m_background->setFill(colorSpecFromRole(ColorRole::SurfaceContainerLow));
  m_layer = addChild(std::make_unique<Node>());
  m_layer->setClipChildren(true);
  m_layer->setHitTestVisible(false);
  m_textBatch = static_cast<GlyphBatchNode*>(m_layer->addChild(std::make_unique<GlyphBatchNode>()));
  m_caretBatch = static_cast<GlyphBatchNode*>(m_layer->addChild(std::make_unique<GlyphBatchNode>()));
  m_caretBatch->setOpacity(0);
  m_gutterBatch = static_cast<GlyphBatchNode*>(addChild(std::make_unique<GlyphBatchNode>()));
  m_gutterBatch->setHitTestVisible(false);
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
  m_text.onRows = [this](Cause cause) { heard(cause); };
  m_text.onMoved = [this](const incant::Moved& moved) { m_picture.follow(moved); };
  m_text.onSaved = [this] { tellSaved(); };
  if (m_text.layoutNumber() != 0 || laidOut()) {
    startWrap();
  }
  readPalette();
  m_paletteConn = paletteChanged().connect([this] {
    readPalette();
    if (names() != nullptr) {
      narrowNames();
    }
    m_dirty = true;
    needFrame();
  });
}

EngineEditorView::~EngineEditorView() {
  tellClosed();
  m_alive.reset();
  m_text.onRows = nullptr;
  m_text.onMoved = nullptr;
  m_text.onSaved = nullptr;
  m_text.onLayoutLost = nullptr;
  // The input method service resets the composition as it lets go, which must not reach the owner.
  hooks = {};
  m_composing.clear();
  m_blinkTimer.stop();
  m_patience.stop();
  if (m_textInput != nullptr) {
    m_textInput->clearFocusedClient(this);
  }
}

void EngineEditorView::releaseGraphics() {
  m_painter.release();
  m_picture.clear();
  for (auto* batch : {m_textBatch, m_caretBatch, m_gutterBatch}) {
    batch->clear();
  }
}

void EngineEditorView::setTextSize(float size) {
  const float clamped = std::isnan(size) ? kDefaultTextSize : std::clamp(size, kMinTextSize, kMaxTextSize);
  if (clamped != m_textSize) {
    m_textSize = clamped;
    m_dirty = true;
    markLayoutDirty();
    needFrame();
  }
}

void EngineEditorView::setTabWidth(std::uint32_t cells) {
  const auto tab = cells == 0 ? editing::kTabCells : std::min(cells, request::kMostTab);
  if (tab == m_tab) {
    return;
  }
  m_tab = tab;
  // Every row is measured again. Broken lines keep their cells until the engine has laid them out anew.
  m_measured = 0;
  std::ranges::fill(m_cellTexts, std::string());
  m_widest = 0;
  if (m_folds) {
    measureFarRows();
  }
  m_dirty = true;
  markLayoutDirty();
  needFrame();
}

void EngineEditorView::setShown(bool shown) {
  if (shown == visible()) {
    return;
  }
  setVisible(shown);
  m_dirty = true;
  if (!shown) {
    stopBlink();
    m_patience.stop();
    if (m_wrap) {
      m_wrap->patience.stop();
    }
    setComposing({}, 0);
    closePlaces();
    closeNames();
    point(std::nullopt, false);
    if (m_find) {
      m_find->search.reset();
      m_find->replaces = false;
      m_find->turn.reset();
    }
    releaseGraphics();
    return;
  }
  if (m_area->focused()) {
    restartBlink();
  }
  if (m_find && !m_find->known) {
    askMatches();
  }
  seekBracket();
  needFrame();
}

void EngineEditorView::update() { refresh(); }

void EngineEditorView::needFrame() {
  if (hooks.frameNeeded && visible()) {
    hooks.frameNeeded();
  }
}

void EngineEditorView::needRedraw() {
  m_pointed = true;
  if (hooks.redrawNeeded && visible()) {
    hooks.redrawNeeded();
  } else {
    needFrame();
  }
}

void EngineEditorView::whenSettled(std::move_only_function<void()> action) {
  m_text.whenSettled([alive = std::weak_ptr<int>(m_alive), action = std::move(action)] mutable {
    if (!alive.expired()) {
      action();
    }
  });
}

void EngineEditorView::heard(Cause cause) {
  m_dirty = true;
  rowsHeard();
  if (std::exchange(m_pivotOwed, m_pivotOwed && cause == Cause::Look) && cause == Cause::Motion) {
    takePivot();
  }
  findHeard(cause);
  if (cause != Cause::Look) {
    const auto wanted = std::exchange(m_nextReveal, std::nullopt).value_or(Reveal::Near);
    m_reveal = m_text.answered() > m_leftAfter ? wanted : m_reveal;
    if (m_nextFrom) {
      m_revealFrom = std::exchange(m_nextFrom, std::nullopt);
    }
    restartBlink();
    notifyInputMethod();
  }
  foldsHeard(cause);
  completionHeard();
  placesHeard();
  // Several answers may come before a frame. Where the view ends up does not hang on that, so each shows its caret.
  if (m_reveal != Reveal::None && visible() && m_viewportWidth > 0 && cellWidth() > 0 && anchorsSettled()) {
    moveView();
  }
  seekBracket();
  calmer();
  needFrame();
  tellHeard(cause);
}

int EngineEditorView::margin() const { return static_cast<int>(std::lround(kMargin * m_scale)); }

std::uint32_t EngineEditorView::digits() const {
  std::uint32_t count = 1;
  // At most ten passes: a line count has no more digits.
  for (auto left = rows().lineCount; left >= 10; left /= 10) {
    ++count;
  }
  return std::max(count, kLeastDigits);
}

int EngineEditorView::gutter() const { return static_cast<int>(digits() + 2) * cellWidth(); }

std::pair<double, double> EngineEditorView::overflow() const {
  if (cellHeight() == 0) {
    return {0, 0};
  }
  const double bar = Style::scrollbarWidth * m_scale;
  // Broken lines were made to fit where there is room for the shortest. Whole ones that are about to be broken have
  // nothing sideways any more.
  const double lines =
      wantsLayout() && m_text.laysOut() ? 0 : (2.0 * margin()) + (static_cast<double>(m_widest + 1) * cellWidth());
  const double wide = laidOut() ? leastWidth() : lines;
  const double high = (2.0 * margin()) + textTop(rows().rowCount);
  const double pastX = wide - ((m_viewportWidth * m_scale) - gutter());
  const double pastY = high - (m_viewportHeight * m_scale);
  bool across = pastX > 0;
  const bool down = pastY + (across ? bar : 0) > 0;
  across = pastX + (down ? bar : 0) > 0;
  return {across ? pastX + (down ? bar : 0) : 0, down ? pastY + (across ? bar : 0) : 0};
}

EngineEditorView::RowRange EngineEditorView::rowsAt(double top) const {
  constexpr double kInside = 0.01; // the row that starts right under the view is not in it
  const auto count = rows().rowCount;
  const double end = top - margin() + (m_viewportHeight * m_scale) - kInside;
  return {
      .first = std::min(rowUnder(top - margin()), count - 1),
      .last = m_lineRows.shownAt(std::min(rowUnder(end), count - 1)) + 1,
  };
}

double EngineEditorView::textTop(std::uint32_t row) const { return m_lineRows.top(row, cellHeight()); }

std::uint32_t EngineEditorView::rowUnder(double y) const { return m_lineRows.lineAt(y, std::max(1, cellHeight())); }

std::optional<std::size_t> EngineEditorView::indexOf(std::uint32_t row) const {
  const auto& known = rows();
  if (row >= known.firstRow && row - known.firstRow < known.rows.size()) {
    return row - known.firstRow;
  }
  if (!m_folds) {
    return std::nullopt;
  }
  const auto far = std::ranges::lower_bound(m_folds->lines, row);
  if (far == m_folds->lines.end() || *far != row) {
    return std::nullopt;
  }
  return known.rows.size() + static_cast<std::size_t>(far - m_folds->lines.begin());
}

bool EngineEditorView::known(RowRange range) const {
  if (!m_lineRows.hidesAny()) {
    return indexOf(range.first) && indexOf(range.last - 1);
  }
  for (auto number = range.first; number < range.last; number = nextShown(number)) {
    if (!indexOf(number)) {
      return false;
    }
  }
  return true;
}

void EngineEditorView::leaveCaret() {
  m_reveal = Reveal::None;
  m_nextFrom.reset();
  m_revealFrom.reset();
  m_leftAfter = m_text.sent();
}

void EngineEditorView::scrollTo(double x, double y) { scrollToDevice(x * m_scale, y * m_scale); }

void EngineEditorView::scrollToDevice(double left, double top) {
  const auto most = overflow();
  leaveCaret();
  if (m_wrap) {
    m_wrap->goal.reset();
  }
  left = std::isnan(left) ? 0 : std::clamp(std::round(left), 0.0, most.first);
  top = std::isnan(top) ? 0 : std::clamp(std::round(top), 0.0, most.second);
  if (left == m_left && top == m_top) {
    return;
  }
  m_seeksInside = false;
  m_left = left;
  m_top = top;
  m_dirty = true;
  markLayoutDirty();
  needFrame();
}

void EngineEditorView::rearrange(const std::function<void()>& change) {
  const auto top = rowUnder(m_top - margin());
  const double before = textTop(top);
  const double stood = m_top;
  change();
  if (cellHeight() > 0) {
    const double by = textTop(m_lineRows.shownAt(top)) - before;
    m_top += by;
    m_shownTop += by;
  }
  keepPlace(stood);
  m_dirty = true;
  markLayoutDirty();
  needFrame();
}

bool EngineEditorView::anchorsSettled() const {
  return (!m_extras || !m_extras->anchors || m_extras->anchors->settled()) && (!m_folds || m_folds->anchors.settled());
}

bool EngineEditorView::awaitsLines() {
  if (m_extras && m_extras->anchors && m_extras->rowsScale != m_scale) {
    makeRoom();
  }
  if (anchorsSettled() || m_text.closed()) {
    m_linesPatience.stop();
    m_linesWaited = false;
    return false;
  }
  if (!m_linesWaited && !m_linesPatience.active()) {
    m_linesPatience.start(kPatience, [this] {
      m_linesWaited = true;
      needFrame();
    });
  }
  return !m_linesWaited;
}

void EngineEditorView::ensureFont() {
  const double before = cellHeight();
  const auto line = rowUnder(m_top - margin());
  const double into = before > 0 ? (m_top - margin() - textTop(line)) / before : 0;
  if (!m_painter.setFont(*m_textures, m_textSize * kCodeScale, m_scale)) {
    return;
  }
  m_dirty = true;
  if (before > 0 && before != cellHeight()) {
    const double stood = m_top;
    m_top =
        std::max(0.0, std::round(textTop(line) + (into * cellHeight()) + margin())); // the line at the top stays there
    m_shownTop = m_top;
    if (m_wrap) {
      m_wrap->place.into = m_top - margin() - textTop(line);
    }
    keepPlace(stood);
  }
}

void EngineEditorView::measureRows() {
  if (m_measured == m_text.heard()) {
    return;
  }
  m_measured = m_text.heard();
  const auto& known = rows();
  if (laidOut()) {
    // The engine has measured them.
    m_cells.clear();
    m_cells.reserve(known.rows.size());
    for (const auto& row : known.rows) {
      m_cells.emplace_back(row.text, row.characters, row.indent, m_wrap ? m_wrap->shown.layout.width : 0);
    }
    return;
  }
  const auto oldFirst = std::exchange(m_cellsFirst, known.firstRow);
  auto oldTexts = std::exchange(m_cellTexts, {});
  auto oldCells = std::exchange(m_cells, {});
  m_cellTexts.resize(known.rows.size());
  m_cells.reserve(known.rows.size());
  for (std::size_t i = 0; i < known.rows.size(); ++i) {
    const auto& text = known.rows[i].text;
    // A row that keeps its number and its text keeps its cells.
    const auto old = static_cast<std::int64_t>(i) + known.firstRow - oldFirst;
    const bool same = old >= 0
        && static_cast<std::size_t>(old) < oldCells.size()
        && !oldTexts[static_cast<std::size_t>(old)].empty()
        && oldTexts[static_cast<std::size_t>(old)] == text;
    if (same) {
      m_cells.push_back(std::move(oldCells[static_cast<std::size_t>(old)]));
      m_cellTexts[i] = std::move(oldTexts[static_cast<std::size_t>(old)]);
    } else {
      m_cells.emplace_back(text, m_tab);
      if (!m_cells.back().plain()) {
        m_cellTexts[i] = text;
      }
    }
    m_widest = std::max(m_widest, m_cells.back().columns() + (known.rows[i].cut ? 1 : 0));
  }
}

void EngineEditorView::reveal() {
  if (m_reveal == Reveal::None || linesChange()) {
    return;
  }
  if (const auto from = std::exchange(m_revealFrom, std::nullopt)) {
    standAgain(*from);
  }
  if (m_wrap && m_wrap->seeks) {
    return; // it is not known yet what is in view
  }
  const double height = m_viewportHeight * m_scale;
  const double bar = Style::scrollbarWidth * m_scale;
  const double caret = textTop(rows().caretRow);
  const double room = height - (overflow().first > 0 ? bar : 0);
  const double past = caret + cellHeight() + (2.0 * margin()) - room;
  if (m_reveal == Reveal::Center && (caret < m_top || past > m_top)) {
    m_top = caret + margin() - ((height - cellHeight()) / 2);
  } else {
    m_top = std::min(std::max(m_top, past), caret);
  }
  const auto row = caretIndex();
  if (row) {
    const auto& cells = m_composedRow == row ? m_composedCells : cellsAt(*row);
    const auto column = cells.columnAt(caretByte() + m_composingCursor);
    const double x = static_cast<double>(column) * cellWidth();
    const double width = (m_viewportWidth * m_scale) - gutter() - (overflow().second > 0 ? bar : 0);
    m_left = std::min(std::max(m_left, x + (2.0 * margin()) + cellWidth() - width), x);
    // Rows broken for another width are still to come, and may put the caret's row elsewhere.
    const bool breaks = wantsLayout() && !m_text.closed() && (m_text.laysOut() || layoutOwed());
    if (!breaks) {
      m_reveal = Reveal::None;
    }
  }
}

void EngineEditorView::askForRows() {
  if (!mayAskForRows()) {
    return;
  }
  if (laidOut() && (m_wrap->goal || m_wrap->seeks)) {
    if (!m_text.looking()) {
      const auto from = m_wrap->goal ? request::LookFrom::Line : request::LookFrom::Position;
      m_text.look(from, m_wrap->goal ? goalLine() : m_wrap->place.position, kLinesBeside, rowsWanted());
    }
    return;
  }
  const auto range = rowsAt(m_top);
  if (m_lineRows.hidesAny()) {
    askShownRows(range);
    return;
  }
  if (m_folds) {
    askFarRows({});
  }
  const auto end = rows().rowCount;
  // Rows are asked for again once only a few of those beside the ones in view are left.
  constexpr auto kSpare = kLinesBeside / 4;
  const bool before = m_asked.first == 0 || range.first >= m_asked.first + kSpare;
  const bool after = m_asked.last >= std::min(end, range.last + kSpare);
  if (m_asked.last > 0 && before && after) {
    return;
  }
  m_asked.first = range.first - std::min(range.first, kLinesBeside);
  m_asked.last = std::min(range.last + kLinesBeside, m_asked.first + kMostRows);
  if (laidOut()) {
    m_text.look(request::LookFrom::Row, m_asked.first, 0, m_asked.last - m_asked.first);
  } else {
    m_text.look(m_asked.first, m_asked.last - m_asked.first);
  }
}

void EngineEditorView::follow() {
  if (m_shownLeft == m_left && m_shownTop == m_top) {
    m_patience.stop();
    m_waitedEnough = false;
    return;
  }
  const bool wait = !known(rowsAt(m_top)) && known(rowsAt(m_shownTop)) && !m_waitedEnough && !m_text.closed();
  if (wait) {
    if (!m_patience.active()) {
      m_patience.start(kPatience, [this] {
        m_waitedEnough = true;
        needFrame();
      });
    }
    return;
  }
  m_patience.stop();
  m_waitedEnough = false;
  m_shownLeft = m_left;
  m_shownTop = m_top;
  m_dirty = true;
  markLayoutDirty();
}

void EngineEditorView::moveView() {
  measureRows();
  compose();
  if (m_wrap) {
    takePlace();
    askForLayout();
  }
  reveal();
  const auto most = overflow();
  const double stood = m_top;
  m_left = std::clamp(m_left, 0.0, most.first);
  m_top = std::clamp(m_top, 0.0, most.second);
  m_shownTop = std::min(m_shownTop, most.second);
  keepPlace(stood);
}

void EngineEditorView::refresh() {
  if (!visible() || m_textures == nullptr || m_viewportWidth <= 0 || m_viewportHeight <= 0) {
    return;
  }
  ensureFont();
  if (awaitsLines()) {
    return;
  }
  moveView();
  askForRows();
  askMarkdown();
  if (awaitsFarRows() || awaitsLayout()) {
    return;
  }
  follow();
  if (m_seeksLink && seekLink()) {
    m_dirty = true;
  }
  if (m_dirty || m_painter.missing() || !m_painter.whole()) {
    buildMeshes();
    markLayoutDirty(); // the bars, the caret and the list follow the text
    seekMark();
  } else if (m_pointed) {
    buildMeshes();
  }
}

bool EngineEditorView::settled() const {
  return !visible()
      || (!m_dirty
          && !m_pointed
          && !m_painter.missing()
          && m_line->idle()
          && calm()
          && (!m_find || !m_find->rest.active())
          && m_text.settled()
          && anchorsSettled()
          && (!m_folds || (!m_folds->asking && !m_folds->owed))
          && wrapSettled()
          && markdownSettled()
          && !m_seeksBracket
          && !m_seeksInside
          && m_measured == m_text.heard()
          && m_reveal == Reveal::None
          && m_shownTop == m_top
          && m_shownLeft == m_left
          && known(rowsAt(m_top)));
}

std::size_t EngineEditorView::quads() const {
  return m_textBatch->quads() + m_caretBatch->quads() + m_gutterBatch->quads();
}

double EngineEditorView::rowTop(std::uint32_t row) const { return margin() - m_shownTop + textTop(row); }

std::optional<LayoutRect> EngineEditorView::cellRect(std::uint32_t line, std::uint32_t byte) const {
  if (!laidOut()) {
    const auto index = indexOf(line);
    return index ? rectAt(*index, byte) : std::nullopt;
  }
  // Where the line starts is known by its first row, and of the caret's line in any case.
  const auto& known = rows();
  const auto first = std::ranges::lower_bound(known.rows, line, {}, &incant::Row::line);
  const bool starts = first != known.rows.end() && first->line == line && !first->goneOn;
  if (!starts && line != known.caretLine) {
    return std::nullopt;
  }
  const auto position = (starts ? first->position : known.caretPosition - known.caretColumn) + byte;
  const auto index = indexHolding(position);
  const bool here = index && rowAt(*index).line == line;
  return here ? rectAt(*index, position - rowAt(*index).position) : std::nullopt;
}

std::optional<LayoutRect> EngineEditorView::rectAt(std::size_t index, std::uint32_t byte) const {
  const auto row = numberOf(index);
  if (!hasCells(index) || cellHeight() == 0 || m_lineRows.hidden(row)) {
    return std::nullopt;
  }
  const double x = gutter() + originOf(index) + (static_cast<double>(cellsAt(index).columnAt(byte)) * cellWidth());
  return LayoutRect{
      .x = static_cast<float>(x / m_scale),
      .y = static_cast<float>(rowTop(row) / m_scale),
      .width = static_cast<float>(cellWidth() / m_scale),
      .height = static_cast<float>(cellHeight() / m_scale),
  };
}

std::optional<LayoutRect> EngineEditorView::caretRect() const {
  const auto index = caretIndex();
  auto out = index ? rectAt(*index, caretByte()) : std::nullopt;
  if (out) {
    if (m_composedRow && !m_composing.empty()) {
      const auto columns =
          m_composedCells.columnAt(caretByte() + m_composingCursor) - m_composedCells.columnAt(caretByte());
      out->x += static_cast<float>(static_cast<double>(columns) * cellWidth() / m_scale);
    }
    out->width = static_cast<float>(std::max(1.0, std::round(kCaretWidth * m_scale)) / m_scale);
  }
  return out;
}

// By its opacity, which only repaints: a change of visibility lays the window out.
void EngineEditorView::showCaret(bool shown) { m_caretBatch->setOpacity(shown ? 1.0F : 0.0F); }

void EngineEditorView::restartBlink() {
  m_caretOn = true;
  m_blinks = 0;
  const bool blinks = m_area->focused() && visible();
  showCaret(blinks);
  if (!blinks) {
    m_blinkTimer.stop();
    return;
  }
  m_blinkTimer.start(kBlinkResume, [this] {
    m_blinkTimer.startRepeating(kBlinkInterval, [this] {
      m_blinks += m_caretOn ? 1 : 0;
      m_caretOn = !m_caretOn;
      showCaret(m_caretOn && m_area->focused());
      if (m_caretOn && m_blinks >= kMostBlinks) {
        m_blinkTimer.stop();
      }
    });
  });
}

void EngineEditorView::stopBlink() {
  m_blinkTimer.stop();
  m_caretOn = false;
  m_caretBatch->setOpacity(0);
}

void EngineEditorView::doLayout(Renderer& renderer) {
  if (!visible()) {
    return;
  }
  m_textures = &renderer.textureManager();
  const float scale = renderer.renderScale();
  const double pixelScale = std::isfinite(scale) && scale > 0 ? scale : 1.0;
  const float w = width();
  const float find = findHeight(renderer);
  const float h = height() - find;
  if (m_find) {
    m_find->bar->arrange(renderer, {0, h, w, find});
  }
  if (w != m_viewportWidth || h != m_viewportHeight || pixelScale != m_scale) {
    // A caret that was in view stays in view when the room for the text changes, also while its row is on its way.
    const auto row = rows().caretRow;
    const double top = rowTop(row);
    const bool shown = m_viewportWidth > 0 && cellHeight() > 0 && !m_lineRows.hidden(row);
    // Another width alone breaks the lines anew, and what is at the top stays there.
    const bool breaks = w != m_viewportWidth && h == m_viewportHeight && wantsLayout();
    if (shown && !breaks && top >= 0 && top + cellHeight() <= m_viewportHeight * m_scale) {
      m_reveal = Reveal::Near;
    }
    m_viewportWidth = w;
    m_viewportHeight = h;
    m_scale = pixelScale;
    m_dirty = true;
    refresh();
    needFrame();
  }
  const auto gutterWidth = static_cast<float>(gutter() / m_scale);
  m_background->setFrameSize(w, h);
  m_layer->setPosition(gutterWidth, 0);
  m_layer->setFrameSize(std::max(0.0F, w - gutterWidth), h);
  for (auto* batch : {m_textBatch, m_caretBatch}) {
    batch->setFrameSize(m_layer->width(), h);
  }
  m_gutterBatch->setFrameSize(gutterWidth, h);
  m_area->setFrameSize(w, h);
  layoutElements(renderer);
  layoutBars(renderer);
  if (m_places != nullptr) {
    placeList();
    m_places->layout(renderer);
  }
  layoutNames(renderer);
}

void EngineEditorView::placeList() {
  constexpr float kEdge = 4;
  const auto size = m_places->sizeWithin(m_viewportWidth - (2 * kEdge), m_viewportHeight - (2 * kEdge));
  if (m_places->filterArea() != nullptr) {
    // It is about the whole text.
    m_places->setPosition(std::max(kEdge, std::round((m_viewportWidth - size.width) / 2)), kEdge);
    m_places->setFrameSize(size.width, size.height);
    m_places->fit();
    return;
  }
  const auto caret = caretRect().value_or(LayoutRect{});
  const float x = std::clamp(caret.x, kEdge, std::max(kEdge, m_viewportWidth - size.width - kEdge));
  float y = caret.y + caret.height + kEdge;
  if (y + size.height > m_viewportHeight - kEdge && caret.y - size.height - kEdge >= kEdge) {
    y = caret.y - size.height - kEdge; // over the caret's line when there is no room under it
  }
  m_places->setPosition(x, std::clamp(y, kEdge, std::max(kEdge, m_viewportHeight - size.height - kEdge)));
  m_places->setFrameSize(size.width, size.height);
  m_places->fit();
}

void EngineEditorView::layoutBars(Renderer& renderer) {
  const float thickness = Style::scrollbarWidth;
  const auto past = overflow();
  const bool vertical = past.second > 0;
  const bool horizontal = past.first > 0;
  const auto left = static_cast<float>(gutter() / m_scale);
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
    const float room = m_viewportWidth - left;
    m_horizontalBar->update(
        room, static_cast<float>(past.first / m_scale) + room, static_cast<float>(m_left / m_scale)
    );
    m_horizontalBar->arrange(
        renderer, {left, m_viewportHeight - thickness, room - (vertical ? thickness : 0.0F), thickness}
    );
  }
}

void EngineEditorView::doInvalidateGpuResources(Renderer& /*renderer*/) {
  m_painter.forget();
  m_dirty = true;
  markLayoutDirty();
  needFrame();
}
