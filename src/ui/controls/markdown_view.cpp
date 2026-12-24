#include "ui/controls/markdown_view.h"

#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "cursor-shape-v1-client-protocol.h"
#include "i18n/i18n.h"
#include "render/core/renderer.h"
#include "render/scene/text_node.h"
#include "ui/color_mix.h"
#include "ui/controls/box.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/controls/label.h"
#include "ui/controls/scrollbar.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>
#include <variant>

namespace {
  namespace incant = luciole::incant;

  constexpr float kLineStep = 3; // text sizes an arrow key scrolls
  constexpr float kPageRest = 3; // text sizes of the last page that stay in view
  constexpr float kMinTextSize = 6;
  constexpr float kMaxTextSize = 48;
  constexpr float kLineEstimate = 1.4F; // text sizes, for the scroll bar only

  bool letter(std::uint32_t sym, std::string_view lower) {
    return std::ranges::any_of(lower, [&](char c) {
      const auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(c));
      return sym == code || (c >= 'a' && c <= 'z' && sym == code - ('a' - 'A'));
    });
  }
} // namespace

MarkdownView::MarkdownView(incant::EditedText& text, std::uint32_t line) : m_text(text), m_goal(line) {
  setClipChildren(true);
  m_background = static_cast<Box*>(addChild(std::make_unique<Box>()));
  m_background->setFill(colorSpecFromRole(ColorRole::SurfaceContainerLow));
  m_layer = addChild(std::make_unique<Node>());
  m_layer->setClipChildren(true);
  m_layer->setHitTestVisible(false);
  m_batch = static_cast<GlyphBatchNode*>(m_layer->addChild(std::make_unique<GlyphBatchNode>()));
  auto message = std::make_unique<Label>();
  message->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
  message->setUseMarkup(false);
  message->setVisible(false);
  m_message = static_cast<Label*>(addChild(std::move(message)));
  m_area = static_cast<InputArea*>(addChild(std::make_unique<InputArea>()));
  wirePointer();
  m_bar = static_cast<Scrollbar*>(addChild(std::make_unique<Scrollbar>()));
  m_bar->setOnScrollChanged([this](float offset) {
    const double lines = m_text.rows().lineCount;
    const double inView = m_bottomLine - m_topLine;
    const double most = (lines - inView) * kLineEstimate * m_textSize;
    const double at = most > 0 ? std::clamp(offset / most, 0.0, 1.0) : 0;
    m_goal = at >= 1 ? lines : at * (lines - inView);
    m_barOffset = offset;
    m_moved = true;
    relayout();
  });
  readPalette();
  m_paletteConn = paletteChanged().connect([this] {
    readPalette();
    dropRows();
    relayout();
  });
}

MarkdownView::~MarkdownView() {
  m_alive.reset();
  hooks = {};
}

void MarkdownView::needFrame() {
  if (visible() && hooks.frameNeeded) {
    hooks.frameNeeded();
  }
}

void MarkdownView::relayout() {
  m_dirty = true;
  markLayoutDirty();
  needFrame();
}

void MarkdownView::readPalette() {
  const std::array behind{colorForRole(ColorRole::SurfaceContainerLow), colorForRole(ColorRole::SurfaceContainerHigh)};
  m_painter.readPalette(behind);
  const auto readable = [&](ColorRole role) {
    return luciole::readableColor(colorForRole(role), m_painter.plainColor(), behind);
  };
  m_inks = {
      .link = readable(ColorRole::Secondary),
      .quiet = readable(ColorRole::OnSurfaceVariant),
      .codeBehind = colorForRole(ColorRole::SurfaceContainerHigh),
  };
}

void MarkdownView::setTextSize(float size) {
  const float clamped = std::isnan(size) ? kDefaultTextSize : std::clamp(size, kMinTextSize, kMaxTextSize);
  if (clamped != m_textSize) {
    keepPart();
    m_textSize = clamped;
    dropRows();
    relayout();
  }
}

void MarkdownView::setTextScale(float scale) {
  if (scale > 0 && scale != m_textScale) {
    keepPart();
    m_textScale = scale;
    dropRows();
    relayout();
  }
}

// Parts are about to get other heights: the same share of the one at the top stays above the view.
void MarkdownView::keepPart() {
  if (const auto top = m_rows.find(m_top); top != m_rows.end() && top->second.height > 0) {
    m_intoPart = m_into / top->second.height;
  }
}

void MarkdownView::setShown(bool shown) {
  if (shown == visible()) {
    return;
  }
  setVisible(shown);
  if (shown) {
    relayout();
    return;
  }
  hover(std::nullopt);
  dropRows();
  m_batch->clear();
  m_painter.release();
}

void MarkdownView::update() {
  // The texture is shared: another view may have made it start over.
  if (visible() && m_painter.ready() && (m_painter.missing() || !m_painter.whole())) {
    markLayoutDirty();
  }
}

void MarkdownView::textChanged() {
  if (m_revision != m_text.revision() || m_first > 0 || m_last < m_text.rows().lineCount) {
    relayout();
  }
}

bool MarkdownView::atEnd() const { return m_last >= m_text.rows().lineCount; }

void MarkdownView::ask(std::uint32_t top, std::uint32_t bottom) {
  if (m_waiting || m_text.closed() || m_refused == m_text.revision()) {
    return;
  }
  const auto first = top - std::min(top, m_beside);
  const auto count = std::max(bottom, top) - first + std::min(m_beside, UINT32_MAX / 4);
  m_waiting = true;
  m_text.ask(
      incant::request::blocks(first, count),
      [this, alive = std::weak_ptr<int>(m_alive), revision = m_text.revision(), first,
       last = first + count](incant::Reply reply) {
        if (!alive.expired()) {
          m_waiting = false;
          take(std::move(reply), revision, first, last);
        }
      }
  );
}

void MarkdownView::askFurther(std::uint32_t top, std::uint32_t bottom) {
  if (!m_waiting) {
    m_beside = std::min(m_beside * 2, std::max(m_text.rows().lineCount, kLinesBeside));
    ask(top, bottom);
  }
}

void MarkdownView::take(incant::Reply reply, std::uint64_t revision, std::uint32_t first, std::uint32_t last) {
  auto* blocks = std::get_if<incant::Blocks>(&reply);
  const auto* failure = std::get_if<incant::Failure>(&reply);
  if (blocks == nullptr) {
    if (failure == nullptr || failure->reason != incant::FailureReason::TextChanged) {
      // What is shown stays, and a view that has nothing yet says why.
      m_refused = revision;
      m_goal.reset();
      if (m_parts.items.empty()) {
        m_message->setText(
            i18n::tr("editing.formatted.failed", "reason", failure != nullptr ? failure->message : std::string("?"))
        );
      }
    }
    relayout();
    return;
  }
  // The same line stays at the top.
  if (!m_goal && !m_parts.items.empty()) {
    const auto line = m_parts.items[m_top].line;
    auto same = m_top;
    while (same > 0 && m_parts.items[same - 1].line == line) {
      --same;
    }
    const auto among = m_top - same;
    dropRows();
    m_blocks = std::move(blocks->blocks);
    m_parts = luciole::markdownItems(m_blocks);
    m_top = m_parts.items.empty() ? 0 : std::min(m_parts.at(line) + among, m_parts.items.size() - 1);
  } else {
    dropRows();
    m_blocks = std::move(blocks->blocks);
    m_parts = luciole::markdownItems(m_blocks);
    m_top = 0;
    m_into = 0;
  }
  m_targets = std::move(blocks->targets);
  m_revision = revision;
  // A block that reaches past the lines asked for is there as a whole.
  m_first = first;
  m_last = last;
  for (const auto& block : m_blocks) {
    m_first = std::min(m_first, block.firstLine);
    m_last = std::max(m_last, block.lastLine + 1);
  }
  m_message->setText(m_blocks.empty() && atStart() && atEnd() ? i18n::tr("editing.formatted.empty") : std::string());
  relayout();
}

std::uint32_t MarkdownView::lineAfter(std::size_t item) const {
  const auto& items = m_parts.items;
  for (auto next = item + 1; next < items.size(); ++next) {
    if (items[next].line > items[item].line) {
      return items[next].line;
    }
  }
  return std::max(items[item].line + 1, std::min(m_last, m_text.rows().lineCount));
}

double MarkdownView::lineOf(std::size_t item, double part) const {
  const double first = item == 0 && atStart() ? 0 : m_parts.items[item].line;
  return first + (std::clamp(part, 0.0, 1.0) * (lineAfter(item) - first));
}

std::uint32_t MarkdownView::topLine() const {
  return static_cast<std::uint32_t>(std::max(0.0, m_goal.value_or(m_topLine)));
}

void MarkdownView::scrollBy(double by) {
  if (std::isfinite(by) && by != 0) {
    m_into += by;
    m_moved = true;
    m_goal.reset();
    m_barOffset.reset();
    relayout();
  }
}

void MarkdownView::scrollToLine(std::uint32_t line) {
  m_moved = true;
  m_goal = line;
  m_barOffset.reset();
  relayout();
}

void MarkdownView::place(Renderer& renderer) {
  const auto& items = m_parts.items;
  const auto lines = m_text.rows().lineCount;
  if (m_goal) {
    const auto line = static_cast<std::uint32_t>(std::clamp(*m_goal, 0.0, static_cast<double>(lines)));
    const bool here = m_revision && ((line >= m_first && line < m_last) || (line >= lines && atEnd()));
    if (!here) {
      ask(line, line);
    } else {
      m_top = m_parts.at(line);
      m_into = 0;
      const double span = items.empty() ? 1 : lineAfter(m_top) - items[m_top].line;
      m_intoPart = items.empty() ? 0 : std::clamp((*m_goal - items[m_top].line) / span, 0.0, 1.0);
      m_goal.reset();
    }
  }
  if (items.empty()) {
    if (m_revision != m_text.revision()) {
      ask(m_first, m_last);
    } else if (!atStart() || !atEnd()) {
      askFurther(m_first, m_last);
    }
    return;
  }
  const auto high = [&](std::size_t item) { return static_cast<double>(row(renderer, item).height); };
  if (m_intoPart > 0) {
    m_into = m_intoPart * high(m_top);
    m_intoPart = 0;
  }
  // From here the way to what is at the top is only as long as the scroll was.
  while (m_top + 1 < items.size() && m_into >= high(m_top)) {
    m_into -= high(m_top++);
  }
  while (m_into < 0 && m_top > 0) {
    m_into += high(--m_top);
  }
  m_into = std::max(m_into, 0.0);
  double y = -m_into;
  std::size_t end = m_top;
  while (end < items.size() && y < m_viewHeight) {
    y += high(end++);
  }
  const bool filled = y >= m_viewHeight;
  if (!filled) {
    // The last one stands at the bottom.
    m_into -= m_viewHeight - y;
    while (m_into < 0 && m_top > 0) {
      m_into += high(--m_top);
    }
    m_into = std::max(m_into, 0.0);
  }
  y = -m_into;
  for (auto item = m_top; item < end; ++item) {
    auto& shown = row(renderer, item);
    shown.y = static_cast<float>(y);
    y += shown.height;
  }
  std::erase_if(m_rows, [&](auto& known) {
    const bool gone = known.first < m_top || known.first >= end;
    if (gone) {
      dropRow(known.second);
    }
    return gone;
  });
  std::erase_if(m_columns, [&](const auto& known) {
    return known.first < items[m_top].block || known.first > items[end - 1].block;
  });
  const auto& last = m_rows.at(end - 1);
  m_topLine = lineOf(m_top, m_into / std::max(1.0, high(m_top)));
  m_bottomLine = lineOf(end - 1, last.height > 0 ? (m_viewHeight - last.y) / last.height : 1);

  const auto from = items[m_top].line;
  const auto to = lineAfter(end - 1);
  const bool before = m_first > 0 && (from < m_first + kSpareLines || (m_top == 0 && m_into == 0));
  const bool after = !atEnd() && (!filled || to + kSpareLines > m_last);
  if (m_revision != m_text.revision()) {
    ask(from, to);
  } else if ((after && !filled) || (before && m_top == 0)) {
    askFurther(from, to);
  } else if (before || after) {
    m_beside = m_waiting ? m_beside : kLinesBeside;
    ask(from, to);
  }
}

void MarkdownView::placeBar(Renderer& renderer) {
  const double lines = m_text.rows().lineCount;
  const double inView = m_bottomLine - m_topLine;
  const bool shown = !m_parts.items.empty() && (m_topLine > 0 || !atEnd() || m_bottomLine < lines);
  m_bar->setVisible(shown);
  if (!shown) {
    return;
  }
  // The part above the view of what is not in it: 0 at the start and 1 at the end, however high the parts are.
  const double beside = m_topLine + std::max(0.0, lines - m_bottomLine);
  const double most = (lines - inView) * kLineEstimate * m_textSize;
  const auto offset = static_cast<float>(beside > 0 ? m_topLine / beside * most : 0);
  constexpr float kThickness = Style::scrollbarWidth;
  m_bar->update(m_viewHeight, m_viewHeight + static_cast<float>(most), m_barOffset.value_or(offset));
  m_bar->arrange(renderer, {m_viewWidth - kThickness, 0, kThickness, m_viewHeight});
}

void MarkdownView::doLayout(Renderer& renderer) {
  if (!visible()) {
    return;
  }
  m_renderer = &renderer;
  const float scale = renderer.renderScale() > 0 ? renderer.renderScale() : 1;
  if (width() != m_viewWidth || scale != m_scale || renderer.textMetricsGeneration() != m_metrics) {
    keepPart();
    m_viewWidth = width();
    m_scale = scale;
    m_metrics = renderer.textMetricsGeneration();
    dropRows();
  }
  m_viewHeight = height();
  m_background->setFrameSize(m_viewWidth, m_viewHeight);
  m_layer->setFrameSize(m_viewWidth, m_viewHeight);
  m_batch->setFrameSize(m_viewWidth, m_viewHeight);
  m_area->setFrameSize(m_viewWidth, m_viewHeight);
  if (m_viewWidth <= 0 || m_viewHeight <= 0) {
    return;
  }
  if (m_painter.setFont(renderer.textureManager(), m_textSize * kCodeScale, m_scale)) {
    dropRows();
  }
  place(renderer);
  drawShapes();
  placeBar(renderer);
  const bool says = m_parts.items.empty() && !m_message->text().empty();
  m_message->setVisible(says);
  if (says) {
    const float wide = std::max(1.0F, m_viewWidth - (4 * Style::spaceMd));
    m_message->setFontSize(fontSize(m_textSize));
    m_message->setMaxWidth(wide);
    m_message->setTextAlign(TextAlign::Center);
    m_message->measure(renderer);
    m_message->setPosition((m_viewWidth - m_message->width()) / 2, 2 * Style::spaceMd);
  }
  if (m_pointer) {
    hover(m_pointer);
  }
  m_dirty = false;
  if (m_painter.missing()) {
    needFrame();
  }
}

bool MarkdownView::settled() const {
  return !visible()
      || ((m_revision == m_text.revision() || m_refused == m_text.revision())
          && !m_waiting
          && !m_goal
          && !m_dirty
          && !m_painter.missing()
          && m_text.settled());
}

std::size_t MarkdownView::shownNodes() const { return m_layer->children().size() - 1; }

std::optional<LayoutRect> MarkdownView::lineRect(std::uint32_t line) const {
  for (const auto& [item, row] : m_rows) {
    if (m_parts.items[item].line == line) {
      return LayoutRect{.x = row.left, .y = row.y + row.gap, .width = m_viewWidth - row.left, .height = row.high};
    }
  }
  return std::nullopt;
}

void MarkdownView::doInvalidateGpuResources(Renderer& /*renderer*/) {
  m_painter.forget();
  relayout();
}

bool MarkdownView::key(const InputArea::KeyData& key) {
  if (!visible() || !key.pressed || KeySymbol::isModifier(key.sym)) {
    return false;
  }
  if ((key.modifiers & (KeyMod::Alt | KeyMod::Super)) != 0) {
    return false;
  }
  const auto sym = key.sym;
  const bool ctrl = (key.modifiers & KeyMod::Ctrl) != 0;
  const bool shift = (key.modifiers & KeyMod::Shift) != 0;
  const double page = std::max(m_viewHeight - (kPageRest * m_textSize), m_textSize);
  if (ctrl && !shift && letter(sym, "s")) {
    if (hooks.saveRequested) {
      hooks.saveRequested();
    }
  } else if ((!ctrl && !shift && KeySymbol::isEscape(sym)) || (ctrl && shift && letter(sym, "m"))) {
    if (hooks.closed) {
      hooks.closed();
    }
  } else if (KeySymbol::isHome(sym)) {
    scrollToLine(0);
  } else if (KeySymbol::isEnd(sym)) {
    scrollToLine(m_text.rows().lineCount);
  } else if (!ctrl && (KeySymbol::isUp(sym) || KeySymbol::isDown(sym))) {
    scrollBy((KeySymbol::isUp(sym) ? -kLineStep : kLineStep) * m_textSize);
  } else if (!ctrl && (KeySymbol::isPageUp(sym) || KeySymbol::isPageDown(sym))) {
    scrollBy(KeySymbol::isPageUp(sym) ? -page : page);
  } else if (!ctrl && sym == XKB_KEY_space) {
    scrollBy(shift ? -page : page);
  } else {
    // The page would take them for the file list or the location bar.
    return !ctrl || letter(sym, "acfhvxyz/[]");
  }
  return true;
}

void MarkdownView::wirePointer() {
  m_area->setFocusable(true);
  m_area->setRetainsFocusOnPointerRelease(true); // the keys go on scrolling after a click
  m_area->setAcceptedButtons(InputArea::buttonMask(BTN_LEFT));
  m_area->setOnAxisHandler([this](const InputArea::PointerData& pointer) {
    if (!visible() || pointer.axis != WL_POINTER_AXIS_VERTICAL_SCROLL) {
      return false;
    }
    scrollBy(pointer.scrollDelta(Style::scrollWheelStep));
    return m_bar->visible();
  });
  const auto moved = [this](const InputArea::PointerData& pointer) {
    hover(std::pair{pointer.localX, pointer.localY});
  };
  m_area->setOnEnter(moved);
  m_area->setOnMotion(moved);
  m_area->setOnLeave([this] { hover(std::nullopt); });
  m_area->setOnPress([this](const InputArea::PointerData& pointer) {
    if (pointer.pressed) {
      m_pressed = linkAt(pointer.localX, pointer.localY).value_or(std::string());
    }
  });
  m_area->setOnClick([this](const InputArea::PointerData& pointer) {
    const auto pressed = std::exchange(m_pressed, {});
    // A press that was moved to another place, or whose link changed meanwhile, opens nothing.
    if (!pressed.empty() && linkAt(pointer.localX, pointer.localY) == pressed && hooks.linkOpened) {
      hooks.linkOpened(pressed);
    }
  });
  m_area->setOnKeyDown([this](const InputArea::KeyData& data) { (void)key(data); });
}

const MarkdownView::Text* MarkdownView::textAt(float x, float y) const {
  for (const auto& [item, row] : m_rows) {
    if (y < row.y || y >= row.y + row.height) {
      continue;
    }
    for (const auto& text : row.texts) {
      const auto& at = text.at;
      if (x >= at.x && x < at.x + at.width && y >= row.y + at.y && y < row.y + at.y + at.height) {
        return &text;
      }
    }
  }
  return nullptr;
}

std::optional<std::string> MarkdownView::linkAt(float x, float y) {
  auto link = findLink(x, y);
  return link ? std::optional(std::move(link->address)) : std::nullopt;
}

std::optional<MarkdownView::Link> MarkdownView::findLink(float x, float y) {
  const auto* text = textAt(x, y);
  if (text == nullptr || text->links.empty() || m_renderer == nullptr) {
    return std::nullopt;
  }
  const auto& node = *text->node;
  if (m_hitText != text) {
    m_hit = m_renderer->makeTextSelectionLayout(
        node.text(), node.fontSize(), node.font(), node.maxWidth(), node.maxLines(), node.textAlign(), node.ellipsize(),
        node.useMarkup()
    );
    m_hitText = text;
  }
  if (!m_hit) {
    return std::nullopt;
  }
  for (const auto& link : text->links) {
    // Where the text is, not the nearest character: beside the end of a line there is no link.
    for (const auto& rect : m_hit->rects(link.start, link.end)) {
      const float left = node.x() + rect.x;
      const float top = node.y() + rect.y;
      if (x >= left && x < left + rect.width && y >= top && y < top + rect.height) {
        return Link{.address = link.address, .at = {.x = left, .y = top, .width = rect.width, .height = rect.height}};
      }
    }
  }
  return std::nullopt;
}

void MarkdownView::hover(std::optional<std::pair<float, float>> at) {
  m_pointer = at;
  const auto link = at ? findLink(at->first, at->second) : std::nullopt;
  m_area->setCursorShape(link ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
  if (!link) {
    if (m_area->hasTooltip()) {
      m_area->clearTooltip();
    }
    return;
  }
  // Where a link leads can be read before it is followed.
  const auto content = m_area->tooltipContent();
  const auto* const told = std::get_if<std::string>(&content);
  if (told == nullptr || *told != link->address) {
    m_area->setTooltipAnchorInsets({
        .top = link->at.y,
        .right = m_area->width() - link->at.x - link->at.width,
        .bottom = m_area->height() - link->at.y - link->at.height,
        .left = link->at.x,
    });
    m_area->setTooltip(link->address);
  }
}
