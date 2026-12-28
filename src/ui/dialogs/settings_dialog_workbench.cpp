#include "i18n/i18n.h"
#include "incant/engine_path.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/dialogs/settings_dialog.h"
#include "ui/dialogs/settings_dialog_rows.h"

#include <string>
#include <utility>

void SettingsDialog::addWorkbenchCard(std::function<void()> clearVisits) {
  using P = luciole::BrowserPreference;
  // Choices first, then the switches, then the audio visualizer with the visual it depends on.
  card(i18n::tr("settings.workbench.title"));
  addChoice(
      P::WorkbenchInstrument, i18n::tr("settings.workbench-instrument.label"),
      {{i18n::tr("workbench.instrument.nest"), luciole::WorkbenchInstrument::Nest},
       {i18n::tr("workbench.instrument.iris"), luciole::WorkbenchInstrument::Iris},
       {i18n::tr("workbench.instrument.atlas"), luciole::WorkbenchInstrument::Atlas}},
      i18n::tr("settings.workbench-instrument.hint")
  );
  addChoice(
      P::WorkbenchRibbon, i18n::tr("settings.workbench-ribbon.label"),
      {{i18n::tr("workbench.ribbon.flame"), luciole::WorkbenchRibbon::Flame},
       {i18n::tr("workbench.ribbon.flow"), luciole::WorkbenchRibbon::Flow},
       {i18n::tr("workbench.ribbon.ladder"), luciole::WorkbenchRibbon::Ladder}},
      i18n::tr("settings.workbench-ribbon.hint")
  );
  addChoice(
      P::WorkbenchSizeBy, i18n::tr("settings.workbench-size-by.label"),
      {{i18n::tr("common.size"), luciole::WorkbenchMeasure::Bytes},
       {i18n::tr("settings.workbench-size-by.files"), luciole::WorkbenchMeasure::Files},
       {i18n::tr("common.items"), luciole::WorkbenchMeasure::Items},
       {i18n::tr("settings.workbench-size-by.recent-changes"), luciole::WorkbenchMeasure::Modified},
       {i18n::tr("settings.workbench-size-by.visits"), luciole::WorkbenchMeasure::Visits},
       {i18n::tr("settings.workbench-size-by.equal"), luciole::WorkbenchMeasure::Equal}},
      i18n::tr("settings.workbench-size-by.hint")
  );
  addChoice(
      P::WorkbenchColorBy, i18n::tr("settings.workbench-color-by.label"),
      {{i18n::tr("common.type"), luciole::WorkbenchColor::Type},
       {i18n::tr("common.size"), luciole::WorkbenchColor::Bytes},
       {i18n::tr("settings.workbench-size-by.visits"), luciole::WorkbenchColor::Visits},
       {i18n::tr("common.modified"), luciole::WorkbenchColor::Modified}},
      i18n::tr("settings.workbench-color-by.hint")
  );
  addFraction(
      P::WorkbenchEmphasis, i18n::tr("settings.workbench-emphasis.label"), 1.0, 0.01,
      i18n::tr("settings.workbench-emphasis.hint")
  );
  addChoice(
      P::WorkbenchPreviewPlace, i18n::tr("settings.workbench-preview-place.label"),
      {{i18n::tr("settings.workbench-preview-place.jump-ahead-if-narrow"),
        luciole::WorkbenchPreviewPlace::JumpAheadWhenNarrow},
       {i18n::tr("settings.workbench-preview-place.jump-ahead-always"),
        luciole::WorkbenchPreviewPlace::JumpAheadAlways},
       {i18n::tr("settings.workbench-preview-place.hide-if-narrow"), luciole::WorkbenchPreviewPlace::HiddenWhenNarrow}},
      i18n::tr("settings.workbench-preview-place.hint")
  );
  addBool(P::WorkbenchStrips, i18n::tr("settings.workbench-strips.label"), i18n::tr("settings.workbench-strips.hint"));
  addBool(P::RecordVisits, i18n::tr("settings.record-visits.label"), i18n::tr("settings.record-visits.hint"));
  const std::string title = i18n::tr("settings.visit-history.label");
  const std::string subtitle = i18n::tr("settings.visit-history.hint");
  auto row = ui::row(
      {.align = FlexAlign::Center,
       .gap = 8.0F,
       .paddingV = settings_rows::kRowPaddingV,
       .minHeight = Style::controlHeight},
      settings_rows::rowCopy(title, subtitle),
      ui::button(
          {.out = &m_clearVisits,
           .text = i18n::tr("settings.visit-history.button"),
           .variant = ButtonVariant::Default,
           .minWidth = 180.0F, // no maximum: the text grows with the system font
           .onClick = std::move(clearVisits)}
      )
  );
  addSearchRow(row.get(), title, subtitle);
  m_section->addChild(std::move(row));
  addBool(
      P::WorkbenchAudioVisualizer, i18n::tr("settings.audio-visualizer-switch.label"),
      i18n::tr("settings.audio-visualizer-switch.hint")
  );
  // Looked for once, each time the dialog is opened.
  const bool engine = luciole::incant::findEngine(luciole::incant::EnginePlaces::fromProcess()).has_value();
  addBool(
      P::WorkbenchIncantEditor, i18n::tr("settings.incant-editor.label"),
      i18n::tr(engine ? "settings.incant-editor.hint" : "settings.incant-editor.missing")
  );
  addBool(
      P::WorkbenchCompleteWhileTyping, i18n::tr("settings.complete-while-typing.label"),
      i18n::tr("settings.complete-while-typing.hint")
  );
  addBool(P::WorkbenchWrapText, i18n::tr("settings.wrap-text.label"), i18n::tr("settings.wrap-text.hint"));
  addBool(P::WorkbenchWrapCode, i18n::tr("settings.wrap-code.label"), i18n::tr("settings.wrap-code.hint"));
  addBool(P::WorkbenchShowChanges, i18n::tr("settings.show-changes.label"), i18n::tr("settings.show-changes.hint"));
  addChoice(
      P::WorkbenchDiffView, i18n::tr("settings.diff-view.label"),
      {{i18n::tr("diff-view.bar.inline"), luciole::WorkbenchDiffView::Inline},
       {i18n::tr("diff-view.bar.side-by-side"), luciole::WorkbenchDiffView::SideBySide}},
      i18n::tr("settings.diff-view.hint")
  );
  Choices<luciole::AudioVisualKind> visuals;
  for (const auto kind : luciole::kAudioVisualKinds) {
    visuals.emplace_back(i18n::tr(luciole::audioVisualLabelKey(kind)), kind);
  }
  addChoice(
      P::WorkbenchAudioVisual, i18n::tr("settings.audio-visual-kind.label"), visuals,
      i18n::tr("settings.audio-visual-kind.hint")
  );
}
