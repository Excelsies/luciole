#include "ui/workbench/pdf_details_card.h"

#include "i18n/i18n.h"
#include "render/core/renderer.h"
#include "ui/builders.h"
#include "ui/controls/card_style.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "ui/workbench/column_preview_card.h"

#include <algorithm>
#include <cmath>

namespace luciole {
  namespace {
    constexpr float kKeyShare = 0.36F; // of the width, for a row's name
    constexpr float kLongestKey = 88;
    constexpr int kKeyLines = 2;
    constexpr int kValueLines = 3;

    void show(Node& node, bool shown) {
      node.setVisible(shown);
      node.setParticipatesInLayout(shown);
    }
  } // namespace

  PdfDetailsCard::PdfDetailsCard() {
    Flex* rows = nullptr;
    m_owned = card({}, &rows);
    m_card = m_owned.get();
    // The heading keeps the text size of the rows, like the page's own preview.
    m_owned->insertChildAt(
        0,
        ui::label(
            {.out = &m_heading,
             .text = i18n::tr("common.details"),
             .fontWeight = FontWeight::SemiBold,
             .color = colorSpecFromRole(ColorRole::OnSurface),
             .maxLines = 1}
        )
    );
    rows->setGap(Style::spaceXs);
    const auto quiet = colorSpecFromRole(ColorRole::OnSurfaceVariant);
    const auto literal = [](Label& label) { label.setUseMarkup(false); };
    m_facts.resize(kMostFacts);
    // Bounded by kMostFacts.
    for (auto& fact : m_facts) {
      rows->addChild(
          ui::row(
              {.out = &fact.row, .align = FlexAlign::Start, .gap = Style::spaceSm},
              ui::label({.out = &fact.key, .color = quiet, .maxLines = kKeyLines, .configure = literal}),
              ui::label({.out = &fact.value, .maxLines = kValueLines, .flexGrow = 1, .configure = literal})
          )
      );
      show(*fact.row, false);
    }
    m_card->setVisible(false);
    setTextSize(m_textSize);
  }

  void PdfDetailsCard::setFacts(const std::vector<std::pair<std::string, std::string>>& facts) {
    std::size_t count = 0;
    // Bounded by kMostFacts.
    for (const auto& [name, value] : facts) {
      if (count == kMostFacts) {
        break;
      }
      auto& fact = m_facts[count++];
      fact.key->setText(name);
      fact.value->setText(value);
    }
    for (std::size_t i = 0; i < m_facts.size(); ++i) {
      show(*m_facts[i].row, i < count);
    }
    m_card->setVisible(count > 0);
  }

  void PdfDetailsCard::setTextSize(float size) {
    if (!std::isfinite(size) || size <= 0) {
      return;
    }
    m_textSize = size;
    m_heading->setFontSize(size);
    for (const auto& fact : m_facts) {
      fact.key->setFontSize(size);
      fact.value->setFontSize(size);
    }
  }

  float PdfDetailsCard::fit(Renderer& renderer, float width) {
    if (!m_card->visible()) {
      return 0;
    }
    m_card->setMaxWidth(width);
    // The card's own padding and outline come off the width of what it holds.
    const float inner = std::max(1.0F, width - (2 * Style::spaceMd) - (2 * Style::borderWidth));
    const bool stacked = detailsRowStacks(inner, m_textSize);
    const float keyWidth = stacked ? inner : std::min(kLongestKey, inner * kKeyShare);
    for (const auto& fact : m_facts) {
      fact.row->setDirection(stacked ? FlexDirection::Vertical : FlexDirection::Horizontal);
      fact.key->setMinWidth(stacked ? 0.0F : keyWidth);
      fact.key->setMaxWidth(keyWidth);
      fact.value->setMaxWidth(std::max(1.0F, stacked ? inner : inner - keyWidth - Style::spaceSm));
    }
    return m_card->measure(renderer, LayoutConstraints::available(width, 1e6F)).height;
  }
} // namespace luciole
