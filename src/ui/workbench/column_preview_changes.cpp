#include "ui/workbench/column_preview_changes.h"

#include "i18n/i18n.h"
#include "render/scene/input_area.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/label.h"
#include "ui/controls/segmented.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <cmath>
#include <format>
#include <memory>
#include <utility>

namespace luciole {
  namespace {
    constexpr float kHeightPerText = 2; // the height of the neighboring buttons in text sizes

    // "2 of 5  +12 -3", with the number of changes alone while none is in view.
    std::string countText(const ColumnPreviewChanges& changes) {
      if (changes.changes == 0) {
        return {};
      }
      const auto total = static_cast<long>(changes.changes);
      const auto place = changes.inView
          ? i18n::tr("diff-view.count.position", "index", *changes.inView + 1, "total", total)
          : i18n::trp("diff-view.count.changes", total);
      return std::format("{}  +{} \u2212{}", place, changes.added, changes.removed);
    }

    std::unique_ptr<Button>
    textButton(Button** out, const char* key, ButtonVariant variant, std::function<void()> act) {
      return ui::button(
          {.out = out, .text = i18n::tr(key), .variant = variant, .paddingH = Style::spaceSm, .onClick = std::move(act)}
      );
    }

    std::unique_ptr<Button> stepButton(Button** out, const char* glyph, const char* key, std::function<void()> act) {
      return ui::button(
          {.out = out,
           .glyph = glyph,
           .variant = ButtonVariant::Ghost,
           .tooltip = i18n::tr(key),
           .padding = 0,
           .onClick = std::move(act)}
      );
    }
    // The buttons of a segmented control, which it gives no access to. Its own text size would also give each one an
    // empty icon that takes room, and a press on one would take the keyboard.
    template <typename Use> void eachSegment(const Segmented& control, const Use& use) {
      for (const auto& child : control.children()) {
        if (auto* segment = dynamic_cast<Button*>(child.get())) {
          use(*segment);
        }
      }
    }
  } // namespace

  ColumnPreviewChangesRow::ColumnPreviewChangesRow() {
    setDirection(FlexDirection::Horizontal);
    setAlign(FlexAlign::Center);
    setGap(Style::spaceSm);
    setWrap(true);
    addChild(textButton(&m_close, "diff-view.bar.hide", ButtonVariant::Default, [this] {
      if (onClose) {
        onClose();
      }
    }));
    addChild(
        ui::segmented(
            {.out = &m_layout,
             .options =
                 std::vector<ui::SegmentedOption>{
                     {.label = i18n::tr("diff-view.bar.inline"), .glyph = {}, .tooltip = {}},
                     {.label = i18n::tr("diff-view.bar.side-by-side"), .glyph = {}, .tooltip = {}}
                 },
             .selectedIndex = 0,
             .compact = true,
             .onChange = [this](std::size_t index) {
               if (onLayoutChosen) {
                 onLayoutChosen(index == 1);
               }
             }}
        )
    );
    const auto step = [this](bool forward) {
      return [this, forward] {
        if (onStep) {
          onStep(forward);
        }
      };
    };
    addChild(
        ui::row(
            {.align = FlexAlign::Center, .gap = Style::spaceXs},
            stepButton(&m_previous, "chevron-up", "diff-view.bar.previous", step(false)),
            stepButton(&m_next, "chevron-down", "diff-view.bar.next", step(true)),
            ui::label(
                {.out = &m_count,
                 .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                 .maxLines = 1,
                 .configure = [](Label& label) { label.setUseMarkup(false); }}
            )
        )
    );
    addChild(textButton(&m_blanks, "diff-view.bar.ignore-blanks", ButtonVariant::Ghost, [this] {
      if (onIgnoreBlanks) {
        onIgnoreBlanks(!m_changes.ignoresBlanks);
      }
    }));
    m_blanks->setTooltip(i18n::tr("diff-view.bar.ignore-blanks-tooltip"));
    setVisible(false);
    setParticipatesInLayout(false);
  }

  void ColumnPreviewChangesRow::setChanges(const ColumnPreviewChanges& changes) {
    m_changes = changes;
    setVisible(changes.open);
    setParticipatesInLayout(changes.open);
    m_layout->setSelectedIndexSilently(changes.sideBySide ? 1 : 0);
    m_previous->setEnabled(changes.changes > 0);
    m_next->setEnabled(changes.changes > 0);
    m_blanks->setSelected(changes.ignoresBlanks);
    m_count->setText(countText(changes));
  }

  void ColumnPreviewChangesRow::setTextSize(float size) {
    if (!std::isfinite(size) || size <= 0 || size == m_textSize) {
      return;
    }
    m_textSize = size;
    const float height = std::round(size * kHeightPerText);
    for (auto* button : {m_close, m_previous, m_next, m_blanks}) {
      button->setFontSize(size);
      button->setControlHeight(height);
    }
    for (auto* button : {m_previous, m_next}) {
      button->setGlyphSize(size);
      button->setMinWidth(height);
      button->setMaxWidth(height);
    }
    eachSegment(*m_layout, [size, height](Button& segment) {
      segment.setFontSize(size);
      segment.setControlHeight(height);
    });
    m_count->setFontSize(size);
  }

  void ColumnPreviewChangesRow::setKeepsKeyboard(bool keeps) {
    for (auto* button : {m_close, m_previous, m_next, m_blanks}) {
      button->inputArea()->setFocusable(!keeps);
    }
    m_layout->focusArea()->setFocusable(!keeps);
    eachSegment(*m_layout, [keeps](Button& segment) { segment.inputArea()->setFocusable(!keeps); });
  }
} // namespace luciole
