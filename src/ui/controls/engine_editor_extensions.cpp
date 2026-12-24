#include "core/deferred_call.h"
#include "incant/line_places.h"
#include "ui/change_colors.h"
#include "ui/controls/engine_editor_extras.h"
#include "ui/controls/glyph_batch_node.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <cmath>
#include <utility>

// What applications add: events, commands, marks on the text and beside it, and elements between the lines.
namespace {
  namespace incant = luciole::incant;
  namespace request = luciole::incant::request;

  constexpr double kUnderline = 1.5;   // logical pixels, and so are the next
  constexpr double kBarWidth = 3;      // beside the line numbers
  constexpr double kMissingHeight = 4; // where lines are missing
  constexpr double kMissingWidth = 9;
  constexpr std::uint32_t kGapBeside = 2; // cells between a line and what stands after it

  Color colorOf(EditorMarkKind kind) {
    switch (kind) {
    case EditorMarkKind::Added:
      return colorForRole(luciole::addedRole());
    case EditorMarkKind::Changed:
      return colorForRole(luciole::changedRole());
    case EditorMarkKind::Removed:
    case EditorMarkKind::Error:
      return colorForRole(ColorRole::Error);
    case EditorMarkKind::Warning:
      return luciole::warningColor();
    case EditorMarkKind::Note:
      break;
    }
    return colorForRole(ColorRole::OnSurfaceVariant);
  }

  std::uint32_t lower(std::uint32_t sym) { return sym >= 'A' && sym <= 'Z' ? sym + ('a' - 'A') : sym; }

  bool pressed(const KeyChord& chord, const InputArea::KeyData& key) {
    constexpr auto kHeld = KeyMod::Ctrl | KeyMod::Alt | KeyMod::Shift | KeyMod::Super;
    return chord.sym != 0
        && !isTextKeyChord(chord)
        && lower(chord.sym) == lower(key.sym)
        && chord.modifiers == (key.modifiers & kHeld);
  }

  bool mayRun(const EditorKeyCommand& added) { return added.mayRun ? added.mayRun() : added.command.enabled; }

  // As the editor's own shortcuts are written, without room around the plus.
  std::optional<std::string> shortcutOf(const EditorKeyCommand& added) {
    if (added.command.shortcut || added.key.sym == 0) {
      return added.command.shortcut;
    }
    auto label = keyChordDisplayLabel(added.key);
    std::erase(label, ' ');
    return label;
  }

  std::uint32_t endOf(const incant::Row& row) { return row.position + static_cast<std::uint32_t>(row.text.size()); }
} // namespace

std::shared_ptr<EngineEditorView::Extras::Added> EngineEditorView::Extras::find(std::uint32_t extension) const {
  const auto found = std::ranges::find(added, extension, [](const auto& one) { return one->id; });
  return found == added.end() ? nullptr : *found;
}

const EngineEditorView::Extras::Shown* EngineEditorView::Extras::shown(const incant::Mark& mark) const {
  const auto owner = find(mark.layer / 2);
  if (!owner) {
    return nullptr;
  }
  const auto& marks = mark.layer % 2 == 0 ? owner->texts : owner->lines;
  return mark.id < marks.size() ? &marks[mark.id] : nullptr;
}

EngineEditorView::Extras& EngineEditorView::extras() {
  if (!m_extras) {
    m_extras = std::make_unique<Extras>();
  }
  return *m_extras;
}

std::uint32_t EngineEditorView::extend(EditorExtension extension) {
  auto& all = extras();
  const auto id = ++all.lastId;
  auto added = std::make_shared<Extras::Added>();
  added->id = id;
  added->what = std::move(extension);
  all.added.push_back(added);
  all.selections = rows().selections;
  if (all.opened || m_text.heard() > 0) {
    all.opened = true;
    if (added->what.opened) {
      DeferredCall::callLater([this, alive = std::weak_ptr<int>(m_alive), id] {
        if (!alive.expired()) {
          tell([id](const Extras::Added& one) {
            if (one.id == id) {
              one.what.opened();
            }
          });
        }
      });
    }
  }
  return id;
}

void EngineEditorView::retract(std::uint32_t extension) {
  const auto gone = m_extras ? m_extras->find(extension) : nullptr;
  if (!gone) {
    return;
  }
  std::erase(m_extras->added, gone);
  if (!gone->texts.empty()) {
    m_text.mark(Extras::textLayer(extension), {});
  }
  if (!gone->lines.empty()) {
    m_text.mark(Extras::lineLayer(extension), {});
  }
  std::vector<std::uint32_t> elements;
  for (const auto& element : m_extras->elements) {
    if (element.owner == extension) {
      elements.push_back(element.id);
    }
  }
  std::ranges::for_each(elements, [this](auto id) { removeElement(id); });
}

template <typename Call> void EngineEditorView::tell(Call call) {
  if (!m_extras) {
    return;
  }
  // One that is called may take itself or others away, or the whole view.
  const std::weak_ptr<int> alive = m_alive;
  const auto all = m_extras->added;
  for (const auto& one : all) {
    if (alive.expired()) {
      return;
    }
    if (std::ranges::contains(m_extras->added, one)) {
      call(*one);
    }
  }
}

void EngineEditorView::tellHeard(Cause cause) {
  if (!m_extras) {
    return;
  }
  const std::weak_ptr<int> alive = m_alive;
  if (m_extras->anchors) {
    m_extras->anchors->heard();
  }
  if (!std::exchange(m_extras->opened, true)) {
    tell([](const auto& one) {
      if (one.what.opened) {
        one.what.opened();
      }
    });
  }
  if (cause == Cause::Edit && !alive.expired()) {
    tell([revision = m_text.revision()](const auto& one) {
      if (one.what.changed) {
        one.what.changed(revision);
      }
    });
  }
  if (cause != Cause::Look && !alive.expired() && m_extras->selections != rows().selections) {
    m_extras->selections = rows().selections;
    tell([](const auto& one) {
      if (one.what.selectionChanged) {
        one.what.selectionChanged();
      }
    });
  }
}

void EngineEditorView::tellSaved() {
  tell([](const auto& one) {
    if (one.what.saved) {
      one.what.saved();
    }
  });
}

void EngineEditorView::tellClosed() {
  tell([](const auto& one) {
    if (one.what.closed) {
      one.what.closed();
    }
  });
  while (m_extras && !m_extras->added.empty()) {
    retract(m_extras->added.back()->id);
  }
}

bool EngineEditorView::extensionKey(const InputArea::KeyData& key) {
  if (!m_extras) {
    return false;
  }
  for (const auto& one : m_extras->added) {
    const auto found =
        std::ranges::find_if(one->what.commands, [&](const auto& added) { return pressed(added.key, key); });
    if (found == one->what.commands.end()) {
      continue;
    }
    const auto keep = one; // the command may take it away
    if (mayRun(*found) && found->command.run) {
      const auto run = found->command.run;
      run();
    }
    return true;
  }
  return false;
}

void EngineEditorView::addExtensionCommands(
    std::vector<std::vector<EditorCommand>>& groups, std::uint32_t position
) const {
  if (!m_extras) {
    return;
  }
  for (const auto& one : m_extras->added) {
    if (one->what.actions) {
      if (auto actions = one->what.actions(position); !actions.empty()) {
        groups.push_back(std::move(actions));
      }
    }
    std::vector<EditorCommand> group;
    for (const auto& added : one->what.commands) {
      group.push_back(added.command);
      group.back().shortcut = shortcutOf(added);
      group.back().enabled = mayRun(added);
    }
    if (!group.empty()) {
      groups.push_back(std::move(group));
    }
  }
}

bool EngineEditorView::setMarks(std::uint32_t extension, std::uint64_t revision, std::vector<EditorMark> marks) {
  const auto owner = m_extras ? m_extras->find(extension) : nullptr;
  if (!owner || revision != m_text.revision() || m_text.closed()) {
    return false;
  }
  std::vector<incant::Mark> sent;
  sent.reserve(marks.size());
  owner->texts.clear();
  owner->texts.reserve(marks.size());
  for (auto& mark : marks) {
    sent.push_back({.start = mark.start, .end = mark.end, .id = static_cast<std::uint32_t>(sent.size())});
    owner->texts.push_back({.shape = Extras::Shape::Text, .kind = mark.kind, .message = std::move(mark.message)});
  }
  m_text.mark(Extras::textLayer(extension), sent);
  return true;
}

bool EngineEditorView::setLineMarks(
    std::uint32_t extension, std::uint64_t revision, std::vector<EditorLineMark> marks
) {
  const auto owner = m_extras ? m_extras->find(extension) : nullptr;
  if (!owner || revision != m_text.revision() || m_text.closed()) {
    return false;
  }
  std::vector<request::LineRange> lines;
  std::vector<Extras::Shown> shown;
  lines.reserve(marks.size());
  shown.reserve(marks.size());
  for (auto& mark : marks) {
    using enum Extras::Shape;
    lines.push_back({.firstLine = mark.first, .lineCount = mark.count});
    shown.push_back({
        .shape = mark.count > 0             ? Lines
            : mark.first < rows().lineCount ? Before
                                            : After,
        .kind = mark.kind,
        .message = std::move(mark.message),
    });
  }
  whenSettled([this, revision, extension, lines = std::move(lines), shown = std::move(shown)] mutable {
    if (revision != m_text.revision()) {
      return;
    }
    const auto put = [this, alive = std::weak_ptr<int>(m_alive), extension,
                      shown = std::move(shown)](std::optional<std::vector<incant::Stretch>> stretches) mutable {
      const auto to = alive.expired() || !stretches ? nullptr : m_extras->find(extension);
      if (!to || (stretches->empty() && to->lines.empty())) {
        return;
      }
      std::vector<incant::Mark> sent;
      sent.reserve(stretches->size());
      for (const auto& [start, end] : *stretches) {
        sent.push_back({.start = start, .end = end, .id = static_cast<std::uint32_t>(sent.size())});
      }
      to->lines = std::move(shown);
      m_text.mark(Extras::lineLayer(extension), sent);
    };
    incant::askStretches(m_text, std::move(lines), std::move(put));
  });
  return true;
}

void EngineEditorView::addMarks(LineRange lines) {
  if (!m_extras || rows().marks.empty()) {
    return;
  }
  const auto& known = rows();
  const double thick = std::max(1.0, std::round(kUnderline * m_scale));
  for (const auto& mark : known.marks) {
    const auto* const shown = m_extras->shown(mark);
    if (shown == nullptr || shown->shape != Extras::Shape::Text) {
      continue;
    }
    const auto color = colorOf(shown->kind);
    for (auto line = std::max(lines.first, lineHolding(mark.start)); line < lines.last; ++line) {
      const auto index = rowOf(line);
      if (!index) {
        continue;
      }
      const auto& row = known.rows[*index];
      if (row.position > mark.end) {
        break;
      }
      const auto cells = shownRow(*index).cells;
      const auto from = cells.columnAt(std::max(mark.start, row.position) - row.position);
      const auto to = cells.columnAt(std::min(mark.end, endOf(row)) - row.position);
      // A mark on no text still shows where it is.
      const auto width = mark.start == mark.end ? 1 : to - from;
      m_textBatch->addRect(
          margin() - m_shownLeft + (static_cast<double>(from) * cellWidth()), lineTop(line) + cellHeight() - thick,
          static_cast<double>(width) * cellWidth(), thick, color
      );
    }
  }
}

void EngineEditorView::addLineMarks(LineRange lines) {
  if (!m_extras) {
    return;
  }
  const double width = std::round(kBarWidth * m_scale);
  const double high = std::max(2.0, std::round(kMissingHeight * m_scale));
  for (const auto& mark : rows().marks) {
    using enum Extras::Shape;
    const auto* const shown = m_extras->shown(mark);
    if (shown == nullptr || shown->shape == Text) {
      continue;
    }
    const auto color = colorOf(shown->kind);
    for (auto line = std::max(lines.first, lineHolding(mark.start)); line < lines.last; ++line) {
      const auto index = rowOf(line);
      if (!index) {
        continue;
      }
      if (rows().rows[*index].position > mark.end) {
        break;
      }
      const double top = lineTop(line);
      if (shown->shape == Lines) {
        m_gutterBatch->addRect(0, top, width, cellHeight(), color);
      } else {
        const double y = shown->shape == Before ? top - std::floor(high / 2) : top + cellHeight() - high;
        m_gutterBatch->addRect(0, y, std::round(kMissingWidth * m_scale), high, color);
        break;
      }
    }
  }
}

std::uint32_t EngineEditorView::lineHolding(std::uint32_t position) const {
  const auto& known = rows();
  const auto after = std::ranges::upper_bound(known.rows, position, {}, &incant::Row::position);
  return known.firstLine + static_cast<std::uint32_t>(std::max<std::ptrdiff_t>(1, after - known.rows.begin()) - 1);
}

void EngineEditorView::seekMark() {
  if (!m_extras) {
    return;
  }
  const Extras::Shown* found = nullptr;
  LayoutRect at;
  if (m_pointer && m_places == nullptr && m_measured == m_text.heard() && !rows().marks.empty()) {
    const auto [x, y] = *m_pointer;
    const auto line = lineAt(y);
    const auto index = rowOf(line);
    const double top = lineTop(line);
    const bool gutterSide = x * m_scale < gutter();
    const bool inside = index && y * m_scale >= top && y * m_scale < top + cellHeight();
    const double column = columnAt(x);
    const bool onText = inside && !gutterSide && column >= 0 && column <= m_cells[*index].columns();
    const auto byte = onText ? rows().rows[*index].position + m_cells[*index].byteUnder(column) : 0U;
    for (const auto& mark : rows().marks) {
      const auto* const shown = inside ? m_extras->shown(mark) : nullptr;
      if (shown == nullptr || shown->message.empty()) {
        continue;
      }
      const auto& row = rows().rows[*index];
      const bool hit = shown->shape == Extras::Shape::Text
          ? onText && byte >= mark.start && byte < std::max(mark.end, mark.start + 1)
          : gutterSide && mark.start <= endOf(row) && mark.end >= row.position;
      if (!hit) {
        continue;
      }
      found = shown; // the one put there last lies over the others
      at = gutterSide ? LayoutRect{.x = 0, .y = 0, .width = static_cast<float>(gutter() / m_scale), .height = 0}
                      : cellRect(line, byte - row.position).value_or(LayoutRect{});
      at.y = static_cast<float>(top / m_scale);
      at.height = static_cast<float>(cellHeight() / m_scale);
    }
  }
  if (found == nullptr) {
    if (m_area->hasTooltip()) {
      m_area->clearTooltip();
    }
    return;
  }
  const auto content = m_area->tooltipContent();
  const auto* const told = std::get_if<std::string>(&content);
  if (told != nullptr && *told == found->message) {
    return; // it stays where it came up while the pointer moves along the mark
  }
  m_area->setTooltipAnchorInsets({
      .top = at.y,
      .right = m_area->width() - at.x - at.width,
      .bottom = m_area->height() - at.y - at.height,
      .left = at.x,
  });
  m_area->setTooltip(found->message);
}

std::uint32_t EngineEditorView::addElement(std::uint32_t extension, EditorElement element) {
  if (!m_extras || !m_extras->find(extension) || !element.node || element.line >= rows().lineCount || m_text.closed()) {
    return 0;
  }
  auto& all = *m_extras;
  const auto id = ++all.lastElement;
  auto slot = std::make_unique<InputArea>();
  slot->setVisible(false);
  slot->setClipChildren(true);
  slot->setAcceptedButtons(0);
  slot->setOnAxisHandler([this](const InputArea::PointerData& pointer) { return wheel(pointer); });
  auto* const node = slot->addChild(std::move(element.node));
  // Over the text, and under the bars and the lists.
  const auto over = std::ranges::find(children(), static_cast<Node*>(m_area), [](const auto& c) { return c.get(); });
  auto* const placed =
      static_cast<InputArea*>(insertChildAt(static_cast<std::size_t>(over - children().begin()) + 1, std::move(slot)));
  all.elements.push_back({
      .id = id,
      .owner = extension,
      .place = element.place,
      .width = std::max(0.0F, element.width),
      .height = std::isfinite(element.height) ? std::max(0.0F, element.height) : 0.0F,
      .line = std::nullopt,
      .slot = placed,
      .node = node,
  });
  if (!all.anchors) {
    all.anchors.emplace(m_text, Extras::kElementLayer);
    all.anchors->onMoved = [this] { placeElements(); };
  }
  all.anchors->change([id, line = element.line](auto& anchors) {
    anchors.push_back({.id = id, .first = line, .last = line});
  });
  return id;
}

void EngineEditorView::removeElement(std::uint32_t element) {
  if (!m_extras) {
    return;
  }
  const auto found = std::ranges::find(m_extras->elements, element, &Extras::Element::id);
  if (found == m_extras->elements.end()) {
    return;
  }
  (void)removeChild(found->slot);
  m_extras->elements.erase(found);
  m_extras->anchors->change([element](auto& anchors) {
    std::erase_if(anchors, [element](const auto& anchor) { return anchor.id == element; });
  });
  makeRoom();
}

void EngineEditorView::placeElements() {
  for (auto& element : m_extras->elements) {
    const auto& anchors = m_extras->anchors->anchors();
    const auto at = std::ranges::find(anchors, element.id, &incant::LineAnchors::Anchor::id);
    element.line = at == anchors.end() ? std::nullopt : std::optional(at->first);
  }
  makeRoom();
}

void EngineEditorView::makeRoom() {
  auto& all = *m_extras;
  const double height = cellHeight();
  const auto top = lineUnder(m_top - margin());
  const double before = textTop(top);
  std::vector<luciole::editing::LineRows::Gap> gaps;
  for (const auto& element : all.elements) {
    if (element.line && element.place == EditorElement::Place::Below) {
      gaps.push_back({.line = *element.line, .height = std::round(element.height * m_scale)});
    }
  }
  all.rows.setGaps(std::move(gaps));
  all.rowsScale = m_scale;
  if (height > 0) {
    // What is at the top stays there.
    const double by = textTop(top) - before;
    m_top += by;
    m_shownTop += by;
  }
  m_dirty = true;
  markLayoutDirty();
  needFrame();
}

bool EngineEditorView::awaitsElements() {
  if (!m_extras || !m_extras->anchors) {
    return false;
  }
  auto& all = *m_extras;
  if (all.rowsScale != m_scale) {
    makeRoom();
  }
  if (all.anchors->settled() || m_text.closed()) {
    all.patience.stop();
    all.waitedEnough = false;
    return false;
  }
  if (!all.waitedEnough && !all.patience.active()) {
    all.patience.start(kPatience, [this] {
      m_extras->waitedEnough = true;
      needFrame();
    });
  }
  return !all.waitedEnough;
}

void EngineEditorView::layoutElements(Renderer& renderer) {
  if (!m_extras || m_extras->elements.empty() || cellHeight() == 0) {
    return;
  }
  const auto left = static_cast<float>(gutter() / m_scale);
  const auto lines = linesAt(m_shownTop);
  for (const auto& element : m_extras->elements) {
    const auto index = element.line ? rowOf(*element.line) : std::nullopt;
    const bool beside = element.place == EditorElement::Place::Beside;
    const bool near = element.line && *element.line >= lines.first && *element.line < lines.last;
    const bool inView = near && (!beside || (index && *index < m_cells.size()));
    element.slot->setVisible(inView);
    if (!inView) {
      continue;
    }
    LayoutRect at{
        .x = left,
        .y = static_cast<float>((lineTop(*element.line) + cellHeight()) / m_scale),
        .width = std::max(0.0F, m_viewportWidth - left),
        .height = element.height,
    };
    if (beside) {
      const auto columns = static_cast<double>(m_cells[*index].columns() + kGapBeside);
      at = {
          .x = static_cast<float>((gutter() + margin() - m_shownLeft + (columns * cellWidth())) / m_scale),
          .y = static_cast<float>(lineTop(*element.line) / m_scale),
          .width = element.width,
          .height = static_cast<float>(cellHeight() / m_scale),
      };
    }
    // The room of the text starts right of the line numbers.
    const float cut = std::max(0.0F, left - at.x);
    element.slot->setPosition(at.x + cut, at.y);
    element.slot->setFrameSize(std::max(0.0F, at.width - cut), at.height);
    element.node->arrange(renderer, {.x = -cut, .y = 0, .width = at.width, .height = at.height});
  }
}
