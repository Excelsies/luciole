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
  SaveQuestion saveQuestion(
      std::string_view name, std::function<void()> save, std::function<void()> no, std::function<void()> close
  ) {
    SaveQuestion question;
    question.saves = std::make_shared<bool>(true);
    // The close button takes `close`, and so does the button for Save while there is nothing to save.
    auto saveOrClose = [saves = question.saves, save = std::move(save), close] { *saves ? save() : close(); };
    question.root = ui::column(
        {.align = FlexAlign::Stretch},
        dialogHeader(
            i18n::tr("editing.save-question.title", "name", name), "device-floppy", std::move(close), &question.title
        ),
        ui::label(
            {.out = &question.sentence,
             .color = colorSpecFromRole(ColorRole::Error),
             .maxLines = 0, // all of it: it may end with a long name and what Save does
             .configure = [](Label& label) { label.setUseMarkup(false); }}
        ),
        ui::row(
            {.align = FlexAlign::Center, .justify = FlexJustify::End, .gap = Style::spaceSm},
            ui::button(
                {.out = &question.no, .text = i18n::tr("editing.save-question.discard"), .onClick = std::move(no)}
            ),
            ui::button(
                {.out = &question.save,
                 .text = i18n::tr("create.dialog.save"),
                 .variant = ButtonVariant::Primary,
                 .onClick = std::move(saveOrClose)}
            )
        )
    );
    applyDialogStyle(*question.root);
    showQuestionSentence(question, {});
    return question;
  }

  void asksToReplace(const SaveQuestion& question, std::string_view name, bool missing) {
    question.title->setText(
        i18n::tr(missing ? "editing.replace-question.write-title" : "editing.replace-question.title", "name", name)
    );
    question.save->setText(i18n::tr(missing ? "create.dialog.save" : "editing.replace-question.replace"));
    question.no->setText(i18n::tr("editing.replace-question.keep-editing"));
  }

  void offersSave(const SaveQuestion& question, bool saves) {
    if (std::exchange(*question.saves, saves) != saves) {
      question.save->setText(i18n::tr(saves ? "create.dialog.save" : "editing.replace-question.keep-editing"));
    }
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
