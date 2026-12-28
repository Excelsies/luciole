#include "core/deferred_call.h"
#include "incant/line_places.h"
#include "ui/change_colors.h"
#include "ui/controls/drop_later.h"
#include "ui/controls/engine_editor_extras.h"
#include "ui/controls/engine_editor_folds.h"
#include "ui/controls/engine_editor_wrap.h"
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
    sendMarks(Extras::textLayer(extension), {});
  }
  if (!gone->lines.empty()) {
    sendMarks(Extras::lineLayer(extension), {});
  }
  std::vector<std::uint32_t> elements;
  for (const auto& element : m_extras->elements) {
    if (element.owner == extension) {
      elements.push_back(element.id);
    }
  }
  std::ranges::for_each(elements, [this](auto id) { removeElement(id); });
}

template <typename Call> void EngineEditorView::tell(const Call& call) const {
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
    const auto keep = one; // what is called may take it away, or the whole view
    const std::weak_ptr<int> alive = m_alive;
    if (mayRun(*found) && !alive.expired() && m_extras->find(keep->id) && found->command.run) {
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
  tell([&, alive = std::weak_ptr<int>(m_alive)](const Extras::Added& one) {
    // One that is taken away while it is asked offers nothing and is asked no more.
    const auto gone = [&] { return alive.expired() || !m_extras->find(one.id); };
    auto actions = one.what.actions ? one.what.actions(position) : std::vector<EditorCommand>();
    std::vector<EditorCommand> group;
    for (const auto& added : one.what.commands) {
      if (gone()) {
        return;
      }
      group.push_back(added.command);
      group.back().shortcut = shortcutOf(added);
      group.back().enabled = mayRun(added);
    }
    if (gone()) {
      return;
    }
    for (auto* const offered : {&actions, &group}) {
      for (auto& command : *offered) {
        command.run = [this, alive = std::weak_ptr<int>(m_alive), run = std::move(command.run)] {
          if (!alive.expired() && run) {
            m_line->run([run](const Turn& /*turn*/) { run(); }); // which may ask line() for its turn
          }
        };
      }
      if (!offered->empty()) {
        groups.push_back(std::move(*offered));
      }
    }
  });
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
  sendMarks(Extras::textLayer(extension), sent);
  return true;
}

bool EngineEditorView::setLineMarks(
    std::uint32_t extension, std::uint64_t revision, std::vector<EditorLineMark> marks
) {
  const auto owner = m_extras ? m_extras->find(extension) : nullptr;
  if (!owner || revision != m_text.revision() || m_text.closed()) {
    return false;
  }
  // Which lines there are is known from the first rows on, and those may be on their way still.
  m_text.whenRows([this, alive = std::weak_ptr<int>(m_alive), revision, extension, marks = std::move(marks)] mutable {
    if (alive.expired() || revision != m_text.revision()) {
      return;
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
    const auto put = [this, alive, extension,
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
      sendMarks(Extras::lineLayer(extension), sent);
    };
    incant::askStretches(m_text, std::move(lines), std::move(put));
  });
  return true;
}

void EngineEditorView::sendMarks(std::uint32_t layer, const std::vector<incant::Mark>& marks) {
  m_text.mark(layer, marks);
  if (m_folds) {
    m_folds->wanted.clear(); // the rows below hidden lines are asked for again, with their marks
  }
}

template <typename Call> void EngineEditorView::eachMark(Call call) const {
  std::ranges::for_each(rows().marks, call);
  if (m_folds) {
    std::ranges::for_each(m_folds->marks, call);
  }
}

void EngineEditorView::addMarks(RowRange range) {
  if (!m_extras) {
    return;
  }
  const double thick = std::max(1.0, std::round(kUnderline * m_scale));
  eachMark([&](const incant::Mark& mark) {
    const auto* const shown = m_extras->shown(mark);
    if (shown == nullptr || shown->shape != Extras::Shape::Text) {
      return;
    }
    const auto color = colorOf(shown->kind);
    auto number = std::max(range.first, rowShownHolding(mark.start));
    for (; number < range.last; number = nextShown(number)) {
      const auto index = indexOf(number);
      if (!index) {
        continue;
      }
      const auto& row = rowAt(*index);
      if (row.position > mark.end || (row.goneOn && row.position == mark.end && mark.start < mark.end)) {
        break;
      }
      const auto cells = shownRow(*index).cells;
      const auto from = cells.columnAt(std::max(mark.start, row.position) - row.position);
      const auto to = cells.columnAt(std::min(mark.end, endOf(row)) - row.position);
      // A mark on no text still shows where it is.
      const auto width = mark.start == mark.end ? 1 : to - from;
      m_textBatch->addRect(
          originOf(*index) + (static_cast<double>(from) * cellWidth()), rowTop(number) + cellHeight() - thick,
          static_cast<double>(width) * cellWidth(), thick, color
      );
    }
  });
}

void EngineEditorView::addLineMarks(RowRange range) {
  if (!m_extras) {
    return;
  }
  const double width = std::round(kBarWidth * m_scale);
  const double high = std::max(2.0, std::round(kMissingHeight * m_scale));
  eachMark([&](const incant::Mark& mark) {
    using enum Extras::Shape;
    const auto* const shown = m_extras->shown(mark);
    if (shown == nullptr || shown->shape == Text) {
      return;
    }
    const auto color = colorOf(shown->kind);
    auto number = std::max(range.first, rowShownHolding(mark.start));
    for (; number < range.last; number = nextShown(number)) {
      const auto index = indexOf(number);
      if (!index) {
        continue;
      }
      const auto& row = rowAt(*index);
      if (row.position > mark.end || (shown->shape == Before && row.goneOn)) {
        break;
      }
      const double top = rowTop(number);
      if (shown->shape == Lines) {
        m_gutterBatch->addRect(0, top, width, cellHeight(), color);
      } else if (shown->shape == Before || !row.goesOn) {
        const double y = shown->shape == Before ? top - std::floor(high / 2) : top + cellHeight() - high;
        m_gutterBatch->addRect(0, y, std::round(kMissingWidth * m_scale), high, color);
        break;
      }
    }
  });
}

std::uint32_t EngineEditorView::rowShownHolding(std::uint32_t position) const {
  const auto index = indexHolding(position);
  const auto number = index ? numberOf(*index) : rows().firstRow;
  // Hidden lines are after the row of the line that stays, or rows themselves.
  const bool past = m_lineRows.hidden(number) || (laidOut() && index && position > endOf(rowAt(*index)));
  return past ? nextShown(number) : number;
}

void EngineEditorView::seekMark() {
  if (!m_extras) {
    return;
  }
  const Extras::Shown* found = nullptr;
  LayoutRect at;
  if (m_pointer && m_places == nullptr && m_measured == m_text.heard()) {
    const auto [x, y] = *m_pointer;
    const auto number = rowAtHeight(y);
    const auto index = indexOf(number);
    const double top = rowTop(number);
    const bool gutterSide = x * m_scale < gutter();
    const bool inside = index && y * m_scale >= top && y * m_scale < top + cellHeight();
    const double column = columnAt(x);
    const bool onText = inside && !gutterSide && column >= 0 && column <= cellsAt(*index).columns();
    const auto byte = onText ? rowAt(*index).position + cellsAt(*index).byteUnder(column) : 0U;
    eachMark([&](const incant::Mark& mark) {
      const auto* const shown = inside ? m_extras->shown(mark) : nullptr;
      if (shown == nullptr || shown->message.empty()) {
        return;
      }
      const auto& row = rowAt(*index);
      const bool hit = shown->shape == Extras::Shape::Text
          ? onText && byte >= mark.start && byte < std::max(mark.end, mark.start + 1)
          : gutterSide && mark.start <= endOf(row) && mark.end >= row.position;
      if (!hit) {
        return;
      }
      found = shown; // the one put there last lies over the others
      at = gutterSide ? LayoutRect{.x = 0, .y = 0, .width = static_cast<float>(gutter() / m_scale), .height = 0}
                      : rectAt(*index, byte - row.position).value_or(LayoutRect{});
      at.y = static_cast<float>(top / m_scale);
      at.height = static_cast<float>(cellHeight() / m_scale);
    });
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
  // What is in it may be what is calling, so it goes once it has returned.
  found->slot->setOnAxisHandler({});
  luciole::dropLater(removeChild(found->slot));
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
  m_extras->rowsScale = m_scale;
  rearrange([this] { m_lineRows.setGaps(gaps()); });
}

void EngineEditorView::layoutElements(Renderer& renderer) {
  if (!m_extras || m_extras->elements.empty() || cellHeight() == 0) {
    return;
  }
  const auto left = static_cast<float>(gutter() / m_scale);
  const auto range = rowsAt(m_shownTop);
  // To lay one out runs code of the application, which may take elements away. Those left are in the order of their
  // ids.
  const auto last = m_extras->lastElement; // one it adds comes with the next frame
  std::uint32_t done = 0;
  while (done < last) {
    const auto next = std::ranges::upper_bound(m_extras->elements, done, {}, &Extras::Element::id);
    if (next == m_extras->elements.end() || next->id > last) {
      break;
    }
    const auto element = *next;
    done = element.id;
    // The row its line ends in.
    const auto row = element.line ? lastRowOf(*element.line) : std::nullopt;
    const auto index = row ? indexOf(*row) : std::nullopt;
    const bool beside = element.place == EditorElement::Place::Beside;
    const bool near = row && *row >= range.first && *row < range.last;
    // A layout makes room for only so many. The others are not shown, as they would cover the rows below.
    const auto fits = [&] {
      return beside ? index && hasCells(*index)
                    : !laidOut() || std::ranges::contains(m_wrap->shown.listedFor, element.id);
    };
    const bool inView = near && fits();
    element.slot->setVisible(inView);
    if (!inView) {
      continue;
    }
    LayoutRect at{
        .x = left,
        .y = static_cast<float>((rowTop(*row) + cellHeight()) / m_scale),
        .width = std::max(0.0F, m_viewportWidth - left),
        .height = element.height,
    };
    if (beside) {
      const auto columns = static_cast<double>(cellsAt(*index).columns() + kGapBeside);
      at = {
          .x = static_cast<float>((gutter() + originOf(*index) + (columns * cellWidth())) / m_scale),
          .y = static_cast<float>(rowTop(*row) / m_scale),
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
