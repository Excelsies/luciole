#include "ui/controls/place_list.h"

#include "core/input/key_symbols.h"
#include "ui/controls/box.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <utility>

namespace luciole {
  namespace {
    constexpr float kPadding = 6;
    constexpr float kRowHeight = 24;
    constexpr float kFontSize = 12;
    constexpr float kRadius = 8;
    constexpr float kGap = 10;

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
      row.back->setFill(colorSpecFromRole(ColorRole::PrimaryContainer));
      row.back->setRadius(kRadius / 2);
      row.where = labelIn(*this, ColorRole::OnSurfaceVariant);
      row.text = labelIn(*this, ColorRole::OnSurface);
      row.text->setFontFamily("monospace");
      m_rows.push_back(row);
    }
    m_area = static_cast<InputArea*>(addChild(std::make_unique<InputArea>()));
    m_area->setOnMotion([this](const InputArea::PointerData& pointer) {
      if (const auto item = itemAt(pointer.localY); item < m_items.size() && !m_items[item].heading) {
        select(item);
      }
    });
    m_area->setOnClick([this](const InputArea::PointerData& pointer) {
      if (const auto item = itemAt(pointer.localY); item < m_items.size() && !m_items[item].heading && onChosen) {
        onChosen(item);
      }
    });
    m_area->setOnAxisHandler([this](const InputArea::PointerData& pointer) {
      const float steps = pointer.scrollSteps();
      const auto most = m_items.size() - std::min(rowsShown(), m_items.size());
      const auto wanted = static_cast<double>(m_first) + std::round(steps);
      m_first = static_cast<std::size_t>(std::clamp(wanted, 0.0, static_cast<double>(most)));
      fill();
      return true;
    });
    fill();
  }

  const std::string& PlaceList::title() const { return m_title->text(); }

  void PlaceList::setTitle(const std::string& title) {
    m_title->setText(title);
    markLayoutDirty();
  }

  void PlaceList::append(std::vector<Item> items) {
    const bool first = m_items.empty();
    m_items.insert(m_items.end(), std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
    if (first) {
      select(0);
    } else {
      fill();
    }
  }

  void PlaceList::rename(std::size_t index, std::string text) {
    m_items.at(index).text = std::move(text);
    fill();
  }

  InputArea& PlaceList::takeKeys() {
    m_area->setFocusable(true);
    m_area->setRetainsFocusOnPointerRelease(true); // also after a click on a heading
    m_area->setOnKeyDown([this](const InputArea::KeyData& pressed) { key(pressed); });
    return *m_area;
  }

  std::size_t PlaceList::rowsShown() const noexcept { return std::min(m_rows.size(), m_fits); }

  LayoutSize PlaceList::sizeWithin(float width, float height) const {
    const float rows = static_cast<float>(m_rows.size()) * kRowHeight;
    return {
        .width = std::min(kWidth, width),
        .height = std::min((2 * kPadding) + kRowHeight + rows, height),
    };
  }

  std::size_t PlaceList::itemAt(float y) const {
    const float row = std::floor((y - kPadding - kRowHeight) / kRowHeight);
    if (!(row >= 0) || row >= static_cast<float>(rowsShown())) {
      return m_items.size();
    }
    return m_first + static_cast<std::size_t>(row);
  }

  void PlaceList::select(std::size_t index, bool down) {
    m_selected = std::min(index, m_items.empty() ? 0 : m_items.size() - 1);
    if (!m_items.empty() && m_items[m_selected].heading) {
      m_selected = down || m_selected == 0 ? m_selected + 1 : m_selected - 1;
    }
    const auto rows = std::max<std::size_t>(rowsShown(), 1);
    // The heading of the first item under it is shown with it.
    const bool named = rows > 1 && m_selected > 0 && m_items[m_selected - 1].heading;
    m_first = std::clamp(m_first, m_selected >= rows ? m_selected - rows + 1 : 0, m_selected - (named ? 1 : 0));
    fill();
  }

  void PlaceList::key(const InputArea::KeyData& key) {
    const auto page = std::max<std::size_t>(rowsShown(), 2) - 1;
    if (KeySymbol::isEscape(key.sym)) {
      if (onDismissed) {
        onDismissed();
      }
    } else if (KeySymbol::isEnter(key.sym)) {
      if (onChosen && m_selected < m_items.size()) {
        onChosen(m_selected);
      }
    } else if (KeySymbol::isUp(key.sym)) {
      select(m_selected - std::min<std::size_t>(m_selected, 1), false);
    } else if (KeySymbol::isDown(key.sym)) {
      select(m_selected + 1);
    } else if (KeySymbol::isPageUp(key.sym)) {
      select(m_selected - std::min(m_selected, page), false);
    } else if (KeySymbol::isPageDown(key.sym)) {
      select(m_selected + page);
    } else if (KeySymbol::isHome(key.sym)) {
      select(0);
    } else if (KeySymbol::isEnd(key.sym)) {
      select(m_items.size());
    }
  }

  void PlaceList::fill() {
    for (std::size_t i = 0; i < m_rows.size(); ++i) {
      const auto at = m_first + i;
      const bool shown = i < rowsShown() && at < m_items.size();
      m_rows[i].back->setVisible(shown && at == m_selected);
      const bool heading = shown && m_items[at].heading;
      m_rows[i].where->setVisible(shown && !heading);
      m_rows[i].text->setVisible(shown);
      if (shown) {
        m_rows[i].where->setText(m_items[at].where);
        m_rows[i].text->setText(m_items[at].text);
        m_rows[i].text->setColor(colorSpecFromRole(heading ? ColorRole::OnSurfaceVariant : ColorRole::OnSurface));
      }
    }
    markLayoutDirty();
  }

  void PlaceList::doLayout(Renderer& renderer) {
    const float w = width();
    const float h = height();
    m_background->setFrameSize(w, h);
    m_background->setPosition(0, 0);
    m_area->setFrameSize(w, h);
    const float inner = w - (2 * kPadding);
    placeIn(*m_title, renderer, 2 * kPadding, kPadding, inner - (2 * kPadding));
    const auto fits = static_cast<std::size_t>(std::max(0.0F, std::floor((h - (2 * kPadding)) / kRowHeight - 1)));
    if (fits != m_fits) {
      m_fits = fits;
      select(m_selected);
    }
    float column = 0;
    for (const auto& row : m_rows) {
      if (row.where->visible()) {
        row.where->setMaxWidth(inner / 2);
        row.where->measure(renderer);
        column = std::max(column, row.where->width());
      }
    }
    float y = kPadding + kRowHeight;
    for (const auto& row : m_rows) {
      row.back->setPosition(kPadding, y);
      row.back->setFrameSize(inner, kRowHeight);
      float left = 2 * kPadding;
      if (row.where->visible()) {
        placeIn(*row.where, renderer, left, y, column);
        left += column + kGap;
      }
      if (row.text->visible()) {
        placeIn(*row.text, renderer, left, y, w - left - (2 * kPadding));
      }
      y += kRowHeight;
    }
  }
} // namespace luciole
