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
    closeNames();
    if (m_places != nullptr) {
      closePlaces(); // a press beside the list only closes it
      m_granularity = Granularity::None;
      return;
    }
    if (pointer.button == BTN_RIGHT) {
      setComposing({}, 0);
      m_granularity = Granularity::None;
      m_line->run([this, alive = std::weak_ptr<int>(m_alive), x = pointer.localX, y = pointer.localY](Turn turn) {
        if (!alive.expired()) {
          whenCalm(std::move(turn), [this, x, y](const Turn& turn) { openMenu(turn, x, y); });
        }
      });
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    const bool again = m_clicks > 0
        && now - m_lastPress <= kMultiClickTime
        && std::abs(pointer.localX - m_lastPressX) <= kMultiClickDistance
        && std::abs(pointer.localY - m_lastPressY) <= kMultiClickDistance;
    m_clicks = again ? (m_clicks % 3) + 1 : 1;
    m_lastPress = now;
    m_lastPressX = pointer.localX;
    m_lastPressY = pointer.localY;
    setComposing({}, 0);
    m_granularity = Granularity::None;
    m_dragTo.reset();
    m_line->run([this, alive = std::weak_ptr<int>(m_alive), x = pointer.localX, y = pointer.localY,
                 held = hooks.modifiers ? hooks.modifiers() : 0U, clicks = m_clicks](Turn turn) {
      if (!alive.expired()) {
        whenCalm(std::move(turn), [this, x, y, held, clicks](const Turn& turn) { press(turn, x, y, held, clicks); });
      }
    });
  });
  m_area->setAcceptedButtons(InputArea::buttonMask({BTN_LEFT, BTN_RIGHT}));
  const auto moved = [this](const InputArea::PointerData& pointer) {
    if (!visible()) {
      return;
    }
    point(std::pair{pointer.localX, pointer.localY}, hooks.modifiers && (hooks.modifiers() & KeyMod::Ctrl) != 0);
    if (m_area->pressed()) {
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

std::uint32_t EngineEditorView::lineAt(float y) const {
  return m_lineRows.shownAt(std::min(lineUnder((y * m_scale) + m_shownTop - margin()), rows().lineCount - 1));
}

double EngineEditorView::columnAt(float x) const {
  return ((x * m_scale) - gutter() + m_shownLeft - margin()) / std::max(1, cellWidth());
}

std::optional<std::uint32_t> EngineEditorView::positionAt(float x, float y, bool under) const {
  const auto& known = rows();
  if (known.rows.empty() || m_measured != m_text.heard()) {
    return std::nullopt;
  }
  // A drag may leave the lines that are known; the nearest one then stands in.
  const auto index = rowNear(lineAt(y));
  const double column = columnAt(x);
  return rowAt(index).position + (under ? cellsAt(index).byteUnder(column) : cellsAt(index).byteNear(column));
}

std::optional<std::uint32_t> EngineEditorView::caretPosition() const {
  const auto index = rowOf(rows().caretLine);
  return index ? std::optional(rowAt(*index).position + rows().caretColumn) : std::nullopt;
}

void EngineEditorView::press(const Turn& turn, float x, float y, std::uint32_t held, int clicks) {
  measureRows();
  if (pressFold(turn, x, y, [this, x, y, held, clicks](const Turn& turn) { press(turn, x, y, held, clicks); })) {
    return;
  }
  const auto at = positionAt(x, y, false);
  const auto under = positionAt(x, y, true);
  if (!at || !under) {
    return;
  }
  m_pivot.reset();
  if ((held & KeyMod::Ctrl) != 0) {
    followName(turn, *under);
  } else if ((held & KeyMod::Alt) != 0) {
    act(turn, request::pick(*at, incant::PickUnit::Cursor, true), false);
  } else if (clicks == 2) {
    m_granularity = Granularity::Word;
    act(turn, request::pick(*under, incant::PickUnit::Word, false), false);
  } else if (clicks == 3) {
    m_granularity = Granularity::Line;
    act(turn, request::pick(*under, incant::PickUnit::Line, false), false);
  } else {
    m_granularity = Granularity::Character;
    const bool extend = (held & KeyMod::Shift) != 0;
    const auto anchor = extend ? rows().selections.front().anchor : *at;
    m_pivot = incant::Selection{.anchor = anchor, .head = anchor};
    act(turn, request::select({{.anchor = anchor, .head = *at}}), false);
  }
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
        if (!m_area->pressed() || !visible()) {
          m_edge.stop();
          return;
        }
        scrollToDevice(m_left + (byX * m_scale), m_top + (byY * m_scale));
        drag(m_dragAt.first, m_dragAt.second);
      }
  );
}

void EngineEditorView::drag(float x, float y) {
  const bool waiting = std::exchange(m_dragTo, std::pair{x, y}).has_value();
  if (waiting) {
    return; // the drag on its way takes the latest place
  }
  const auto extend = [this](const Turn& turn) {
    const auto to = std::exchange(m_dragTo, std::nullopt);
    if (!to || m_granularity == Granularity::None || !visible()) {
      return;
    }
    measureRows();
    const auto at = positionAt(to->first, to->second, m_granularity != Granularity::Character);
    if (!at) {
      return;
    }
    if (!m_pivot) {
      m_pivot = rows().selections.front(); // what the double or triple click selected
    }
    std::uint32_t from = *at;
    std::uint32_t end = *at;
    const auto& known = rows();
    const auto index = rowHolding(*at).value_or(0); // positionAt() gives a place in a known row
    const auto& row = rowAt(index);
    if (m_granularity == Granularity::Word) {
      const auto run = luciole::editing::runAround(row.text, *at - row.position);
      from = row.position + static_cast<std::uint32_t>(run.first);
      end = row.position + static_cast<std::uint32_t>(run.second);
    } else if (m_granularity == Granularity::Line) {
      from = row.position;
      const auto next = rowOf(lineOfRow(index) + 1);
      end = next ? rowAt(*next).position : row.position + static_cast<std::uint32_t>(row.text.size());
    }
    const auto wanted = from < m_pivot->start()
        ? incant::Selection{.anchor = m_pivot->end(), .head = from}
        : incant::Selection{.anchor = m_pivot->start(), .head = std::max(end, m_pivot->end())};
    if (known.selections.size() != 1 || known.selections.front() != wanted) {
      act(turn, request::select({wanted}), false);
    }
  };
  m_line->run([this, alive = std::weak_ptr<int>(m_alive), extend](Turn turn) {
    if (!alive.expired()) {
      whenCalm(std::move(turn), extend);
    }
  });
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
