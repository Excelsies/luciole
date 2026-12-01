#include "app/page/preview_edit_question.h"

#include "i18n/i18n.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/dialogs/dialog_chrome.h"
#include "ui/style.h"

#include <format>
#include <string>
#include <utility>

namespace luciole {
  namespace {
    constexpr int kSentenceLines = 3;
  } // namespace

  SaveQuestion saveQuestion(
      std::string_view name, std::function<void()> save, std::function<void()> no, std::function<void()> close
  ) {
    SaveQuestion question;
    question.root = ui::column(
        {.align = FlexAlign::Stretch},
        dialogHeader(
            i18n::tr("app.preview-edit-question.save-changes-to-name", "name", name), "device-floppy", std::move(close)
        ),
        ui::label(
            {.out = &question.sentence,
             .color = colorSpecFromRole(ColorRole::Error),
             .maxLines = kSentenceLines,
             .configure = [](Label& label) { label.setUseMarkup(false); }}
        ),
        ui::row(
            {.align = FlexAlign::Center, .justify = FlexJustify::End, .gap = Style::spaceSm},
            ui::button(
                {.out = &question.no, .text = i18n::tr("app.preview-edit-question.no"), .onClick = std::move(no)}
            ),
            ui::button(
                {.out = &question.save,
                 .text = i18n::tr("app.create-controller.save"),
                 .variant = ButtonVariant::Primary,
                 .onClick = std::move(save)}
            )
        )
    );
    applyDialogStyle(*question.root);
    showQuestionSentence(question, {});
    return question;
  }

  SaveQuestion pageSaveQuestion(
      std::string_view name, std::function<void()> save, std::function<void()> no,
      const std::function<void()>& closeDialog
  ) {
    return saveQuestion(
        name, std::move(save),
        [no = std::move(no), closeDialog] {
          no();
          closeDialog();
        },
        closeDialog
    );
  }

  void showQuestionSentence(const SaveQuestion& question, std::string_view sentence) {
    question.sentence->setText(sentence);
    question.sentence->setVisible(!sentence.empty());
    question.sentence->setParticipatesInLayout(!sentence.empty());
  }
} // namespace luciole
