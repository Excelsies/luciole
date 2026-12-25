#include "ui/controls/name_list.h"

#include "core/input/key_symbols.h"
#include "ui/color_mix.h"
#include "ui/controls/box.h"
#include "ui/controls/label.h"
#include "ui/palette.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace luciole {
  namespace {
    constexpr float kPadding = 4;
    constexpr float kRowHeight = 22;
    constexpr float kFontSize = 12;
    constexpr float kRadius = 6;
  } // namespace

  NameList::NameList() {
    m_background = static_cast<Box*>(addChild(std::make_unique<Box>()));
    m_background->setFill(colorSpecFromRole(ColorRole::SurfaceContainer));
    m_background->setBorder(colorSpecFromRole(ColorRole::OutlineVariant), 1);
    m_background->setRadius(kRadius);
    for (std::size_t i = 0; i < kMostRows; ++i) {
      Row row;
      row.back = static_cast<Box*>(addChild(std::make_unique<Box>()));
      row.back->setFill(colorSpecFromRole(ColorRole::PrimaryContainer));
      row.back->setRadius(kRadius / 2);
      row.text = static_cast<Label*>(addChild(std::make_unique<Label>()));
      row.text->setFontFamily("monospace");
      row.text->setFontSize(kFontSize);
      row.text->setMaxLines(1);
      m_rows.push_back(row);
    }
    m_area = static_cast<InputArea*>(addChild(std::make_unique<InputArea>()));
    m_area->setOnClick([this](const InputArea::PointerData& pointer) {
      const float row = std::floor((pointer.localY - kPadding) / kRowHeight);
      if (row >= 0 && row < static_cast<float>(rowsShown()) && onChosen) {
        onChosen(m_first + static_cast<std::size_t>(row));
      }
    });
    m_area->setOnAxisHandler([this](const InputArea::PointerData& pointer) {
      const auto most = static_cast<double>(m_items.size() - rowsShown());
      m_first = static_cast<std::size_t>(
          std::clamp(static_cast<double>(m_first) + std::round(pointer.scrollSteps()), 0.0, most)
      );
      fill();
      return true;
    });
  }

  void NameList::show(std::vector<Item> items, std::optional<std::size_t> marked) {
    m_items = std::move(items);
    m_marked = marked;
    m_first = 0;
    showMarked();
  }

  std::size_t NameList::rowsShown() const noexcept { return std::min({m_rows.size(), m_fits, m_items.size()}); }

  bool NameList::key(const InputArea::KeyData& key) {
    if (key.modifiers != 0 || key.preedit) {
      return false;
    }
    const auto page = std::max<std::size_t>(rowsShown(), 2) - 1;
    if (KeySymbol::isUp(key.sym) || KeySymbol::isDown(key.sym)) {
      step(KeySymbol::isDown(key.sym), 1);
    } else if (KeySymbol::isPageUp(key.sym) || KeySymbol::isPageDown(key.sym)) {
      step(KeySymbol::isPageDown(key.sym), page);
    } else if (KeySymbol::isEscape(key.sym)) {
      if (onDismissed) {
        onDismissed();
      }
    } else if (m_marked && (KeySymbol::isEnter(key.sym) || KeySymbol::isTab(key.sym))) {
      if (onChosen) {
        onChosen(*m_marked);
      }
    } else {
      return false;
    }
    return true;
  }

  void NameList::step(bool down, std::size_t rows) {
    const auto last = m_items.size() - 1;
    if (!m_marked) {
      m_marked = down ? 0 : last;
    } else {
      m_marked = down ? std::min(*m_marked + rows, last) : *m_marked - std::min(rows, *m_marked);
    }
    showMarked();
  }

  void NameList::showMarked() {
    const auto rows = std::max<std::size_t>(rowsShown(), 1);
    if (m_marked) {
      m_first = std::clamp(m_first, *m_marked >= rows ? *m_marked - rows + 1 : 0, *m_marked);
    }
    fill();
  }

  void NameList::fill() {
    const auto onMarked = markedColors().text;
    for (std::size_t i = 0; i < m_rows.size(); ++i) {
      const auto at = m_first + i;
      const bool shown = i < rowsShown();
      const bool marked = shown && m_marked == at;
      m_rows[i].back->setVisible(marked);
      m_rows[i].text->setVisible(shown);
      if (shown) {
        m_rows[i].text->setText(m_items[at].text);
        m_rows[i].text->setColor(fixedColorSpec(marked ? onMarked : m_items[at].color));
      }
    }
    markLayoutDirty();
  }

  LayoutSize NameList::sizeWithin(Renderer& renderer, float width, float height) {
    float widest = 0;
    for (std::size_t i = 0; i < rowsShown(); ++i) {
      m_rows[i].text->setMaxWidth(kMostWidth);
      m_rows[i].text->measure(renderer);
      widest = std::max(widest, m_rows[i].text->width());
    }
    // It does not become narrower while the names are gone through.
    const float wanted =
        std::clamp(std::ceil(widest) + (4 * kPadding), std::max(kLeastWidth, this->width()), kMostWidth);
    const auto rows = static_cast<float>(std::min(m_rows.size(), m_items.size()));
    return {.width = std::min(wanted, width), .height = std::min((rows * kRowHeight) + (2 * kPadding), height)};
  }

  void NameList::doLayout(Renderer& renderer) {
    const float w = width();
    const float h = height();
    m_background->setPosition(0, 0);
    m_background->setFrameSize(w, h);
    m_area->setFrameSize(w, h);
    const auto fits = static_cast<std::size_t>(std::max(0.0F, std::floor((h - (2 * kPadding)) / kRowHeight)));
    if (fits != m_fits) {
      m_fits = fits;
      showMarked();
    }
    float y = kPadding;
    for (const auto& row : m_rows) {
      row.back->setPosition(kPadding, y);
      row.back->setFrameSize(w - (2 * kPadding), kRowHeight);
      if (row.text->visible()) {
        row.text->setMaxWidth(std::max(0.0F, w - (4 * kPadding)));
        row.text->measure(renderer);
        row.text->setPosition(2 * kPadding, std::round(y + ((kRowHeight - row.text->height()) / 2)));
      }
      y += kRowHeight;
    }
  }
} // namespace luciole
