#include "ui/controls/place_list.h"

#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "fs/name_matching.h"
#include "ui/color_mix.h"
#include "ui/controls/box.h"
#include "ui/controls/glyph.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <numeric>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>

namespace luciole {
  namespace {
    constexpr float kPadding = 6;
    constexpr float kRowHeight = 24;
    constexpr float kFieldHeight = 26;
    constexpr float kFontSize = 12;
    constexpr float kRadius = 8;
    constexpr float kGap = 10;
    constexpr float kCheckSize = 16;
    constexpr float kIndent = 12; // of the lines under a heading
    constexpr float kFolderSize = 11;
    constexpr float kLeastFolder = 24;              // in less room a folder says nothing
    constexpr ColorRole kBand = ColorRole::Surface; // behind a heading

    // A heading's path as the file's name and its folder.
    std::pair<std::string_view, std::string_view> nameAndFolder(std::string_view path) {
      const auto slash = path.rfind('/');
      if (slash == std::string_view::npos || slash + 1 == path.size()) {
        return {path, {}};
      }
      return {path.substr(slash + 1), path.substr(0, slash)};
    }

    std::string_view withoutIndent(std::string_view line) {
      line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
      return line;
    }

    std::string_view checkGlyph(PlaceList::Check check) {
      using enum PlaceList::Check;
      return check == On ? "square-check" : check == Some ? "square-minus" : "square";
    }

    Label* labelIn(Node& parent, ColorRole color) {
      auto* label = static_cast<Label*>(parent.addChild(std::make_unique<Label>()));
      label->setFontSize(kFontSize);
      label->setMaxLines(1);
      label->setColor(colorSpecFromRole(color));
      return label;
    }

    void placeIn(Label& label, Renderer& renderer, float x, float y, float width) {
      label.setMaxWidth(std::max(0.0F, width));
      label.measure(renderer);
      label.setPosition(x, std::round(y + ((kRowHeight - label.height()) / 2)));
    }
  } // namespace

  PlaceList::PlaceList(const std::string& title, std::vector<Item> items)
      : PlaceList(title, std::min(items.size(), kMostRows)) {
    append(std::move(items));
  }

  PlaceList::PlaceList(const std::string& title, std::size_t rows) : m_fits(rows) {
    m_background = static_cast<Box*>(addChild(std::make_unique<Box>()));
    m_background->setFill(colorSpecFromRole(ColorRole::SurfaceContainerHigh));
    m_background->setBorder(colorSpecFromRole(ColorRole::OutlineVariant), 1);
    m_background->setRadius(kRadius);
    m_title = labelIn(*this, ColorRole::OnSurfaceVariant);
    m_title->setText(title);
    for (std::size_t i = 0; i < rows; ++i) {
      Row row;
      row.back = static_cast<Box*>(addChild(std::make_unique<Box>()));
      row.where = labelIn(*this, ColorRole::OnSurfaceVariant);
      row.text = labelIn(*this, ColorRole::OnSurface);
      m_rows.push_back(row);
    }
    m_area = static_cast<InputArea*>(addChild(std::make_unique<InputArea>()));
    m_area->setOnMotion([this](const InputArea::PointerData& pointer) {
      if (const auto at = shownAt(pointer.localY); at < shownCount() && selectable(at)) {
        selectShown(at);
      }
    });
    m_area->setOnClick([this](const InputArea::PointerData& pointer) {
      const auto at = shownAt(pointer.localY);
      if (at < shownCount() && !toggle(at) && choosable(at) && onChosen) {
        onChosen(itemOf(at));
      }
    });
    m_area->setOnAxisHandler([this](const InputArea::PointerData& pointer) {
      const float steps = pointer.scrollSteps();
      const auto most = shownCount() - std::min(rowsShown(), shownCount());
      const auto wanted = static_cast<double>(m_first) + std::round(steps);
      m_first = static_cast<std::size_t>(std::clamp(wanted, 0.0, static_cast<double>(most)));
      fill();
      return true;
    });
    m_paletteConn = paletteChanged().connect([this] { fill(); });
    fill();
  }

  const std::string& PlaceList::title() const { return m_title->text(); }

  void PlaceList::setTitle(const std::string& title) {
    m_title->setText(title);
    markLayoutDirty();
  }

  InputArea& PlaceList::filterBy(const std::string& placeholder) {
    m_filter = static_cast<Input*>(addChild(std::make_unique<Input>()));
    m_filter->setPlaceholder(placeholder);
    m_filter->setFontSize(kFontSize);
    m_filter->setControlHeight(kFieldHeight);
    m_filter->setOnChange([this](const std::string& text) {
      applyFilter();
      selectShown(text.empty() ? m_start : 0);
    });
    m_filter->setOnFocusLoss([this] {
      if (onDismissed) {
        onDismissed();
      }
    });
    applyFilter();
    selectShown(0);
    return *m_filter->inputArea();
  }

  void PlaceList::refuse() { m_filter->setInvalid(true); }

  InputArea* PlaceList::filterArea() const { return m_filter != nullptr ? m_filter->inputArea() : nullptr; }

  void PlaceList::applyFilter() {
    const auto wanted = foldedDisplayText(m_filter->value());
    m_shown.resize(m_items.size());
    std::ranges::iota(m_shown, std::size_t{0});
    if (!wanted.empty()) {
      std::erase_if(m_shown, [&](std::size_t item) { return !foldedDisplayText(m_items[item].text).contains(wanted); });
    }
    m_filter->setInvalid(m_shown.empty() && !m_items.empty());
  }

  bool PlaceList::selectable(std::size_t shown) const {
    const auto& item = m_items[itemOf(shown)];
    return !item.heading || item.check != Check::None;
  }

  bool PlaceList::choosable(std::size_t shown) const { return selectable(shown) && !m_items[itemOf(shown)].informs; }

  bool PlaceList::toggle(std::size_t shown) {
    if (m_items[itemOf(shown)].check == Check::None) {
      return false;
    }
    if (onToggled) {
      onToggled(itemOf(shown));
    }
    return true;
  }

  void PlaceList::check(std::size_t index, std::size_t count, Check check) {
    for (auto& item : std::span(m_items).subspan(index, count)) {
      item.check = check;
    }
    fill();
  }

  void PlaceList::clear() {
    m_items.clear();
    m_shown.clear();
    m_selected = 0;
    m_first = 0;
    fill();
  }

  void PlaceList::replace(std::vector<Item> items) {
    const bool any = m_selected < shownCount();
    const auto before = any ? itemOf(m_selected) : 0;
    const auto text = any ? std::move(m_items[before].text) : std::string();
    const auto first = m_first;
    clear();
    append(std::move(items));
    std::optional<std::size_t> nearest;
    const auto away = [&](std::size_t shown) {
      const auto at = itemOf(shown);
      return at < before ? before - at : at - before;
    };
    for (std::size_t i = 0; any && i < shownCount(); ++i) {
      if (m_items[itemOf(i)].text == text && (!nearest || away(i) < away(*nearest))) {
        nearest = i;
      }
    }
    if (nearest) {
      m_first = first;
      selectShown(*nearest);
    }
  }

  void PlaceList::append(std::vector<Item> items) {
    if (m_rows.front().check == nullptr && !items.empty() && items.front().check != Check::None) {
      for (auto& row : m_rows) {
        row.check = static_cast<Glyph*>(addChild(std::make_unique<Glyph>()));
        row.check->setGlyphSize(kCheckSize);
      }
    }
    if (m_rows.front().folder == nullptr && std::ranges::any_of(items, &Item::path)) {
      for (auto& row : m_rows) {
        row.folder = labelIn(*this, ColorRole::OnSurfaceVariant);
        row.folder->setFontSize(kFolderSize);
        row.folder->setEllipsize(TextEllipsize::Start); // the nearest folder stays
      }
    }
    const bool first = m_items.empty();
    m_items.insert(m_items.end(), std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
    if (m_filter != nullptr) {
      applyFilter();
    }
    if (first) {
      selectShown(0);
    } else {
      fill();
    }
  }

  void PlaceList::rename(std::size_t index, std::string text) {
    m_items.at(index).text = std::move(text);
    fill();
  }

  void PlaceList::select(std::size_t index) {
    if (m_filter == nullptr) {
      selectShown(index);
    } else if (const auto at = std::ranges::lower_bound(m_shown, index); at != m_shown.end() && *at == index) {
      selectShown(static_cast<std::size_t>(at - m_shown.begin()));
    }
  }

  void PlaceList::startAt(std::size_t index, bool now) {
    m_start = index;
    if (now && (m_filter == nullptr || m_filter->value().empty())) {
      select(index);
    }
  }

  InputArea& PlaceList::takeKeys() {
    m_area->setFocusable(true);
    m_area->setRetainsFocusOnPointerRelease(true); // also after a click on a heading
    m_area->setOnKeyDown([this](const InputArea::KeyData& pressed) { key(pressed); });
    return *m_area;
  }

  std::size_t PlaceList::rowsShown() const noexcept { return std::min(m_rows.size(), m_fits); }

  LayoutSize PlaceList::sizeWithin(float width, float height) const {
    // It keeps its height while the field leaves fewer items.
    const auto rows = m_filter != nullptr ? std::min(m_rows.size(), m_items.size()) : m_rows.size();
    return {
        .width = std::min(kWidth, width),
        .height = std::min(rowsTop() + (static_cast<float>(rows) * kRowHeight) + kPadding, height),
    };
  }

  float PlaceList::rowsTop() const {
    return kPadding + kRowHeight + (m_filter != nullptr ? kFieldHeight + kPadding : 0);
  }

  std::size_t PlaceList::shownAt(float y) const {
    const float row = std::floor((y - rowsTop()) / kRowHeight);
    if (!(row >= 0) || row >= static_cast<float>(rowsShown())) {
      return shownCount();
    }
    return m_first + static_cast<std::size_t>(row);
  }

  void PlaceList::selectShown(std::size_t shown, bool down) {
    m_selected = std::min(shown, shownCount() == 0 ? 0 : shownCount() - 1);
    if (shownCount() > 0 && !selectable(m_selected)) {
      m_selected = down || m_selected == 0 ? m_selected + 1 : m_selected - 1;
    }
    const auto rows = std::max<std::size_t>(rowsShown(), 1);
    // The heading of the first item under it is shown with it.
    const bool named = rows > 1 && m_selected > 0 && m_items[itemOf(m_selected - 1)].heading;
    m_first = std::clamp(m_first, m_selected >= rows ? m_selected - rows + 1 : 0, m_selected - (named ? 1 : 0));
    m_first = std::min(m_first, shownCount() - std::min(rows, shownCount())); // no room is left empty at the end
    fill();
  }

  void PlaceList::key(const InputArea::KeyData& key) {
    const auto page = std::max<std::size_t>(rowsShown(), 2) - 1;
    const bool written = m_filter != nullptr
        && (key.preedit
            || m_filter->composing()
            || (key.modifiers & ~KeyMod::Shift) != 0
            || KeySymbol::isHome(key.sym)
            || KeySymbol::isEnd(key.sym));
    if (written) {
      m_filter->inputArea()->dispatchKey(key.sym, key.utf32, key.modifiers, key.pressed, key.preedit);
    } else if (KeySymbol::isEscape(key.sym)) {
      if (onDismissed) {
        onDismissed();
      }
    } else if (key.sym == XKB_KEY_space && m_filter == nullptr) {
      if (m_selected < shownCount()) {
        (void)toggle(m_selected);
      }
    } else if (KeySymbol::isEnter(key.sym)) {
      if (m_selected < shownCount()) {
        if (choosable(m_selected) && onChosen) {
          onChosen(itemOf(m_selected));
        }
      } else if (onEntered && m_filter != nullptr) {
        onEntered(m_filter->value());
      }
    } else if (KeySymbol::isUp(key.sym)) {
      if (m_selected == 0 && onAbove) {
        onAbove();
      } else {
        selectShown(m_selected - std::min<std::size_t>(m_selected, 1), false);
      }
    } else if (KeySymbol::isDown(key.sym)) {
      selectShown(m_selected + 1);
    } else if (KeySymbol::isPageUp(key.sym)) {
      selectShown(m_selected - std::min(m_selected, page), false);
    } else if (KeySymbol::isPageDown(key.sym)) {
      selectShown(m_selected + page);
    } else if (KeySymbol::isHome(key.sym)) {
      selectShown(0);
    } else if (KeySymbol::isEnd(key.sym)) {
      selectShown(shownCount());
    } else if (m_filter != nullptr) {
      m_filter->inputArea()->dispatchKey(key.sym, key.utf32, key.modifiers, key.pressed, key.preedit);
    }
  }

  void PlaceList::fill() {
    const auto onMarked = markedColors();
    for (std::size_t i = 0; i < m_rows.size(); ++i) {
      const auto at = m_first + i;
      const bool shown = i < rowsShown() && at < shownCount();
      const bool marked = shown && at == m_selected;
      const auto* const item = shown ? &m_items[itemOf(at)] : nullptr;
      const bool heading = shown && item->heading;
      m_rows[i].back->setVisible(marked || heading);
      m_rows[i].back->setFill(colorSpecFromRole(marked ? ColorRole::PrimaryContainer : kBand));
      m_rows[i].back->setRadius(heading ? kRadius : kRadius / 2);
      m_rows[i].where->setVisible(shown && !heading);
      m_rows[i].text->setVisible(shown);
      if (m_rows[i].check != nullptr) {
        const auto check = shown ? item->check : Check::None;
        m_rows[i].check->setVisible(check != Check::None);
        if (check != Check::None) {
          m_rows[i].check->setGlyph(checkGlyph(check));
          const bool off = check == Check::Off;
          m_rows[i].check->setColor(
              marked ? fixedColorSpec(off ? onMarked.quiet : onMarked.accent)
                     : colorSpecFromRole(off ? ColorRole::OnSurfaceVariant : ColorRole::Primary)
          );
        }
      }
      std::string_view folder;
      if (shown) {
        std::string_view text = item->text;
        if (heading && item->path) {
          std::tie(text, folder) = nameAndFolder(text);
        } else if (!heading && headed()) {
          text = withoutIndent(text);
        }
        m_rows[i].where->setText(item->where);
        m_rows[i].text->setText(text);
        m_rows[i].text->setFontFamily(heading ? "" : "monospace");
        m_rows[i].text->setFontWeight(heading ? FontWeight::Bold : FontWeight::Normal);
        m_rows[i].where->setColor(
            marked ? fixedColorSpec(onMarked.quiet) : colorSpecFromRole(ColorRole::OnSurfaceVariant)
        );
        m_rows[i].text->setColor(marked ? fixedColorSpec(onMarked.text) : colorSpecFromRole(ColorRole::OnSurface));
      }
      if (m_rows[i].folder != nullptr) {
        m_rows[i].folder->setText(folder); // the layout shows it where there is room
        m_rows[i].folder->setColor(
            marked ? fixedColorSpec(onMarked.quiet) : colorSpecFromRole(ColorRole::OnSurfaceVariant)
        );
      }
    }
    markLayoutDirty();
  }

  void PlaceList::fit() {
    const auto fits =
        static_cast<std::size_t>(std::max(0.0F, std::floor((height() - rowsTop() - kPadding) / kRowHeight)));
    if (fits != m_fits) {
      if (fits > m_fits) {
        m_first -= std::min(m_first, (fits - m_fits) / 2); // as much above what is selected as below it
      }
      m_fits = fits;
      selectShown(m_selected);
    }
  }

  void PlaceList::doLayout(Renderer& renderer) {
    const float w = width();
    const float h = height();
    m_background->setFrameSize(w, h);
    m_background->setPosition(0, 0);
    m_area->setFrameSize(w, h);
    const float inner = w - (2 * kPadding);
    placeIn(*m_title, renderer, 2 * kPadding, kPadding, inner - (2 * kPadding));
    if (m_filter != nullptr) {
      m_filter->arrange(renderer, {2 * kPadding, kPadding + kRowHeight, inner - (2 * kPadding), kFieldHeight});
    }
    fit();
    float column = 0;
    for (const auto& row : m_rows) {
      if (row.where->visible()) {
        row.where->setMaxWidth(inner / 2);
        row.where->measure(renderer);
        column = std::max(column, row.where->width());
      }
    }
    const bool underHeadings = headed();
    float y = rowsTop();
    for (std::size_t i = 0; i < m_rows.size(); ++i) {
      const auto& row = m_rows[i];
      const auto at = m_first + i;
      const bool heading = at < shownCount() && m_items[itemOf(at)].heading;
      row.back->setPosition(kPadding, y);
      row.back->setFrameSize(inner, kRowHeight);
      float left = (2 * kPadding) + (underHeadings && !heading ? kIndent : 0);
      if (row.check != nullptr && row.check->visible()) {
        row.check->measure(renderer);
        row.check->setPosition(left, std::round(y + ((kRowHeight - row.check->height()) / 2)));
        left += kCheckSize + kGap;
      }
      if (row.where->visible()) {
        placeIn(*row.where, renderer, left, y, column);
        if (underHeadings) {
          row.where->setPosition(left + column - row.where->width(), row.where->y()); // numbers end together
        }
        left += column + kGap;
      }
      if (row.text->visible()) {
        placeIn(*row.text, renderer, left, y, w - left - (2 * kPadding));
      }
      if (row.folder != nullptr) {
        const float from = row.text->x() + row.text->width() + kGap;
        const float room = w - from - (2 * kPadding);
        row.folder->setVisible(!row.folder->text().empty() && room >= kLeastFolder);
        if (row.folder->visible()) {
          row.folder->setMaxWidth(room);
          row.folder->measure(renderer);
          const float baseline = row.text->y() + row.text->baselineOffset();
          row.folder->setPosition(from, std::round(baseline - row.folder->baselineOffset()));
        }
      }
      y += kRowHeight;
    }
  }
} // namespace luciole
