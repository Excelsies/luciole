#include "fs/archive_container_types.h"
#include "i18n/i18n.h"
#include "ui/builders.h"
#include "ui/dialogs/settings_dialog.h"
#include "ui/dialogs/settings_dialog_rows.h"

#include <memory>
#include <string>
#include <vector>

void SettingsDialog::addArchiveContainers() {
  using P = luciole::BrowserPreference;
  auto toggles = std::make_shared<std::vector<Toggle*>>(luciole::kArchiveContainerCount, nullptr);
  m_pages.back()->addChild(
      ui::label(
          {.text = i18n::tr("ui.settings-dialog-archives.caption-types-open-in-archive-browser"),
           .fontSize = Style::fontSizeCaption,
           .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
           .maxLines = 3}
      )
  );
  Label* off = nullptr;
  m_pages.back()->addChild(
      ui::label(
          {.out = &off,
           .text = i18n::tr("ui.settings-dialog-archives.caption-switches-need-browse-archives"),
           .fontSize = Style::fontSizeCaption,
           .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
           .maxLines = 2}
      )
  );
  for (std::size_t family = 0; family < luciole::kArchiveFamilyCount; ++family) {
    const auto kind = static_cast<luciole::ArchiveFamily>(family);
    card(i18n::tr(luciole::archiveFamilyLabelKey(kind)));
    for (std::size_t index = 0; index < luciole::kArchiveContainerCount; ++index) {
      const auto& type = luciole::kArchiveContainerTypes[index];
      if (type.family != kind) {
        continue;
      }
      Toggle* control = nullptr;
      (*toggles)[index] = nullptr;
      auto row = ui::row(
          {.justify = FlexJustify::End, .width = 180.0F},
          ui::toggle({.out = &control, .onChange = [this, index](bool on) {
                        auto next = m_current.openAsArchive;
                        next.set(index, on);
                        send(P::OpenAsArchive, std::optional(next));
                      }})
      );
      (*toggles)[index] = control;
      auto line = ui::row(
          {.align = FlexAlign::Center,
           .gap = 8.0F,
           .paddingV = settings_rows::kRowPaddingV,
           .minHeight = 0.0F}, // rows without a description stay compact
          ui::label(
              {.text = i18n::tr(type.labelKey), .fontWeight = FontWeight::SemiBold, .maxLines = 2, .flexGrow = 1.0F}
          ),
          std::move(row)
      );
      addSearchRow(line.get(), i18n::tr(type.labelKey), {});
      m_section->addChild(std::move(line));
    }
  }
  m_rows[P::OpenAsArchive.id()] = [this, toggles, off] {
    off->setVisible(!m_current.browseArchives);
    off->setParticipatesInLayout(!m_current.browseArchives);
    for (std::size_t index = 0; index < toggles->size(); ++index) {
      (*toggles)[index]->setCheckedImmediate(m_current.openAsArchive.test(index));
    }
  };
}
