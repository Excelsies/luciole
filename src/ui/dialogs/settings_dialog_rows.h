#pragma once

#include "config/settings.h"
#include "i18n/i18n.h"
#include "ui/builders.h"
#include "ui/controls/select.h"
#include "ui/dialogs/settings_dialog.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The row builders of SettingsDialog, shared by the pages and the Workbench card.
// Like Noctalia's settings rows: a row with a description is at least one control tall, so toggle, slider, dropdown
// and stepper rows share one height whatever their control measures; descriptions grow a row past it. Rows without a
// description stay compact.
namespace settings_rows {
  inline constexpr float kRowPaddingV = 2.0F;

  // A row's title, with its description below when it has one.
  inline std::unique_ptr<Node> rowCopy(const std::string& title, const std::string& subtitle) {
    auto titleLabel = ui::label({.text = title, .fontWeight = FontWeight::SemiBold, .maxLines = 2, .flexGrow = 1.0F});
    if (subtitle.empty()) {
      return titleLabel;
    }
    return ui::column(
        {.align = FlexAlign::Stretch, .gap = Style::spaceXs, .flexGrow = 1.0F}, std::move(titleLabel),
        ui::label(
            {.text = subtitle,
             .fontSize = Style::fontSizeCaption,
             .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
             .maxLines = 3}
        )
    );
  }
} // namespace settings_rows

template <class T>
void SettingsDialog::addRow(
    luciole::PreferenceKey<T> key, const std::string& title, std::function<void(const T&)> show,
    std::unique_ptr<Node> control, const std::string& subtitle
) {
  auto copy = settings_rows::rowCopy(title, subtitle);
  auto row = ui::row(
      {.align = FlexAlign::Center,
       .gap = 8.0F,
       .paddingV = settings_rows::kRowPaddingV,
       .minHeight = subtitle.empty() ? 0.0F : Style::controlHeight},
      std::move(copy), std::move(control)
  );
  addSearchRow(row.get(), title, subtitle);
  m_section->addChild(std::move(row));
  m_rows[key.id()] = [this, key, show = std::move(show)] { show(luciole::preferenceValue(m_current, key)); };
}

template <class T>
Select* SettingsDialog::addChoice(
    luciole::PreferenceKey<T> key, const std::string& title, const Choices<T>& choices, const std::string& subtitle
) {
  auto control = std::make_unique<Select>();
  auto* select = control.get();
  std::vector<std::string> options;
  options.reserve(choices.size());
  for (const auto& choice : choices) {
    options.push_back(choice.first);
  }
  select->setOptions(std::move(options));
  select->setMinWidth(180.0F);
  select->setMaxWidth(180.0F);
  select->setFontSize(Style::fontSizeCaption);
  select->setOnSelectionChanged([this, key, choices](std::size_t index, std::string_view) {
    send(key, std::optional<T>(choices[index].second));
  });
  const auto show = [select, choices](const T& value) {
    const auto found = std::ranges::find(choices, value, &Choices<T>::value_type::second);
    select->setSelectedIndexSilently(static_cast<std::size_t>(found - choices.begin()));
  };
  addRow<T>(key, title, show, std::move(control), subtitle);
  return select;
}

template <class T> void SettingsDialog::send(luciole::PreferenceKey<T> key, std::optional<T> value) {
  // Choosing the inherited value stores no override.
  if (value && *value == luciole::preferenceValue(m_inherited, key)) {
    value.reset();
  }
  luciole::preferenceValue(m_current, key) = value.value_or(luciole::preferenceValue(m_inherited, key));
  m_rows.at(key.id())();
  setStatus(i18n::tr("common.saving"), false);
  m_change(value ? luciole::OverrideEdit(key, *value) : luciole::OverrideEdit(key, std::nullopt));
}
