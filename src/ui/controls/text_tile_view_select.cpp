#include "config/keybinds.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "core/text_clipboard.h"
#include "cursor-shape-v1-client-protocol.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/box.h"
#include "ui/controls/input.h"
#include "ui/controls/text_tile_view.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {
  using Move = luciole::TextTileSelection::Move;

  std::optional<Move> moveOf(std::uint32_t sym) {
    if (KeySymbol::isLeft(sym)) {
      return Move::Left;
    }
    if (KeySymbol::isRight(sym)) {
      return Move::Right;
    }
    if (KeySymbol::isUp(sym)) {
      return Move::Up;
    }
    if (KeySymbol::isDown(sym)) {
      return Move::Down;
    }
    if (KeySymbol::isHome(sym)) {
      return Move::LineStart;
    }
    if (KeySymbol::isEnd(sym)) {
      return Move::LineEnd;
    }
    return std::nullopt;
  }

  bool isLetter(std::uint32_t sym, char lower) {
    return sym == static_cast<std::uint32_t>(lower) || sym == static_cast<std::uint32_t>(lower - 'a' + 'A');
  }
} // namespace

void TextTileView::hover(float x, float y) {
  std::optional<luciole::formats::Rgba> found;
  if (x >= 0 && y >= 0 && m_shown.revision != 0) {
    const double s = m_shown.scale;
    found = m_tiles->swatchAt(std::round(m_scrollX * s) + x * s, std::round(m_scrollY * s) + y * s);
  }
  if (found != m_hovered) {
    m_hovered = found;
    m_area->requestTooltipRefresh();
  }
}

void TextTileView::wireSelection() {
  m_ring->setBorder(focusRingColorSpec(), Style::focusRingWidth);
  m_ring->setRadius(0.0F);
  m_area->setTabFocusKey("workbench-text-preview");
  m_area->setRetainsFocusOnPointerRelease(true);
  m_area->setOnPress([this](const InputArea::PointerData& pointer) { pointerPressed(pointer); });
  m_area->setOnKeyDown([this](const InputArea::KeyData& key) {
    if (key.pressed && !key.preedit) {
      (void)takeKey(key.sym, key.modifiers);
    }
  });
  m_area->setOnFocusGain([this] {
    updateRing();
    if (onFocusChanged) {
      onFocusChanged(true);
    }
  });
  m_area->setOnFocusLoss([this] {
    updateRing();
    if (onFocusChanged) {
      onFocusChanged(false);
    }
  });
  m_area->setOnKeyboardModalityChange([this] {
    updateRing();
    if (onInputKindChanged) {
      onInputKindChanged();
    }
  });
}

bool TextTileView::selectable() const {
  const bool text =
      m_source.state == luciole::TextDocumentState::Shown || m_source.state == luciole::TextDocumentState::Cut;
  return text && m_source.document != nullptr;
}

void TextTileView::startSelection() {
  m_selection.clear();
  m_painted.reset();
  m_revealCaret = false;
  m_area->setFocusable(selectable());
  m_area->setCursorShape(selectable() ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT : 0);
  updateRing();
}

void TextTileView::dropSelectionQuery() {
  m_asking.reset();
  m_wish.reset();
  m_afterPress.reset();
}

void TextTileView::requeueQuery() {
  const auto old = m_asking ? m_asking->locate : std::nullopt;
  m_asking.reset();
  if (!old) {
    return;
  }
  if (!m_wish) {
    m_wish = old;
  } else if (old->kind == Locate::Kind::Press && m_wish->kind == Locate::Kind::Drag) {
    m_afterPress = m_wish;
    m_wish = old;
  }
}

bool TextTileView::selectionWaits() const {
  if (!selectable() || !m_handle.valid()) {
    return false;
  }
  const bool ready = m_shown.revision != 0 && m_shown.revision == latestRevision();
  if (!ready) {
    return false; // the layout waits for its tiles, and settled() says so
  }
  return m_asking || m_wish || m_revealCaret || m_painted != m_selection.range();
}

void TextTileView::updateRing() {
  const bool shown = selectable() && m_area->focused() && InputDispatcher::keyboardModality();
  if (shown != m_ring->visible()) {
    m_ring->setVisible(shown);
    markLayoutDirty();
    needFrame();
  }
}

void TextTileView::pointerMoved(const InputArea::PointerData& pointer) {
  hover(pointer.localX, pointer.localY);
  if (!m_area->pressed() || !selectable()) {
    return;
  }
  m_pointerX = pointer.localX;
  m_pointerY = pointer.localY;
  const bool beyond = m_pointerY < 0 || m_pointerY > m_viewportHeight;
  if (beyond && !m_autoscrollTimer.active()) {
    m_autoscrollTimer.startRepeating(kAutoscrollInterval, [this] { autoscrollStep(); });
  } else if (!beyond) {
    stopAutoscroll();
  }
  // Past an edge the pointer stands for the row at that edge.
  const float y = m_pointerY < 0 ? edgeY(true) : (m_pointerY > m_viewportHeight ? edgeY(false) : m_pointerY);
  locate({.kind = Locate::Kind::Drag, .extend = false, .point = documentPoint(m_pointerX, y)});
}

float TextTileView::edgeY(bool top) const {
  // The first or last row in sight; at the text's ends, the margin past the row is not a row.
  const auto content = static_cast<float>(m_shown.geometry.height / m_shown.scale);
  const float row = top ? std::max(m_scrollY, kMargin)
                        : std::min(m_scrollY + std::max(0.0F, m_viewportHeight - 1.0F), content - kMargin - 1.0F);
  return row - m_scrollY;
}

void TextTileView::stopAutoscroll() { m_autoscrollTimer.stop(); }

void TextTileView::autoscrollStep() {
  if (!m_area->pressed() || !selectable()) {
    stopAutoscroll();
    return;
  }
  const bool up = m_pointerY < 0;
  const float over = up ? -m_pointerY : m_pointerY - m_viewportHeight;
  const float step = std::clamp(over / 2.0F, 1.0F, kAutoscrollMaxStep);
  const float before = m_scrollY;
  scrollTo(m_scrollX, up ? m_scrollY - step : m_scrollY + step);
  locate({.kind = Locate::Kind::Drag, .extend = false, .point = documentPoint(m_pointerX, edgeY(up))});
  if (m_scrollY == before) {
    stopAutoscroll(); // at the start or the end of the text
  }
}

void TextTileView::pointerPressed(const InputArea::PointerData& pointer) {
  if (pointer.button == BTN_LEFT && !pointer.pressed) {
    stopAutoscroll();
  }
  if (pointer.button != BTN_LEFT || !pointer.pressed || !selectable()) {
    return;
  }
  const bool shift = modifiers && (modifiers() & KeyMod::Shift) != 0;
  locate({.kind = Locate::Kind::Press, .extend = shift, .point = documentPoint(pointer.localX, pointer.localY)});
}

std::pair<double, double> TextTileView::documentPoint(float localX, float localY) const {
  const double s = m_shown.scale;
  return {(std::round(m_scrollX * s) / s) + localX, (std::round(m_scrollY * s) / s) + localY};
}

bool TextTileView::layoutReady() const {
  return m_handle.valid()
      && m_shown.revision != 0
      && m_shown.revision == m_target.revision
      && m_shown.revision == latestRevision();
}

void TextTileView::locate(Locate wish) {
  // A wish waits for a layout that is on screen and the latest; the press goes first, the newest drag follows it.
  if (wish.kind == Locate::Kind::Drag && m_wish && m_wish->kind == Locate::Kind::Press) {
    m_afterPress = wish;
  } else {
    m_wish = wish;
    if (wish.kind == Locate::Kind::Press) {
      m_afterPress.reset();
    }
  }
  needFrame();
}

void TextTileView::paintSelection(const std::optional<luciole::TextSelectionRange>& range) {
  if (m_handle.paintSelection(range) != 0) {
    m_painted = range;
  }
}

void TextTileView::driveSelection() {
  if (!selectable() || m_asking || !layoutReady()) {
    return;
  }
  if (const auto range = m_selection.range(); range != m_painted) {
    paintSelection(range);
    return; // the pointer's wishes wait for the layout that draws it
  }
  if (!m_wish && !m_revealCaret) {
    return;
  }
  luciole::TextSelectionQuery query{.point = std::nullopt, .caret = std::nullopt};
  if (m_wish) {
    query.point = {m_wish->point.first * m_shown.scale, m_wish->point.second * m_shown.scale};
  }
  if (m_revealCaret) {
    query.caret = m_selection.caret();
  }
  m_handle.select(query);
  m_asking = Asked{.locate = std::exchange(m_wish, std::nullopt), .caret = query.caret};
  m_wish = std::exchange(m_afterPress, std::nullopt);
}

void TextTileView::selected(std::uint64_t revision, luciole::TextSelectionAnswer answer) {
  if (!m_asking) {
    return;
  }
  const auto asked = *std::exchange(m_asking, std::nullopt);
  if (revision != m_shown.revision) {
    m_asking = asked;
    requeueQuery();
    needFrame();
    return;
  }
  if (m_revealCaret && asked.caret == m_selection.caret()) { // else a key moved it on, and the next question asks again
    m_revealCaret = false;
    if (answer.caretBox) {
      revealCaret(*answer.caretBox);
    }
  }
  if (asked.locate) {
    const auto& wish = *asked.locate;
    if (!answer.located) {
      if (wish.kind == Locate::Kind::Press) {
        m_selection.clear(); // a press on nothing starts over
      }
    } else if (wish.kind == Locate::Kind::Press && !wish.extend) {
      m_selection.press(*answer.located);
    } else {
      m_selection.drag(*answer.located);
    }
  }
  needFrame();
}

void TextTileView::revealCaret(const luciole::TextBox& box) {
  const double s = m_shown.scale;
  const auto left = static_cast<float>(box.x / s);
  const auto top = static_cast<float>(box.y / s);
  const auto right = static_cast<float>((box.x + box.width) / s);
  const auto bottom = static_cast<float>((box.y + box.height) / s);
  float x = m_scrollX;
  float y = m_scrollY;
  if (top < y) {
    y = top;
  } else if (bottom > y + m_viewportHeight) {
    y = bottom - m_viewportHeight;
  }
  if (maxScrollX() > 0) {
    if (left < x) {
      x = left;
    } else if (right > x + m_viewportWidth) {
      x = right - m_viewportWidth;
    }
  }
  scrollTo(x, y);
}

void TextTileView::copySelection() const {
  auto* clipboard = Input::textClipboard();
  if (clipboard == nullptr || !selectable()) {
    return;
  }
  auto text = m_selection.text(*m_source.document);
  if (!text.empty()) {
    clipboard->setClipboardText(std::move(text));
  }
}

bool TextTileView::takeKey(std::uint32_t sym, std::uint32_t mods) {
  if (!visible() || !selectable() || !m_area->focused()) {
    return false;
  }
  if (mods == KeyMod::Ctrl && isLetter(sym, 'a')) {
    m_selection.selectAll(*m_source.document);
    needFrame();
    return true;
  }
  if (mods == KeyMod::Ctrl && isLetter(sym, 'c')) {
    copySelection();
    return true;
  }
  if (luciole::keybindMatches(luciole::KeybindCommand::Cancel, sym, mods)) {
    const bool selected = m_selection.range().has_value(); // with nothing selected, the key is the page's
    m_selection.clear();
    m_revealCaret = false;
    if (selected) {
      needFrame();
    }
    return selected;
  }
  if (mods == KeyMod::Shift) {
    const auto move = moveOf(sym);
    if (!move) {
      return false;
    }
    m_selection.extend(*move, *m_source.document);
    m_revealCaret = true;
    needFrame();
    return true;
  }
  return mods == 0 && scrollKey(sym);
}

bool TextTileView::scrollKey(std::uint32_t sym) {
  const float line = Style::scrollWheelStep; // what a turn of the wheel moves
  const float page = std::max(line, m_viewportHeight - line);
  float y = m_scrollY;
  if (KeySymbol::isUp(sym)) {
    y -= line;
  } else if (KeySymbol::isDown(sym)) {
    y += line;
  } else if (KeySymbol::isPageUp(sym)) {
    y -= page;
  } else if (KeySymbol::isPageDown(sym)) {
    y += page;
  } else if (KeySymbol::isHome(sym)) {
    y = 0;
  } else if (KeySymbol::isEnd(sym)) {
    y = maxScrollY();
  } else {
    return false;
  }
  scrollTo(m_scrollX, y);
  return true;
}
