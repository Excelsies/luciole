#include "core/input/key_modifiers.h"
#include "cursor-shape-v1-client-protocol.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/place_list.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <wayland-client-protocol.h>

namespace {
  namespace incant = luciole::incant;
  namespace request = luciole::incant::request;

  constexpr auto kMultiClickTime = std::chrono::milliseconds(400);
  constexpr float kMultiClickDistance = 6.0F;
} // namespace

void EngineEditorView::wirePointer() {
  m_area->setFocusable(true);
  m_area->setTextInputClient(this);
  m_area->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
  m_area->setOnPress([this](const InputArea::PointerData& pointer) {
    if (!pointer.pressed || !visible()) {
      return;
    }
    m_drags = pointer.button == BTN_LEFT;
    if (pointer.button == BTN_MIDDLE) {
      return;
    }
    closeNames();
    if (m_places != nullptr) {
      closePlaces(); // a press beside the list only closes it
      m_granularity = Granularity::None;
      return;
    }
    if (pointer.button == BTN_RIGHT) {
      setComposing({}, 0);
      leaveCaret();
      m_granularity = Granularity::None;
      inLine([this, place = placeAt(pointer.localX, pointer.localY), x = pointer.localX,
              y = pointer.localY](const Turn& turn) { openMenu(turn, place, x, y); });
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    const bool again = m_clicks > 0
        && now - m_lastPress <= kMultiClickTime
        && nearPress(pointer.localX, pointer.localY)
        && m_pressed
        && m_pressed->under();
    m_clicks = again ? (m_clicks % 3) + 1 : 1;
    if (!again) { // the first click may move the view, and the next ones still mean the same place
      m_pressed = placeAt(pointer.localX, pointer.localY);
      m_pressedIn = m_picture.frame();
    }
    m_lastPress = now;
    m_lastPressX = pointer.localX;
    m_lastPressY = pointer.localY;
    setComposing({}, 0);
    leaveCaret(); // the press is meant for the picture the user sees
    m_granularity = Granularity::None;
    m_pivot.reset();
    m_pivotOwed = false;
    m_dragTo.reset();
    inLine([this,
            pressed = Press{.place = m_pressed, .held = hooks.modifiers ? hooks.modifiers() : 0U, .clicks = m_clicks}](
               const Turn& turn
           ) { press(turn, pressed); });
  });
  // A button that is not taken would take the focus away. The middle one does nothing else.
  m_area->setAcceptedButtons(InputArea::buttonMask({BTN_LEFT, BTN_RIGHT, BTN_MIDDLE}));
  const auto moved = [this](const InputArea::PointerData& pointer) {
    if (!visible()) {
      return;
    }
    point(std::pair{pointer.localX, pointer.localY}, hooks.modifiers && (hooks.modifiers() & KeyMod::Ctrl) != 0);
    if (m_area->pressed() && m_drags) {
      drag(pointer.localX, pointer.localY);
      dragPast(pointer.localX, pointer.localY);
    }
  };
  m_area->setOnEnter(moved);
  m_area->setOnMotion(moved);
  m_area->setOnLeave([this] { point(std::nullopt, false); });
  m_area->setOnAxisHandler([this](const InputArea::PointerData& pointer) { return wheel(pointer); });
  m_area->setOnKeyDown([this](const InputArea::KeyData& data) { (void)key(data); });
  m_area->setOnKeyUp([this](const InputArea::KeyData& data) { (void)key(data); });
  m_area->setOnFocusGain([this] { restartBlink(); });
  m_area->setOnFocusLoss([this] {
    ++m_focusLosses;
    stopBlink();
    setComposing({}, 0);
    closeNames();
    if (m_places == nullptr || m_places->filterArea() == nullptr) { // whose field may be what has the keyboard now
      closePlaces();
    }
  });
}

std::uint32_t EngineEditorView::rowAtHeight(float y) const {
  return m_lineRows.shownAt(std::min(rowUnder((y * m_scale) + m_shownTop - margin()), rows().rowCount - 1));
}

double EngineEditorView::columnAt(float x) const {
  return ((x * m_scale) - gutter() + m_shownLeft - margin()) / std::max(1, cellWidth());
}

bool EngineEditorView::nearPress(float x, float y) const {
  return std::abs(x - m_lastPressX) <= kMultiClickDistance && std::abs(y - m_lastPressY) <= kMultiClickDistance;
}

EngineEditorView::Place EngineEditorView::placeAt(float x, float y) {
  const bool outside = x < 0 || y < 0 || x >= m_viewportWidth || y >= m_viewportHeight;
  const bool still = m_picture.current()
      && m_picture.frame().layout == rows().layout
      && m_text.settled()
      && m_measured == m_text.heard()
      && !rows().rows.empty();
  if (!outside || !still) {
    return m_picture.at(x, y);
  }
  // A drag may leave what is drawn, and then the rows that are known; the nearest one then stands in.
  const auto index = indexNear(rowAtHeight(y));
  const auto& cells = cellsAt(index);
  const double column = columnAt(x);
  // Past a row that goes on it is the last character, as inside the pane.
  const bool beyond = rowAt(index).goesOn && column >= cells.columns();
  const auto under = rowAt(index).position + cells.byteUnder(beyond ? cells.columns() - 0.5 : column);
  const auto near = rowAt(index).position + cells.byteNear(column);
  const auto last = near > under ? near - 1 : under;
  return m_picture.hold({
      .first = under,
      .last = last,
      .line = rowAt(index).position,
      .size = last - under,
      .after = !beyond && near > under,
      .beyond = beyond,
  });
}

std::optional<std::size_t> EngineEditorView::rowWith(std::uint32_t position) const {
  const auto index = indexHolding(position);
  return index && position - rowAt(*index).position <= rowAt(*index).text.size() ? index : std::nullopt;
}

std::optional<std::uint32_t> EngineEditorView::positionOf(const Place& place, bool under) const {
  const auto position = !place ? std::nullopt : under ? place->under() : place->near();
  const auto index = position ? rowWith(*position) : std::nullopt;
  if (index && hasCells(*index) && m_measured == m_text.heard()) {
    // What an edit put beside a character may have become part of it.
    const auto byte = *position - rowAt(*index).position;
    const auto& cells = cellsAt(*index);
    return cells.byteUnder(cells.columnAt(byte)) == byte ? position : std::nullopt;
  }
  return position;
}

std::optional<std::uint32_t> EngineEditorView::caretPosition() const {
  if (laidOut()) {
    return rows().caretPosition;
  }
  const auto index = caretIndex();
  return index ? std::optional(rowAt(*index).position + caretByte()) : std::nullopt;
}

void EngineEditorView::press(const Turn& turn, const Press& press) {
  measureRows();
  const auto& place = press.place;
  const auto at = positionOf(place, false);
  const auto under = positionOf(place, true);
  if (place && pressFold(turn, place, [this, press](const Turn& turn) { this->press(turn, press); })) {
    return;
  }
  if (!at || !under) {
    return;
  }
  if ((press.held & KeyMod::Ctrl) != 0) {
    followName(turn, *under);
  } else if ((press.held & KeyMod::Alt) != 0) {
    act(turn, request::pick(*at, incant::PickUnit::Cursor, true), false);
  } else if (press.clicks > 1) {
    const bool word = press.clicks == 2;
    m_granularity = word ? Granularity::Word : Granularity::Line;
    m_pivotOwed = true;
    act(turn, request::pick(*under, word ? incant::PickUnit::Word : incant::PickUnit::Line, false), false);
  } else if ((press.held & KeyMod::Shift) != 0) {
    m_granularity = Granularity::Character;
    const auto selected = rows().selections.front();
    const auto anchor = m_picture.hold(selected.anchor, selected.anchor > selected.head);
    m_pivot = Pivot{.start = anchor, .end = anchor};
    const auto head = *at < selected.anchor ? *at : place->through().value_or(*at);
    act(turn, request::select({{.anchor = selected.anchor, .head = head}}), false);
  } else {
    m_granularity = Granularity::Character;
    m_pivot = Pivot{.start = place, .end = place};
    act(turn, request::select({{.anchor = *at, .head = *at}}), false);
  }
}

void EngineEditorView::takePivot() {
  const auto selected = rows().selections.front(); // by the double or triple click
  m_pivot = Pivot{
      .start = m_picture.hold(selected.start(), false),
      .end = m_picture.hold(selected.end(), !selected.empty()),
  };
}

void EngineEditorView::dragPast(float x, float y) {
  if (m_granularity == Granularity::None) {
    m_edge.stop();
    return;
  }
  m_dragAt = {x, y};
  const auto left = static_cast<float>(gutter() / m_scale);
  m_edge.drag(
      EdgeScroll::past(x - left, m_viewportWidth - left), EdgeScroll::past(y, m_viewportHeight),
      [this](float byX, float byY) {
        if (!m_area->pressed() || !m_drags || !visible()) {
          m_edge.stop();
          return;
        }
        scrollToDevice(m_left + (byX * m_scale), m_top + (byY * m_scale));
        drag(m_dragAt.first, m_dragAt.second);
      }
  );
}

void EngineEditorView::drag(float x, float y) {
  // Something else may be under a pointer that rests since the view moved with the press, or the text with an edit.
  const bool rests = m_pressed && nearPress(x, y) && m_picture.frame() != m_pressedIn;
  auto place = rests ? m_pressed : placeAt(x, y);
  if (!place) {
    return;
  }
  if (std::exchange(m_dragTo, std::move(place))) {
    return; // the drag on its way takes the latest place
  }
  inLine([this](const Turn& turn) {
    const auto to = std::exchange(m_dragTo, nullptr);
    if (to && m_granularity != Granularity::None && visible()) {
      extendTo(turn, to);
    }
  });
}

void EngineEditorView::extendTo(const Turn& turn, const Place& place) {
  measureRows();
  const auto at = positionOf(place, m_granularity != Granularity::Character);
  const auto index = at ? rowWith(*at) : std::nullopt;
  if (!at || (!index && m_granularity != Granularity::Character)) {
    return;
  }
  if (m_granularity == Granularity::Character) {
    dragTo(turn, *at, place->through().value_or(*at));
  } else if (m_granularity == Granularity::Word) {
    const auto line = lineAround(*index);
    const auto run = luciole::editing::runAround(line.text, *at - line.position);
    dragTo(
        turn, line.position + static_cast<std::uint32_t>(run.first),
        line.position + static_cast<std::uint32_t>(run.second)
    );
  } else if (const auto line = wholeLine(*index)) {
    dragTo(turn, line->first, line->second);
  } else {
    dragToLine(turn, rowAt(*index).line);
  }
}

void EngineEditorView::dragToLine(const Turn& turn, std::uint32_t line) {
  m_text.ask(
      request::read({{.firstLine = line, .lineCount = 2}}),
      [this, alive = std::weak_ptr<int>(m_alive), turn](const incant::Reply& reply) {
        const auto* const given = std::get_if<incant::Lines>(&reply);
        if (given == nullptr || alive.expired() || !turn.valid()) {
          return;
        }
        if (given->parts.empty() || given->parts.front().rows.empty()) {
          return;
        }
        const auto& rows = given->parts.front().rows;
        const auto& last = rows.back();
        dragTo(
            turn, rows.front().position,
            rows.size() > 1 ? last.position : last.position + static_cast<std::uint32_t>(last.text.size())
        );
      }
  );
}

void EngineEditorView::dragTo(const Turn& turn, std::uint32_t from, std::uint32_t end) {
  const auto first = m_pivot ? positionOf(m_pivot->start, false) : std::nullopt;
  const auto last = m_pivot ? positionOf(m_pivot->end, false) : std::nullopt;
  if (!first || !last) {
    m_granularity = Granularity::None; // what was pressed is gone, and with it the drag
    return;
  }
  auto wanted = from < *first ? incant::Selection{.anchor = *last, .head = from}
                              : incant::Selection{.anchor = *first, .head = std::max(end, *last)};
  // Pressed past a row that goes on: going back from there takes its last character, and staying there takes nothing.
  if (const auto through = m_pivot->end->through(); through && from < *through) {
    wanted = from == *first && end == *through ? incant::Selection{.anchor = *first, .head = *first}
                                               : incant::Selection{.anchor = *through, .head = from};
  }
  if (rows().selections.size() != 1 || rows().selections.front() != wanted) {
    act(turn, request::select({wanted}), false);
  }
}

bool EngineEditorView::wheel(const InputArea::PointerData& pointer) {
  if (!visible()) {
    return false;
  }
  closePlaces();
  const double delta = pointer.scrollDelta(Style::scrollWheelStep) * m_scale;
  const bool shift = hooks.modifiers && (hooks.modifiers() & KeyMod::Shift) != 0;
  const bool sideways =
      pointer.axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL || (shift && pointer.axis == WL_POINTER_AXIS_VERTICAL_SCROLL);
  if (sideways) {
    scrollToDevice(m_left + delta, m_top);
    return overflow().first > 0;
  }
  scrollToDevice(m_left, m_top + delta);
  return overflow().second > 0;
}
