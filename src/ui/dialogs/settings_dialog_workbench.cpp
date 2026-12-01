#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/dialogs/settings_dialog.h"
#include "ui/dialogs/settings_dialog_rows.h"

#include <string>
#include <utility>

void SettingsDialog::addWorkbenchCard(std::function<void()> clearVisits) {
  using P = luciole::BrowserPreference;
  // Choices first, then the switches, then the audio visualizer with the visual it depends on.
  card("Workbench");
  addChoice(
      P::WorkbenchInstrument, "Instrument",
      {{"Nest", luciole::WorkbenchInstrument::Nest},
       {"Iris", luciole::WorkbenchInstrument::Iris},
       {"Atlas", luciole::WorkbenchInstrument::Atlas}},
      "The shape that shows what lies in the folder"
  );
  addChoice(
      P::WorkbenchRibbon, "Ribbon",
      {{"Flame Graph", luciole::WorkbenchRibbon::Flame},
       {"Flow", luciole::WorkbenchRibbon::Flow},
       {"Ladder", luciole::WorkbenchRibbon::Ladder}},
      "The levels above the folder"
  );
  addChoice(
      P::WorkbenchSizeBy, "Size by",
      {{"Size", luciole::WorkbenchMeasure::Bytes},
       {"Files", luciole::WorkbenchMeasure::Files},
       {"Items", luciole::WorkbenchMeasure::Items},
       {"Recent Changes", luciole::WorkbenchMeasure::Modified},
       {"Visits", luciole::WorkbenchMeasure::Visits},
       {"Equal", luciole::WorkbenchMeasure::Equal}},
      "What the size of a piece stands for"
  );
  addChoice(
      P::WorkbenchColorBy, "Color by",
      {{"Type", luciole::WorkbenchColor::Type},
       {"Size", luciole::WorkbenchColor::Bytes},
       {"Visits", luciole::WorkbenchColor::Visits},
       {"Modified", luciole::WorkbenchColor::Modified}},
      "What the color of a piece stands for"
  );
  addFraction(
      P::WorkbenchEmphasis, "Emphasis", 1.0, 0.01,
      "At 0% every entry is equal; at 100% sizes keep their true proportion"
  );
  addChoice(
      P::WorkbenchPreviewPlace, "Preview Placement",
      {{"Jump Ahead If Narrow", luciole::WorkbenchPreviewPlace::JumpAheadWhenNarrow},
       {"Always Jump Ahead", luciole::WorkbenchPreviewPlace::JumpAheadAlways},
       {"Hide If Narrow", luciole::WorkbenchPreviewPlace::HiddenWhenNarrow}},
      "Where a file's preview is shown"
  );
  addBool(P::WorkbenchStrips, "Ancestor Strips", "Narrow bands beside the list, one per folder above");
  addBool(P::RecordVisits, "Record Visits", "How often and how recently folders are entered and files opened");
  const std::string title = "Recorded Visits";
  const std::string subtitle = "Forgets every saved and unsaved visit count";
  auto row = ui::row(
      {.align = FlexAlign::Center,
       .gap = 8.0F,
       .paddingV = settings_rows::kRowPaddingV,
       .minHeight = Style::controlHeight},
      settings_rows::rowCopy(title, subtitle),
      ui::button(
          {.out = &m_clearVisits,
           .text = "Clear Visit History",
           .variant = ButtonVariant::Default,
           .minWidth = 180.0F, // no maximum: the text grows with the system font
           .onClick = std::move(clearVisits)}
      )
  );
  addSearchRow(row.get(), title, subtitle);
  m_section->addChild(std::move(row));
  addBool(P::WorkbenchAudioVisualizer, "Audio Visualizer", "A sound file in the preview shows a visual while it plays");
  Choices<luciole::AudioVisualKind> visuals;
  for (const auto kind : luciole::kAudioVisualKinds) {
    visuals.emplace_back(std::string(luciole::audioVisualLabel(kind)), kind);
  }
  addChoice(P::WorkbenchAudioVisual, "Visual", visuals, "What a sound file shows while it plays");
}
