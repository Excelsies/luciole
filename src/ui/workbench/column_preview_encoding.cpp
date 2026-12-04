#include "ui/workbench/column_preview_encoding.h"

#include "i18n/i18n.h"
#include "imaging/text_charset.h"
#include "ui/builders.h"
#include "ui/controls/label.h"
#include "ui/controls/select.h"
#include "ui/controls/select_popup_context.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>

namespace luciole {
  namespace {
    constexpr float kHeightPerText = 2;      // the height of the neighboring buttons in text sizes
    constexpr float kWidthPerText = 11;      // of the first dropdown: "Windows-1252" and its chevron fit
    constexpr float kOtherWidthPerText = 13; // of the second: "Windows-1252" and the placeholder fit

    void show(Node& node, bool shown) {
      node.setVisible(shown);
      node.setParticipatesInLayout(shown);
    }

    std::vector<std::string> labelsOf(const std::vector<std::string>& names) {
      std::vector<std::string> labels;
      labels.reserve(names.size() + 1);
      for (const auto& name : names) {
        labels.emplace_back(charsetLabel(name));
      }
      return labels;
    }

    // The index of `name` among `names`, compared without regard to case; names.size() when it is not there.
    std::size_t indexOf(const std::vector<std::string>& names, const std::string& name) {
      const auto at = std::ranges::find_if(names, [&](const std::string& other) {
        return charsetLabel(other) == charsetLabel(name);
      });
      return static_cast<std::size_t>(at - names.begin());
    }
  } // namespace

  ColumnPreviewEncodingRow::ColumnPreviewEncodingRow() {
    setDirection(FlexDirection::Horizontal);
    setAlign(FlexAlign::Center);
    setGap(Style::spaceSm);
    setWrap(true); // the second dropdown goes on a line of its own where the first leaves no room
    addChild(
        ui::label(
            {.out = &m_label,
             .text = i18n::tr("ui.column-preview-encoding.encoding"),
             .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
             .maxLines = 1,
             .configure = [](Label& label) { label.setUseMarkup(false); }}
        )
    );
    addChild(
        ui::select(
            {.out = &m_candidates,
             .horizontalPadding = Style::spaceSm,
             .onSelectionChanged = [this](std::size_t index, std::string_view) { candidateChosen(index); }}
        )
    );
    addChild(
        ui::select(
            {.out = &m_all,
             .placeholder = i18n::tr("ui.column-preview-encoding.all-encodings"),
             .horizontalPadding = Style::spaceSm,
             .onSelectionChanged = [this](std::size_t index, std::string_view) { allChosen(index); }}
        )
    );
    std::vector<std::string> everything;
    for (const auto& charset : supportedCharsets()) {
      everything.emplace_back(charset.label);
    }
    m_all->setOptions(std::move(everything));
    m_all->clearSelection();
    apply();
  }

  ColumnPreviewEncodingRow::~ColumnPreviewEncodingRow() = default;

  void ColumnPreviewEncodingRow::setEncoding(const ColumnPreviewEncoding& encoding) {
    if (encoding == m_encoding) {
      return;
    }
    // An open list belongs to the options it was opened with.
    if (auto* popup = popupContext(); popup != nullptr && (m_candidates->open() || m_all->open())) {
      popup->closeSelectDropdown();
    }
    m_encoding = encoding;
    m_other = !encoding.chosen.empty() && indexOf(encoding.candidates, encoding.chosen) == encoding.candidates.size();
    apply();
  }

  void ColumnPreviewEncodingRow::setHidden(bool hidden) {
    m_hidden = hidden;
    apply();
  }

  void ColumnPreviewEncodingRow::setTextSize(float size) {
    if (!std::isfinite(size) || size <= 0 || size == m_textSize) {
      return;
    }
    m_textSize = size;
    const float height = std::round(size * kHeightPerText);
    m_label->setFontSize(size);
    const auto width = [&](float perText) { return std::round(size * perText); };
    for (auto* select : {m_candidates, m_all}) {
      select->setFontSize(size);
      select->setControlHeight(height);
      select->setGlyphSize(size);
    }
    for (auto [select, perText] : {std::pair(m_candidates, kWidthPerText), std::pair(m_all, kOtherWidthPerText)}) {
      select->setMinWidth(width(perText));
      select->setMaxWidth(width(perText));
    }
  }

  void ColumnPreviewEncodingRow::apply() {
    const bool shown = !m_encoding.chosen.empty() && !m_hidden;
    show(*this, shown);
    show(*m_all, shown && m_other);
    if (m_encoding.chosen.empty()) {
      return;
    }
    auto options = labelsOf(m_encoding.candidates);
    options.push_back(i18n::tr("ui.column-preview-encoding.other"));
    const auto at = indexOf(m_encoding.candidates, m_encoding.chosen);
    m_candidates->setOptions(std::move(options));
    m_candidates->setSelectedIndexSilently(m_other ? m_encoding.candidates.size() : at);
    const auto& every = supportedCharsets();
    const auto inAll = std::ranges::find_if(every, [&](const Charset& charset) {
      return charsetLabel(charset.name) == charsetLabel(m_encoding.chosen);
    });
    if (inAll == every.end()) {
      m_all->clearSelection();
    } else {
      m_all->setSelectedIndexSilently(static_cast<std::size_t>(inAll - every.begin()));
    }
  }

  void ColumnPreviewEncodingRow::candidateChosen(std::size_t index) {
    if (index >= m_encoding.candidates.size()) {
      m_other = true; // "Other…": the second dropdown takes over
      show(*m_all, true);
      return;
    }
    m_other = false;
    show(*m_all, false);
    if (m_encoding.candidates[index] != m_encoding.chosen && onChosen) {
      onChosen(m_encoding.candidates[index]);
    }
  }

  void ColumnPreviewEncodingRow::allChosen(std::size_t index) {
    const auto& every = supportedCharsets();
    if (index < every.size() && every[index].name != m_encoding.chosen && onChosen) {
      onChosen(std::string(every[index].name));
    }
  }
} // namespace luciole
