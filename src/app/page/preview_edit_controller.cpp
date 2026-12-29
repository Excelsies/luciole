#include "app/page/preview_edit_controller.h"

#include "app/page/preview_edit_engine.h"
#include "app/page/preview_edit_keys.h"
#include "app/page/preview_edit_text.h"
#include "app/page/workbench_session.h"
#include "browser/directory_model.h"
#include "core/deferred_call.h"
#include "fs/location_within.h"
#include "i18n/i18n.h"
#include "render/scene/node.h"

#include <format>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace luciole {
  namespace {
    constexpr std::string_view kChangedOnDiskKey = "editing.save.changed-while-edited";
    constexpr std::string_view kChangedAskedOnSaveKey = "editing.engine.changed-while-edited";
  } // namespace

  PreviewEditController::PreviewEditController(Hooks hooks) : m_hooks(std::move(hooks)) {
    if (!m_hooks.frameNeeded
        || !m_hooks.modifiers
        || m_hooks.clipboard == nullptr
        || !m_hooks.focused
        || !m_hooks.focus
        || !m_hooks.focusList
        || !m_hooks.reveal
        || !m_hooks.select
        || !m_hooks.saved
        || !m_hooks.mayAsk
        || !m_hooks.ask
        || !m_hooks.tell
        || !m_hooks.dismiss
        || !m_hooks.menu
        || !m_hooks.uses
        || !m_hooks.open
        || !m_hooks.showEditor
        || !m_hooks.listsRecent) {
      throw std::invalid_argument("A preview editor needs every hook.");
    }
    m_line->onKey = [this](const InputArea::KeyData& pressed) { return late(pressed); };
    m_line->onText = [this](const TextInputEdit& edit) { return lateText(edit); };
    m_line->onGivenUp = [this](std::size_t) { tellOfLost(); };
    m_line->onEmptied = [this] { m_hooks.frameNeeded(); };
  }

  PreviewEditController::~PreviewEditController() {
    keepPlace();
    // A leave that waits for the answer goes on without it: the edit goes with the page.
    for (auto& resume : std::exchange(m_resumes, {})) {
      DeferredCall::callLater(std::move(resume));
    }
    m_probe.cancel();
    if (m_opening) {
      m_opening->cancel();
    }
    if (m_looksAhead) {
      m_looksAhead->cancel();
    }
    m_saveToken.cancel();
    cancelReload();
    if (m_view != nullptr) {
      dropView();
      m_view->onEnableEditing = {};
      m_view->onSave = {};
      m_view->onStopEditing = {};
      m_view->onShowFormatted = {};
      m_view->onContentLeaves = {};
      m_view->setKeepsKeyboard(false);
    }
  }

  void PreviewEditController::attach(ColumnPreviewView& view, Slot slot) {
    detach();
    m_view = &view;
    m_slot = std::move(slot);
    view.onEnableEditing = [this] { enable(); };
    view.onSave = [this] { save(); };
    view.onStopEditing = [this] { stop(); };
    view.onShowFormatted = [this](bool formatted) { showFormatted(formatted); };
    view.onContentLeaves = [this] {
      if (m_editorNode != nullptr && m_view->content() == m_editorNode) {
        m_session->dropView();
        m_editorNode = nullptr;
      }
    };
    // The pane's controls leave the keyboard with the editor while a file is edited.
    view.setKeepsKeyboard(m_session != nullptr);
    refresh();
  }

  void PreviewEditController::refocus() {
    if (auto* area = m_editorNode != nullptr && m_editorShown ? m_session->focusArea() : nullptr) {
      m_hooks.focus(*area);
    }
  }

  void PreviewEditController::detach() {
    if (m_view == nullptr) {
      return;
    }
    settle();
    dropView();
    m_view->onEnableEditing = {};
    m_view->onSave = {};
    m_view->onStopEditing = {};
    m_view->onShowFormatted = {};
    m_view->onContentLeaves = {};
    m_view->setEditBar({});
    m_view->setKeepsKeyboard(false);
    m_view = nullptr;
    m_slot = {};
    m_aimedAt = false;
    offer(nullptr);
    requestLeave();
  }

  bool PreviewEditController::follow(
      const std::optional<Location>& aimed, const DirectoryEntry* entry, bool shown, bool covered
  ) {
    if (m_listed && aimed == m_listed->file()) {
      // A file the listing does not hold now, as under a filter, says nothing about the disk.
      if (entry != nullptr) {
        listed(*entry);
      }
    } else if (!m_session) {
      m_listed.reset(); // another target: the cursor went with it
    }
    if (!m_session) {
      return true;
    }
    m_aimedAt = aimed == m_file;
    if (aimed == m_file && (shown || !covered)) {
      endHold(); // the list names the edited file again: the hold has nothing left to wait for
      if (shown) {
        showHeld();
      } else if (textFocused()) {
        m_hooks.focusList(false); // keys typed now must not edit text out of sight
      }
      setShown(shown);
      return false;
    }
    setShown(shown);
    if (m_returnsUntil) {
      if (std::chrono::steady_clock::now() < *m_returnsUntil) {
        return false;
      }
      m_returnsUntil.reset();
      m_holding = true;
    }
    if (m_holding) {
      if (shown) {
        showHeld(); // the list cannot show the file, so nothing else brings the editor back
      }
      if (!m_heldAim) {
        m_heldAim = aimed;
      }
      if (aimed == *m_heldAim) {
        return false;
      }
      endHold();
    }
    requestLeave();
    return !m_session;
  }

  void PreviewEditController::showHeld() {
    showView();
    setShown(true);
    if (std::exchange(m_takesKeyboard, false)) {
      refocus();
    }
  }

  void PreviewEditController::watch(const DirectoryModel& model) {
    // The list that is returned to is shown.
    const auto& shownList = model.snapshot().location;
    if (m_returnsUntil
        && m_listed
        && model.snapshot().status == DirectoryStatus::Ready
        && (m_fromRecent ? shownList && shownList->isRecent() : shownList == m_listed->folder())) {
      if (!rowOf(model, m_listed->file())) {
        // Without the file, so the list cannot go back to it: the next other aim is a leave.
        m_returnsUntil.reset();
        m_holding = true;
      } else if (m_fromRecent) {
        (void)m_hooks.select(m_listed->file()); // the list opened anew, whose items are not the file by address
      }
    }
    if (!m_listed || m_session) {
      return;
    }
    // Recent lists files kept in other folders: its items are this file's listing.
    const auto& listing = model.snapshot().location;
    if (listing != m_listed->folder() && !(listing && listing->isRecent())) {
      m_listed.reset(); // another folder: the file is not this list's
      return;
    }
    // A file the listing does not hold now, as under a filter, says nothing about the disk.
    if (const auto row = rowOf(model, m_listed->file())) {
      listed(*model.entry(*row));
    }
  }

  void PreviewEditController::setShown(bool shown) {
    if (m_editorNode == nullptr || shown == m_editorShown) {
      return;
    }
    m_editorShown = shown;
    m_session->setShown(shown);
    // The page dropped its keyboard focus when it went out of sight; the editor that had it takes it back.
    if (auto* area = shown && m_hadKeyboard ? m_session->focusArea() : nullptr) {
      m_hooks.focus(*area);
    }
  }

  void PreviewEditController::update(float textSize) {
    if (m_editorNode != nullptr && m_editorShown) {
      m_hadKeyboard = textFocused();
      m_session->update(textSize);
    }
  }

  bool PreviewEditController::textFocused() const {
    const auto* area = m_editorNode != nullptr ? m_session->focusArea() : nullptr;
    return area != nullptr && m_hooks.focused(*area);
  }

  bool PreviewEditController::key(const InputArea::KeyData& key) {
    if (key.pressed) {
      heard();
    }
    return m_editorNode != nullptr && !leavesEditedFile(key.sym, key.modifiers) && m_session->key(key);
  }

  bool PreviewEditController::unsavedIn(const Location& root) {
    return m_file && locationWithin(*m_file, root) && unsaved();
  }

  bool PreviewEditController::savingIn(const Location& root) const {
    const bool busy = m_gate.saving() || (m_session && m_session->working());
    return (busy && m_file && locationWithin(*m_file, root)) || renamingIn(root);
  }

  void PreviewEditController::keepQuestion() {
    if (m_question == QuestionState::Shown) {
      m_question = QuestionState::Wanted;
    }
    if (replaceQuestionShown()) {
      m_replacing->question = QuestionState::Wanted;
    }
  }

  void PreviewEditController::onFrame() {
    if (m_session && m_listed && m_listed->changedOnDisk(m_identity, m_gate.saving())) {
      m_hooks.saved(*m_file); // the list is read anew, as after a save
      changedElsewhere();
    }
    takeTyped();
    if (m_typedAhead) {
      return; // no question takes the keyboard before the keys for the text are done
    }
    askToReplace();
    if (m_question != QuestionState::Wanted || !m_gate.asking() || !m_hooks.mayAsk()) {
      return;
    }
    const auto alive = std::weak_ptr<int>(m_alive);
    Question question{
        .name = m_name,
        .sentence = m_questionSentence,
        .save =
            [this, alive] {
              if (!alive.expired()) {
                apply(m_gate.answer(editing::Answer::Save));
              }
            },
        .closed =
            [this, alive] {
              if (!alive.expired()) {
                questionClosed();
              }
            },
        .no =
            [this, alive] {
              if (!alive.expired()) {
                m_noChosen = true;
              }
            },
    };
    question.saves = !m_session->losesChanges();
    if (m_hooks.ask(std::move(question))) {
      m_question = QuestionState::Shown;
    }
  }

  void PreviewEditController::opened(std::expected<EditableText, std::string> text) {
    if (refusedOpening(text ? nullptr : &text.error())) {
      return;
    }
    const auto identity = text->identity;
    const auto place = text->place;
    auto notice = text->facts.mixedEndings ? mixedEndingsNotice(text->facts.lineEnding) : std::string();
    if (m_passedOver && m_passedOver->file == m_offer->entry.location()) {
      if (auto why = std::exchange(m_passedOver->notice, {}); !why.empty()) {
        notice = notice.empty() ? std::move(why) : std::format("{} {}", why, notice);
      }
    }
    begin(std::make_unique<TextEditSession>(std::move(*text), m_offer->entry.name), identity, place, std::move(notice));
  }

  bool PreviewEditController::refusedOpening(const std::string* reason) {
    m_opening.reset();
    if (!m_offer) {
      stopWaiting();
      return true;
    }
    if (reason != nullptr) {
      stopWaiting();
      m_offer->reason = *reason;
      refresh();
      m_hooks.frameNeeded();
      return true;
    }
    return m_gate.enable(true).refusal != editing::Refusal::None;
  }

  void PreviewEditController::begin(
      std::unique_ptr<PreviewEditSession> session, const UserFileIdentity& identity, std::filesystem::path place,
      std::string notice
  ) {
    const auto entry = std::move(m_offer->entry);
    m_offer.reset();
    m_file = entry.location();
    m_name = entry.displayName();
    m_identity = identity;
    m_place = std::move(place);
    m_listed.emplace(entry, m_hooks.frameNeeded);
    m_fromRecent = m_hooks.listsRecent(*m_file);
    // Not every list follows its files: the recent files and search results do not.
    m_listed->watch(m_place);
    m_fileShape = session->openedShape();
    m_leaving = false;
    m_notice = std::move(notice);
    m_refusal.clear();
    // What was typed for this file and lost is told of still; where the user was before is not.
    m_remark = tellsOfLost(m_remark) ? i18n::tr("editing.keys.given-up") : std::string();
    m_session = std::move(session);
    m_lags = m_session->lags();
    if (m_view != nullptr) {
      m_view->setKeepsKeyboard(true);
    }
    showView();
    refocus();
    arrive();
    refresh();
    m_hooks.frameNeeded();
  }

  void PreviewEditController::stop() {
    if (m_session) {
      dropAwaited();
      settle();
      m_stops = true;
      countTyped();
      apply(m_gate.stop());
    }
  }

  void PreviewEditController::questionClosed() {
    if (m_question != QuestionState::Shown) {
      return;
    }
    m_question = QuestionState::None;
    m_agreed.reset(); // only the question that said the file changed may let a save replace it
    if (m_replacing && m_replacing->question == QuestionState::Wanted) {
      m_hooks.frameNeeded(); // the question about replacing the file waited for this one
    } else {
      m_replacing.reset();
    }
    if (dismissed()) {
      return;
    }
    const auto result = m_gate.answer(editing::Answer::No);
    if (result.refusal == editing::Refusal::SaveRunning) {
      m_question = QuestionState::Wanted; // closed while its save runs: no answer, it comes back
      return;
    }
    apply(result);
  }

  void PreviewEditController::apply(const editing::GateResult& result) {
    if (result.refusal != editing::Refusal::None) {
      return;
    }
    if (result.closeQuestion) {
      closeQuestion();
    }
    if (result.openQuestion) {
      m_question = QuestionState::Wanted;
      m_questionSentence = closedQuestionSentence();
    }
    if (result.notice == editing::Notice::SaveFailed) {
      failed(result.sentence);
    } else if (result.notice == editing::Notice::ChangedOnDisk && !m_session->savesCopy()) {
      m_notice = i18n::tr(m_session->mayReplaceChanged() ? kChangedAskedOnSaveKey : kChangedOnDiskKey);
    }
    if (result.startSave) {
      startSave();
    }
    if (result.closeEditor) {
      close();
    }
    if (result.proceed != editing::Proceed::None) {
      // Never from inside the popup's own close: the page goes on from the main loop.
      for (auto& resume : std::exchange(m_resumes, {})) {
        DeferredCall::callLater(std::move(resume));
      }
    }
    // A leave that still waits after the save it was answered with has its question again.
    if (m_gate.asking() && !m_gate.saving() && m_question == QuestionState::None) {
      m_question = QuestionState::Wanted;
    }
    refresh();
    if (m_question == QuestionState::Wanted) {
      m_hooks.frameNeeded(); // onFrame() shows it, also when the view is gone and nothing else draws
    }
  }

  std::string PreviewEditController::closedQuestionSentence() const {
    if (!m_session->savesCopy()) {
      return {};
    }
    return copyWritten() ? m_copied->leaving : m_session->closedSentence();
  }

  void PreviewEditController::failed(const std::string& sentence) {
    if (!m_gate.asking()) {
      m_notice.clear();
      m_refusal = sentence;
      return;
    }
    m_questionSentence = sentence;
    if (m_question == QuestionState::Shown) {
      m_hooks.tell(sentence, !m_session->losesChanges());
    }
  }

  void PreviewEditController::closeQuestion() {
    m_questionSentence.clear();
    m_noChosen = false;
    if (std::exchange(m_question, QuestionState::None) == QuestionState::Shown) {
      m_hooks.dismiss();
    }
  }

  void PreviewEditController::close() {
    const bool keyboard = m_editorNode != nullptr && m_editorShown && (m_hadKeyboard || textFocused());
    // What was typed after the user closed it was not meant for the list, and neither is another file on its way.
    const bool asked = std::exchange(m_stops, false) && !m_line->waits() && !m_editorComes;
    keepPlace();
    dropView();
    m_table = nullptr;
    cancelReload();
    m_session.reset();
    endHold(); // a hold belongs to the edit it was set for
    m_agreed.reset();
    m_replacing.reset();
    m_copied.reset();
    m_typedAhead = false;
    if (m_view != nullptr) {
      m_view->setKeepsKeyboard(false);
    }
    m_file.reset();
    m_notice.clear();
    m_refusal.clear();
    if (m_listed) {
      m_listed->unwatch();
      if (!m_listed->awaited()) {
        m_listed.reset();
      }
    }
    m_leaving = false;
    refresh();
    if (m_slot.closed) {
      m_slot.closed();
    }
    if (keyboard) {
      m_hooks.focusList(asked); // its input area went with the editor
    }
  }

  void PreviewEditController::showView() {
    if (m_view == nullptr || !m_session || m_editorNode != nullptr) {
      return;
    }
    m_slot.release();
    auto view = m_session->makeView(
        *m_hooks.clipboard,
        PreviewEditEvents{
            .edited =
                [this] {
                  m_refusal.clear();
                  apply(m_gate.setDirty(m_session->modified()));
                },
            .saveRequested = [this] { save(); },
            .escape = [this] { stop(); },
            .refused =
                [this](const std::string& sentence) {
                  remark(sentence);
                  if (m_session->savesCopy() && replaceQuestionShown()) {
                    withdrawQuestion(closedQuestionSentence()); // Save replaces nothing from now on
                  } else if (m_gate.asking() && !m_gate.saving() && m_session->savesCopy()) {
                    failed(closedQuestionSentence()); // the engine failed while the question is open
                  }
                },
            .frameNeeded = [this] { m_hooks.frameNeeded(); },
            .redrawNeeded = m_hooks.redrawNeeded,
            .modifiers = [this] { return m_hooks.modifiers(); },
            .focusWanted = [this](InputArea& area) { m_hooks.focus(area); },
            .menuWanted =
                [this](auto groups, LayoutRect at) {
                  if (opensWindow()) {
                    m_hooks.menu(std::move(groups), at);
                  }
                },
            .usesWanted = [this](incant::Places uses) { findUses(std::move(uses)); },
            .renameWanted =
                m_hooks.rename ? std::function([this](incant::Places uses) { renameName(std::move(uses)); }) : nullptr,
            .declarationWanted =
                [this](std::string name) {
                  findUses({.of = incant::PlacesOf::Declarations, .name = std::move(name), .places = {}});
                },
            .jumping = [this](
                           std::uint32_t position
                       ) { left(TextTarget{.file = *m_file, .position = position, .name = {}}, false); },
            .goBack = [this] { goBack(); },
            .mayGoBack = [this] { return !m_history.empty(); },
            .line = m_line,
            .leaving = [this] { return leaving(); },
            .wrapWanted = m_hooks.wrapChosen
                ? [this, alive = std::weak_ptr<int>(m_alive)](bool prose, bool on) {
                    if (!alive.expired()) {
                      chooseWrap(prose, on);
                    }
                  }
                : std::function<void(bool, bool)>(),
            .actions = [this](std::uint32_t) { return moreCommands(); },
            .formattedWanted = [this](bool formatted) { showFormatted(formatted); },
            .linkOpened =
                [this](const std::string& address) {
                  if (m_hooks.link) {
                    m_hooks.link(Location::fromAddress(address));
                  }
                },
            .typedAhead = [this] { return typedHere(); },
        }
    );
    m_editorNode = view.get();
    m_editorShown = true;
    m_hadKeyboard = false;
    m_view->setContent(std::move(view));
    refresh(); // whether the text can be shown formatted is known with the view
  }

  void PreviewEditController::showFormatted(bool formatted) {
    if (m_editorNode == nullptr) {
      return;
    }
    const bool keyboard = textFocused();
    m_session->setFormatted(formatted);
    if (keyboard) {
      refocus(); // each of the two views has its own area for the keys
    }
    refresh();
    m_hooks.frameNeeded();
  }

  void PreviewEditController::dropView() {
    if (m_editorNode == nullptr) {
      return;
    }
    m_view->setContent(nullptr); // onContentLeaves does the rest
  }

  void PreviewEditController::listed(const DirectoryEntry& entry) {
    const auto seen = m_listed->see(entry, m_identity, m_gate.saving());
    if (seen.relisted) {
      m_hooks.reveal(m_listed->file());
    }
    if (seen.changed && m_session) {
      changedElsewhere();
    }
    if (!m_session && !m_listed->awaited()) {
      m_listed.reset();
    }
  }

  void PreviewEditController::refresh() {
    if (m_view != nullptr) {
      m_view->setEditBar(bar());
    }
  }
} // namespace luciole
