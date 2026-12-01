#include "i18n/i18n.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/dialogs/settings_dialog.h"
#include "ui/dialogs/settings_dialog_rows.h"

#include <string>
#include <utility>

void SettingsDialog::addWorkbenchCard(std::function<void()> clearVisits) {
  using P = luciole::BrowserPreference;
  // Choices first, then the switches, then the audio visualizer with the visual it depends on.
  card(i18n::tr("ui.settings-dialog-workbench.workbench"));
  addChoice(
      P::WorkbenchInstrument, i18n::tr("ui.settings-dialog-workbench.instrument"),
      {{i18n::tr("ui.settings-dialog-workbench.nest"), luciole::WorkbenchInstrument::Nest},
       {i18n::tr("ui.settings-dialog-workbench.iris"), luciole::WorkbenchInstrument::Iris},
       {i18n::tr("ui.settings-dialog-workbench.atlas"), luciole::WorkbenchInstrument::Atlas}},
      i18n::tr("ui.settings-dialog-workbench.shape-that-shows-what-lies-in-folder")
  );
  addChoice(
      P::WorkbenchRibbon, i18n::tr("ui.settings-dialog-workbench.ribbon"),
      {{i18n::tr("ui.settings-dialog-workbench.flame-graph"), luciole::WorkbenchRibbon::Flame},
       {i18n::tr("ui.settings-dialog-workbench.flow"), luciole::WorkbenchRibbon::Flow},
       {i18n::tr("ui.settings-dialog-workbench.ladder"), luciole::WorkbenchRibbon::Ladder}},
      i18n::tr("ui.settings-dialog-workbench.levels-above-folder")
  );
  addChoice(
      P::WorkbenchSizeBy, i18n::tr("ui.settings-dialog-workbench.size-by"),
      {{i18n::tr("common.size"), luciole::WorkbenchMeasure::Bytes},
       {i18n::tr("ui.settings-dialog-workbench.files"), luciole::WorkbenchMeasure::Files},
       {i18n::tr("ui.settings-dialog-workbench.items"), luciole::WorkbenchMeasure::Items},
       {i18n::tr("ui.settings-dialog-workbench.recent-changes"), luciole::WorkbenchMeasure::Modified},
       {i18n::tr("ui.settings-dialog-workbench.visits"), luciole::WorkbenchMeasure::Visits},
       {i18n::tr("ui.settings-dialog-workbench.equal"), luciole::WorkbenchMeasure::Equal}},
      i18n::tr("ui.settings-dialog-workbench.what-size-of-piece-stands-for")
  );
  addChoice(
      P::WorkbenchColorBy, i18n::tr("ui.settings-dialog-workbench.color-by"),
      {{i18n::tr("common.type"), luciole::WorkbenchColor::Type},
       {i18n::tr("common.size"), luciole::WorkbenchColor::Bytes},
       {i18n::tr("ui.settings-dialog-workbench.visits"), luciole::WorkbenchColor::Visits},
       {i18n::tr("common.modified"), luciole::WorkbenchColor::Modified}},
      i18n::tr("ui.settings-dialog-workbench.what-color-of-piece-stands-for")
  );
  addFraction(
      P::WorkbenchEmphasis, i18n::tr("ui.settings-dialog-workbench.emphasis"), 1.0, 0.01,
      i18n::tr("ui.settings-dialog-workbench.at-0-every-entry-is-equal-at")
  );
  addChoice(
      P::WorkbenchPreviewPlace, i18n::tr("ui.settings-dialog-workbench.preview-placement"),
      {{i18n::tr("ui.settings-dialog-workbench.jump-ahead-if-narrow"),
        luciole::WorkbenchPreviewPlace::JumpAheadWhenNarrow},
       {i18n::tr("ui.settings-dialog-workbench.always-jump-ahead"), luciole::WorkbenchPreviewPlace::JumpAheadAlways},
       {i18n::tr("ui.settings-dialog-workbench.hide-if-narrow"), luciole::WorkbenchPreviewPlace::HiddenWhenNarrow}},
      i18n::tr("ui.settings-dialog-workbench.where-file-s-preview-is-shown")
  );
  addBool(
      P::WorkbenchStrips, i18n::tr("ui.settings-dialog-workbench.ancestor-strips"),
      i18n::tr("ui.settings-dialog-workbench.narrow-bands-beside-list-one-per-folder")
  );
  addBool(
      P::RecordVisits, i18n::tr("ui.settings-dialog-workbench.record-visits"),
      i18n::tr("ui.settings-dialog-workbench.how-often-and-how-recently-folders-are")
  );
  const std::string title = i18n::tr("ui.settings-dialog-workbench.recorded-visits");
  const std::string subtitle = i18n::tr("ui.settings-dialog-workbench.forgets-every-saved-and-unsaved-visit-count");
  auto row = ui::row(
      {.align = FlexAlign::Center,
       .gap = 8.0F,
       .paddingV = settings_rows::kRowPaddingV,
       .minHeight = Style::controlHeight},
      settings_rows::rowCopy(title, subtitle),
      ui::button(
          {.out = &m_clearVisits,
           .text = i18n::tr("ui.settings-dialog-workbench.clear-visit-history"),
           .variant = ButtonVariant::Default,
           .minWidth = 180.0F, // no maximum: the text grows with the system font
           .onClick = std::move(clearVisits)}
      )
  );
  addSearchRow(row.get(), title, subtitle);
  m_section->addChild(std::move(row));
  addBool(
      P::WorkbenchAudioVisualizer, i18n::tr("ui.settings-dialog-workbench.audio-visualizer"),
      i18n::tr("ui.settings-dialog-workbench.sound-file-in-preview-shows-visual-while")
  );
  Choices<luciole::AudioVisualKind> visuals;
  for (const auto kind : luciole::kAudioVisualKinds) {
    visuals.emplace_back(i18n::tr(luciole::audioVisualLabelKey(kind)), kind);
  }
  addChoice(
      P::WorkbenchAudioVisual, i18n::tr("ui.settings-dialog-workbench.visual"), visuals,
      i18n::tr("ui.settings-dialog-workbench.what-sound-file-shows-while-it-plays")
  );
}
