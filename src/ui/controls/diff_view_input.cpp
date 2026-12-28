#include "config/keybinds.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "core/text_clipboard.h"
#include "cursor-shape-v1-client-protocol.h"
#include "ui/controls/diff_view.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>
#include <utility>
#include <wayland-client-protocol.h>
#include <xkbcommon/xkbcommon.h>

namespace {
  constexpr auto kMultiClickTime = std::chrono::milliseconds(400);
  constexpr float kMultiClickDistance = 6.0F;
  constexpr int kSidewaysCells = 4;
  constexpr auto kLineEnd = luciole::DiffTexts::kLineEnd;

  bool letter(std::uint32_t sym, char lower) {
    return sym == static_cast<std::uint32_t>(lower) || sym == static_cast<std::uint32_t>(lower - 'a' + 'A');
  }

  // A key that a text takes, and that the page would give to the files: what types or removes text, and every chord
  // of a command on files. The page is not to see it, whether or not the view does anything with it.
  bool keptFromFiles(std::uint32_t sym, std::uint32_t modifiers) {
    using enum luciole::KeybindCommand;
    static constexpr std::array kFileCommands{
        OpenInNewTab,
        OpenInNewTabBackground,
        OpenInOtherPane,
        OpenInNewWindow,
        AdministratorAccess,
        QuickPreview,
        Rename,
        CreateFolder,
        CreateFile,
        Cut,
        Copy,
        CopyTargetPath,
        CopyTargetUri,
        Paste,
        Trash,
        DeletePermanently,
        ParentFolder,
        SelectAll,
        InvertSelection,
        SelectPattern,
        ToggleSelection,
        Undo,
        Redo,
    };
    if (std::ranges::any_of(kFileCommands, [&](auto command) {
          return luciole::keybindMatches(command, sym, modifiers);
        })) {
      return true;
    }
    if ((modifiers & (KeyMod::Ctrl | KeyMod::Alt | KeyMod::Super)) != 0) {
      return false;
    }
    // Keys of no character, such as F5, have no code, and Tab and Escape have one below the space.
    const auto character = xkb_keysym_to_utf32(sym);
    return (character >= ' ' && character != 0x7F)
        || KeySymbol::isBackspaceOrDelete(sym)
        || sym == XKB_KEY_KP_Delete
        || KeySymbol::isInsert(sym)
        || KeySymbol::isEnter(sym)
        || sym == XKB_KEY_F2;
  }
} // namespace

void DiffView::wirePointer() {
  m_area->setFocusable(true);
  m_area->setRetainsFocusOnPointerRelease(true); // the keys stay with the view after a click
  // A button that is not taken would take the focus away. Only the left one does more.
  m_area->setAcceptedButtons(InputArea::buttonMask({BTN_LEFT, BTN_RIGHT, BTN_MIDDLE}));
  m_area->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
  m_area->setOnPress([this](const InputArea::PointerData& pointer) {
    if (pointer.pressed && pointer.button == BTN_LEFT && visible()) {
      press(pointer);
    }
  });
  m_area->setOnMotion([this](const InputArea::PointerData& pointer) {
    if (!visible()) {
      return;
    }
    if (m_area->pressed()) {
      drag(pointer.localX, pointer.localY);
    } else {
      hover(pointer);
    }
  });
  m_area->setOnAxisHandler([this](const InputArea::PointerData& pointer) { return wheel(pointer); });
  m_area->setOnKeyDown([this](const InputArea::KeyData& data) { (void)key(data); });
}

std::optional<std::uint32_t> DiffView::rowUnder(float y) const {
  const double at = (y * m_scale) + m_shownTop - margin();
  if (cellHeight() == 0 || at < 0 || at >= m_layout.total(cellHeight())) {
    return std::nullopt;
  }
  return m_layout.rowAt(at, cellHeight());
}

std::optional<DiffView::Layout::Open> DiffView::foldPartAt(std::uint32_t row, float x) const {
  const auto shown = m_layout.row(row);
  if (shown.kind != RowKind::Fold) {
    return std::nullopt;
  }
  const auto parts = foldRow(shown);
  const double cell = x * m_scale / cellWidth();
  return cell < parts.aboveEnd ? Layout::Open::Above : cell < parts.belowEnd ? Layout::Open::Below : Layout::Open::All;
}

double DiffView::columnAt(float x, Side side) const {
  const auto pane = m_layout.sideBySide() && side == Side::Newer ? std::size_t{1} : std::size_t{0};
  return ((x * m_scale) - paneLeft(pane) - gutter() + m_shownLeft) / std::max(1, cellWidth());
}

DiffView::Point DiffView::pointAt(float x, float y, Side side) const {
  if (m_layout.rows() == 0) {
    return {.side = side};
  }
  const auto row = m_layout.row(m_layout.rowAt((y * m_scale) + m_shownTop - margin(), std::max(1, cellHeight())));
  if (!m_layout.sideBySide()) {
    side = shownSide(row);
  }
  if (const auto line = row.line(side)) {
    if (row.kind == RowKind::Fold) {
      return {.side = side, .line = *line, .byte = 0};
    }
    const auto* known = m_texts.line(side, *line);
    return {.side = side, .line = *line, .byte = known != nullptr ? known->cells.byteNear(columnAt(x, side)) : 0};
  }
  // Beside a blank: the end of what comes before it in this text.
  const auto& change = m_layout.changes()[*row.change];
  const auto next = change.first(side) + change.count(side);
  return next > 0 ? Point{.side = side, .line = next - 1, .byte = kLineEnd} : Point{.side = side};
}

void DiffView::press(const InputArea::PointerData& pointer) {
  const auto row = rowUnder(pointer.localY);
  m_granularity = Granularity::None;
  if (row && m_layout.row(*row).kind == RowKind::Fold) {
    m_clicks = 0;
    openFold(*row, *foldPartAt(*row, pointer.localX));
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
  if (m_layout.rows() == 0) {
    return;
  }
  const bool right = m_layout.sideBySide() && pointer.localX * m_scale >= paneWidth();
  const bool extend = m_clicks == 1 && m_selection && hooks.modifiers && (hooks.modifiers() & KeyMod::Shift) != 0;
  const auto side = extend ? m_selection->anchor.side : right || !m_layout.sideBySide() ? Side::Newer : Side::Older;
  const auto at = pointAt(pointer.localX, pointer.localY, side);
  m_granularity = m_clicks == 1 ? Granularity::Character : m_clicks == 2 ? Granularity::Word : Granularity::Line;
  const auto anchor = extend ? m_selection->anchor : at;
  m_pivot = m_clicks == 1 ? Selection{.anchor = anchor, .head = anchor} : around(at);
  m_selection = m_clicks == 1 ? Selection{.anchor = anchor, .head = at} : *m_pivot;
  m_dirty = true;
  needFrame();
}

DiffView::Selection DiffView::around(const Point& at) const {
  auto from = at;
  auto to = at;
  if (m_granularity == Granularity::Line) {
    from.byte = 0;
    to.byte = kLineEnd;
  } else if (const auto* line = m_texts.line(at.side, at.line); line != nullptr && !line->row.text.empty()) {
    const auto size = static_cast<std::uint32_t>(line->row.text.size());
    const auto run = luciole::editing::runAround(line->row.text, std::min(at.byte, size));
    from.byte = static_cast<std::uint32_t>(run.first);
    to.byte = static_cast<std::uint32_t>(run.second);
  }
  return {.anchor = from, .head = to};
}

void DiffView::hover(const InputArea::PointerData& pointer) {
  const auto row = rowUnder(pointer.localY);
  const bool fold = row && m_layout.row(*row).kind == RowKind::Fold;
  m_area->setCursorShape(fold ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
}

bool DiffView::before(const Point& a, const Point& b) const {
  const auto place = [this](const Point& point) {
    return std::tuple(m_layout.rowOf(point.side, point.line).value_or(0), point.line, point.byte);
  };
  return place(a) < place(b);
}

void DiffView::drag(float x, float y) {
  if (m_granularity == Granularity::None || !m_pivot || m_layout.rows() == 0) {
    return;
  }
  m_dragAt = {x, y};
  m_edge.drag(
      EdgeScroll::past(x, m_viewportWidth), EdgeScroll::past(y, m_viewportHeight), [this](float byX, float byY) {
        if (!m_area->pressed() || !visible()) {
          m_edge.stop();
          return;
        }
        scrollToDevice(m_left + (byX * m_scale), m_top + (byY * m_scale));
        drag(m_dragAt.first, m_dragAt.second);
      }
  );
  const auto at = pointAt(x, y, m_pivot->anchor.side);
  const auto reached = m_granularity == Granularity::Character ? Selection{.anchor = at, .head = at} : around(at);
  const auto wanted = before(reached.anchor, m_pivot->anchor)
      ? Selection{.anchor = m_pivot->head, .head = reached.anchor}
      : Selection{
            .anchor = m_pivot->anchor, .head = before(reached.head, m_pivot->head) ? m_pivot->head : reached.head
        };
  if (!m_selection || m_selection->anchor != wanted.anchor || m_selection->head != wanted.head) {
    m_selection = wanted;
    m_dirty = true;
    needFrame();
  }
}

bool DiffView::wheel(const InputArea::PointerData& pointer) {
  if (!visible()) {
    return false;
  }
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

bool DiffView::key(const InputArea::KeyData& key) {
  if (!visible() || !key.pressed || key.preedit) {
    return false;
  }
  const bool kept = keptFromFiles(key.sym, key.modifiers);
  if ((key.modifiers & (KeyMod::Alt | KeyMod::Super)) != 0) {
    return kept;
  }
  const bool ctrl = (key.modifiers & KeyMod::Ctrl) != 0;
  const bool shift = (key.modifiers & KeyMod::Shift) != 0;
  const auto sym = key.sym;
  if (!ctrl && sym == XKB_KEY_F7) {
    (void)stepChange(!shift);
    return true;
  }
  if (ctrl && !shift && letter(sym, 'a')) {
    selectAll();
    return true;
  }
  if (ctrl && !shift && (letter(sym, 'c') || KeySymbol::isInsert(sym))) {
    copy();
    return true;
  }
  if (shift) {
    return kept;
  }
  if (!ctrl && KeySymbol::isEscape(sym)) {
    if (extent()) {
      m_selection.reset();
      m_dirty = true;
      needFrame();
      return true;
    }
    if (hooks.escape) {
      hooks.escape();
      return true;
    }
    return false;
  }
  const double page = std::max<double>(cellHeight(), (m_viewportHeight * m_scale) - (2.0 * cellHeight()));
  if (KeySymbol::isHome(sym)) {
    scrollToDevice(0, 0);
  } else if (KeySymbol::isEnd(sym)) {
    scrollToDevice(m_left, overflow().second);
  } else if (ctrl) {
    return kept;
  } else if (KeySymbol::isUp(sym) || KeySymbol::isDown(sym)) {
    scrollToDevice(m_left, m_top + (KeySymbol::isUp(sym) ? -cellHeight() : cellHeight()));
  } else if (KeySymbol::isPageUp(sym) || KeySymbol::isPageDown(sym)) {
    scrollToDevice(m_left, m_top + (KeySymbol::isPageUp(sym) ? -page : page));
  } else if (KeySymbol::isLeft(sym) || KeySymbol::isRight(sym)) {
    const int step = kSidewaysCells * cellWidth();
    scrollToDevice(m_left + (KeySymbol::isLeft(sym) ? -step : step), m_top);
  } else {
    return kept;
  }
  return true;
}

std::optional<DiffView::Extent> DiffView::extent() const {
  if (!m_selection || m_selection->anchor == m_selection->head) {
    return std::nullopt;
  }
  const bool forward = before(m_selection->anchor, m_selection->head);
  const auto& from = forward ? m_selection->anchor : m_selection->head;
  const auto& to = forward ? m_selection->head : m_selection->anchor;
  const auto first = m_layout.rowOf(from.side, from.line);
  const auto last = m_layout.rowOf(to.side, to.line);
  if (!first || !last) {
    return std::nullopt;
  }
  return Extent{.from = from, .to = to, .first = *first, .last = *last};
}

void DiffView::selectAll() {
  if (m_layout.rows() == 0) {
    return;
  }
  const auto side = m_selection ? m_selection->anchor.side : Side::Newer;
  if (m_layout.sideBySide()) {
    const auto count = m_layout.lines(side);
    m_selection = Selection{
        .anchor = {.side = side},
        .head = {.side = side, .line = count > 0 ? count - 1 : 0, .byte = kLineEnd},
    };
  } else {
    const auto first = m_layout.row(0);
    const auto last = m_layout.row(m_layout.rows() - 1);
    const auto end = *last.line(shownSide(last)) + (last.kind == RowKind::Fold ? last.hidden - 1 : 0);
    m_selection = Selection{
        .anchor = {.side = shownSide(first)},
        .head = {.side = shownSide(last), .line = end, .byte = kLineEnd},
    };
  }
  m_dirty = true;
  needFrame();
}

// A selection side by side is one stretch of its text. Below each other it goes through both: removed lines are of the
// older one, all others of the newer one, those folded away included.
std::vector<luciole::DiffTexts::Piece> DiffView::selectedPieces() const {
  const auto selected = extent();
  if (!selected) {
    return {};
  }
  const auto& [from, to, first, last] = *selected;
  if (m_layout.sideBySide()) {
    return {{
        .side = from.side,
        .firstLine = from.line,
        .firstByte = from.byte,
        .lastLine = to.line,
        .lastByte = to.byte,
    }};
  }
  std::vector<Texts::Piece> pieces;
  for (auto at = first; at <= last;) {
    const auto row = m_layout.row(at);
    const auto end = std::min(m_layout.runEnd(at), last + 1);
    const auto side = shownSide(row);
    const auto line = *row.line(side);
    const auto next = line + (row.kind == RowKind::Fold ? row.hidden : end - at);
    if (!pieces.empty() && pieces.back().side == side && pieces.back().lastLine == line) {
      pieces.back().lastLine = next;
    } else {
      pieces.push_back({.side = side, .firstLine = line, .firstByte = 0, .lastLine = next, .lastByte = 0});
    }
    at = end;
  }
  pieces.front().firstLine = from.line;
  pieces.front().firstByte = from.byte;
  pieces.back().lastLine = to.line;
  pieces.back().lastByte = to.byte;
  std::erase_if(pieces, [](const Texts::Piece& piece) {
    return piece.firstLine == piece.lastLine && piece.firstByte == piece.lastByte;
  });
  return pieces;
}

void DiffView::copy() {
  m_texts.copy(selectedPieces(), [this](std::string text) { m_clipboard.setClipboardText(std::move(text)); });
}
