#include "ui/workbench/column_preview_encoding.h"

#include "i18n/i18n.h"
#include "imaging/text_charset.h"
#include "render/scene/input_area.h"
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
    constexpr float kHeightPerText = 2;    // the height of the neighboring buttons in text sizes
    constexpr float kWidthPerText = 13;    // of a dropdown at most: "Windows-1252" and its chevron fit
    constexpr float kNarrowestPerText = 7; // and at least; a narrow pane gives it what the label leaves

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
    addChild(
        ui::label(
            {.out = &m_label,
             .text = i18n::tr("encoding.picker.label"),
             .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
             .maxLines = 1,
             .configure = [](Label& label) { label.setUseMarkup(false); }}
        )
    );
    addChild(
        ui::select(
            {.out = &m_candidates,
             .horizontalPadding = Style::spaceSm,
             .notifyOnReselect = true, // "Other…" stays pickable while it is the selected entry
             .onSelectionChanged = [this](std::size_t index, std::string_view) { candidateChosen(index); }}
        )
    );
    addChild(
        ui::select(
            {.out = &m_all,
             .horizontalPadding = Style::spaceSm,
             .notifyOnReselect = true, // the encoding in use can be picked to go back to the short list
             .onSelectionChanged = [this](std::size_t index, std::string_view) { allChosen(index); }}
        )
    );
    // The way back to the suggested list, then every encoding.
    std::vector<std::string> everything{i18n::tr("encoding.picker.suggested")};
    for (const auto& charset : supportedCharsets()) {
      everything.emplace_back(charset.label);
    }
    m_all->setOptions(std::move(everything));
    m_all->clearSelection();
    for (auto* select : {m_candidates, m_all}) {
      select->setFlexGrow(1); // the dropdown takes what the label leaves, up to its largest width
    }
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
    m_other = notSuggested();
    apply();
  }

  void ColumnPreviewEncodingRow::setFocusable(bool focusable) {
    for (auto* select : {m_candidates, m_all}) {
      for (const auto& child : select->children()) {
        // The trigger is the dropdown's one control; its selected-text label is an input area too, and only text.
        auto* area = dynamic_cast<InputArea*>(child.get());
        if (area != nullptr && dynamic_cast<Label*>(area) == nullptr) {
          area->setFocusable(focusable);
        }
      }
    }
  }

  bool ColumnPreviewEncodingRow::notSuggested() const {
    return !m_encoding.chosen.empty()
        && indexOf(m_encoding.candidates, m_encoding.chosen) == m_encoding.candidates.size();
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
    for (auto* select : {m_candidates, m_all}) {
      select->setFontSize(size);
      select->setControlHeight(height);
      select->setGlyphSize(size);
      select->setMinWidth(std::round(size * kNarrowestPerText));
      select->setMaxWidth(std::round(size * kWidthPerText));
    }
  }

  void ColumnPreviewEncodingRow::apply() {
    const bool shown = !m_encoding.chosen.empty() && !m_hidden;
    show(*this, shown);
    show(*m_candidates, shown && !m_other);
    show(*m_all, shown && m_other);
    if (m_encoding.chosen.empty()) {
      return;
    }
    auto options = labelsOf(m_encoding.candidates);
    options.push_back(i18n::tr("encoding.picker.other"));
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
      m_all->setSelectedIndexSilently(static_cast<std::size_t>(inAll - every.begin()) + 1);
    }
  }

  void ColumnPreviewEncodingRow::candidateChosen(std::size_t index) {
    if (index >= m_encoding.candidates.size()) {
      m_other = true; // "Other…": the full list takes the place of this dropdown
      apply();
      return;
    }
    m_other = false;
    apply();
    if (m_encoding.candidates[index] != m_encoding.chosen && onChosen) {
      onChosen(m_encoding.candidates[index]);
    }
  }

  void ColumnPreviewEncodingRow::allChosen(std::size_t index) {
    if (index == 0) {
      m_other = false; // "Suggested…": back to the short list
      apply();
      return;
    }
    const auto& every = supportedCharsets();
    if (index > every.size()) {
      return;
    }
    if (charsetLabel(every[index - 1].name) == charsetLabel(m_encoding.chosen)) {
      m_other = notSuggested(); // the encoding in use: the short list when it has a place there
      apply();
    } else if (onChosen) {
      onChosen(std::string(every[index - 1].name));
    }
  }
} // namespace luciole
