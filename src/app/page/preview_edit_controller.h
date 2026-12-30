#pragma once

#include "app/page/preview_edit_listing.h"
#include "app/page/preview_edit_rename.h"
#include "app/page/preview_edit_session.h"
#include "app/page/text_target.h"
#include "config/text_formatters.h"
#include "editing/edit_gate.h"
#include "fs/cancel_token.h"
#include "fs/directory_entries.h"
#include "fs/location.h"
#include "fs/user_file_save.h"
#include "incant/protocol.h"
#include "render/scene/input_area.h"
#include "ui/workbench/column_preview_view.h"

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class TextClipboard;

namespace luciole {
  class DirectoryModel;
  class TextPlaceService;
} // namespace luciole

namespace luciole {
  struct EditableTable;
  struct EditableText;
  class EngineEditSession;
  struct EngineFile;
  struct NamesLeftOut;
  class TableEditSession;

  // Editing a file in a Workbench column preview, by the rules of editing::EditGate: the edit bar, the read for
  // editing, the save, and the one question "Save Changes to <name>?" when unsaved changes are left. It belongs to
  // the page and outlives the column preview it is attached to, so a question still opens, and Save still writes from
  // the model, after another view mode took the view away. Main context only.
  //
  // The column preview attaches its view and asks before it follows another target; the page offers keys, asks
  // before it goes, and calls onFrame() once per frame. The question is shown through the hooks: its answers come
  // back through the Question's callbacks.
  class PreviewEditController {
  public:
    // One showing of the question.
    struct Question {
      std::string name;
      std::string sentence; // why a save failed; empty for none
      std::function<void()> save;
      // The question closed without Save: No, its close button, Escape.
      std::function<void()> closed;
      // No was chosen; called before `closed`, which tells a choice from closing the question without one.
      std::function<void()> no;
      // The question is whether to replace a file that changed on disk; `sentence` says so, `save` replaces it.
      bool replaces = false;
      bool missing = false; // with `replaces`: the file is gone, and `save` writes it anew
      bool saves = true;    // false when a save could write nothing, and then none is offered
    };

    // Find All Uses of a name of the edited file, or its declarations in others when `places` are of these.
    struct Uses {
      Location file;
      incant::Places places;                                // in the text being edited
      std::function<void(const TextTarget& target)> choose; // goes there; may be called later
      // Of a search for declarations, which may go to one by itself: to be kept until that is decided.
      std::optional<EditorLine::Turn> turn = std::nullopt;
      std::function<void()> listed = nullptr; // the search has found the first one, so there is one to choose
    };

    // Rename the name of the places, in the text being edited and in other files.
    struct Renaming {
      Location file;
      incant::Places places;
      std::filesystem::path program; // the engine's
      std::function<void(std::string from, RenameChoice choice, NameChange::Listener listener)> start;
      std::function<void()> stop; // the listener goes, whether anything was started or not
    };

    // All are required.
    struct Hooks {
      std::function<void()> frameNeeded;
      std::function<std::uint32_t()> modifiers; // KeyMod bits held now
      TextClipboard* clipboard = nullptr;
      // Whether `area` has the keyboard, and giving it the keyboard.
      std::function<bool(const InputArea& area)> focused;
      std::function<void(InputArea& area)> focus;
      // Giving the focus to the file list, when the editor that had it closes or its slot goes out of sight. The keys
      // are the list's then only when the user closed the editor (`asked`).
      std::function<void(bool asked)> focusList;
      // The listing listed `file` anew after a save replaced it: the list's cursor, gone with the old entry, goes back
      // to it.
      std::function<void(const Location& file)> reveal;
      // The list's selection goes back to `file`, the edited one, after a dismissed close kept it; false when the
      // listing does not hold it.
      std::function<bool(const Location& file)> select;
      // A save wrote `file`: a listing that cannot watch its files, as Recent, lists it anew.
      std::function<void(const Location& file)> saved;
      // Whether the question can be shown now, showing it (true when it is shown), a failed save's sentence in the
      // shown question, and closing it.
      std::function<bool()> mayAsk;
      std::function<bool(Question question)> ask;
      std::function<void(const std::string& sentence, bool saves)> tell; // shows these in the open question
      std::function<void()> dismiss;
      // A menu of the editor's commands at a place in the scene, the uses of a name, and showing another file in the
      // list with the cursor on it: in `list`, or in its folder when there is none.
      std::function<void(std::vector<std::vector<EditorCommand>> groups, LayoutRect at)> menu;
      std::function<void(Uses uses)> uses;
      std::function<void(const Location& file, const std::optional<Location>& list)> open;
      // Shows the view that holds the editor again, when another one took its place.
      std::function<void()> showEditor;
      // Whether the list shows the recent files and `file` is one of them.
      std::function<bool(const Location& file)> listsRecent;
      // Optional: a frame for what only the pointer changed in the editor, which needs no layout. Without it such a
      // frame is asked for as any other.
      std::function<void()> redrawNeeded = nullptr;
      // Optional: the user's scripts, to run one on the edited file, which has no unsaved changes then. Without it the
      // editor's menu does not offer them.
      std::function<void(const Location& file, std::size_t row, int id)> scripts = nullptr;
      // Optional: whether the list has the file. Scripts run on one it has; without this every file is taken as one.
      std::function<bool(const Location& file)> listed = nullptr;
      // Optional: opens the address of a link the user clicked, a web page or a mail address.
      std::function<void(const Location& address)> link = nullptr;
      // Optional: a key that waited for what the editor was doing goes to the editor, or to its menu or dialog; false
      // when neither has the keyboard. Without it only the editor gets such keys.
      std::function<bool(const InputArea::KeyData& key)> lateKey = nullptr;
      // Optional: the same for text of an input method.
      std::function<bool(const TextInputEdit& edit)> lateText = nullptr;
      // Optional: a file is on its way to the editor, and what is typed from now on is not for the list.
      std::function<void()> awaited = nullptr;
      // Optional: asks for a new name and for the places to put it in.
      std::function<void(Renaming renaming)> rename = nullptr;
      // Optional: which files the list does not show, so that the text is not left for one of them.
      std::function<NamesLeftOut()> leftOut = nullptr;
      // Optional: whether a window of the editor's can open now, which none does in the place of what the user opened
      // since.
      std::function<bool()> mayOpen = nullptr;
      // Optional: keeps whether long lines are wrapped, in prose or in code. Without it the menu does not offer it.
      std::function<void(bool prose, bool on)> wrapChosen = nullptr;
    };

    // What the column preview does for the editor.
    struct Slot {
      std::function<void()> release;           // let its content go: the editor's view takes its place
      std::function<void()> closed;            // the editor closed: show the latest target, freshly loaded
      std::function<void()> uncover = nullptr; // what covers the slot gives way to the editor
    };

    // Throws std::invalid_argument when a hook is empty.
    explicit PreviewEditController(Hooks hooks);
    ~PreviewEditController();
    PreviewEditController(const PreviewEditController&) = delete;
    PreviewEditController& operator=(const PreviewEditController&) = delete;
    PreviewEditController(PreviewEditController&&) = delete;
    PreviewEditController& operator=(PreviewEditController&&) = delete;

    // The column preview's side.
    // `view` shows the edit bar and, while a file is edited, the editor; it stays until detach().
    void attach(ColumnPreviewView& view, Slot slot);
    // The view goes: when a file is edited this is a leave, and the question opens from the next onFrame().
    void detach();
    // The encoding the preview shows the file in when it is not UTF-8, by its converter's name ("WINDOWS-1252"); empty
    // when it is UTF-8 or the preview shows no text. The file is edited as text in that encoding and saved back in it,
    // when all of it reads and writes back as the same bytes; the read for editing says if not. Call it before offer(),
    // which reads for the encoding set.
    void setShownEncoding(std::string_view charset);
    // What a save wrote in an encoding that is not UTF-8, once: the file, the revision written and the encoding. The
    // preview keeps it as the encoding the file is shown in, at the size and time the save gave the file.
    struct SavedEncoding {
      Location file;
      UserFileIdentity identity;
      std::string charset;
    };
    std::optional<SavedEncoding> takeSavedEncoding();
    // Whether text files are edited through the text engine. Without an engine, or once it failed to take a file, they
    // open in the built-in editor and the log says why.
    void setUsesEngine(bool uses);
    // Whether that editor marks what changed since the last commit beside the line numbers.
    void setMarksChanges(bool marks);
    // Whether that editor offers names while one is typed.
    void setCompletesWhileTyping(bool completes);
    // The user's programs to format texts with.
    void setFormatters(const TextFormatters& formatters);
    // Whether that editor wraps long lines, in Markdown and plain text and in other files.
    void setWraps(bool prose, bool code);
    // How often that editor copies an unsaved text, for files opened from now on.
    void setCopyInterval(std::chrono::milliseconds interval) noexcept { m_copyInterval = interval; }
    // Keeps where each file was left, and opens it there again. `places` outlives this; none for not.
    void setPlaces(TextPlaceService* places) noexcept { m_places = places; }
    // The edited file is about to go with its page.
    void keepPlace();
    // The file the slot shows as text or as a table now, or none; a new file is checked for editing off the main
    // context. CSV and TSV files are edited as tables, XLSX and ODS files are not edited.
    void offer(const DirectoryEntry* entry);
    // Before the slot follows its target: `aimed` is the file the columns preview, `entry` its listing entry, `shown`
    // whether the slot is on screen and `covered` whether the expanded instrument hides it. True when the slot may
    // follow; false while the editor keeps it: the target is the edited file, or another one while the question about
    // leaving it is open. Another target and a covered slot are leaves; a slot the layout hides keeps the editor out
    // of sight, with the keyboard in the list, until it shows again.
    bool follow(const std::optional<Location>& aimed, const DirectoryEntry* entry, bool shown, bool covered);
    // The target is to stay on the edited file when the list's cursor goes: while it is edited, and after a save
    // until the listing lists it anew and the cursor is put back.
    bool holdsCursor() const noexcept { return m_listed.has_value(); }
    // For a page whose list no Workbench follows: what `model` lists of the file edited last. A save replaces the
    // file, so the list lists it anew under another entry and loses its cursor; the cursor goes back to the file once
    // it is listed anew. Called once per frame; nothing to do while a file is edited or none was saved.
    void watch(const DirectoryModel& model);
    // The page went out of sight: the editor's view frees its textures and keeps its place and text.
    void setShown(bool shown);
    // Once per frame before layout, with the preview's content text size.
    void update(float textSize);

    // The page's side, behind PageEditing.
    bool textFocused() const;
    // A key offered to the editor first. The page shortcuts that leave the file (leavesEditedFile) are not taken: the
    // page runs them as it runs the buttons' actions.
    bool key(const InputArea::KeyData& key);
    // Every key comes here first: true when it is kept until what the editor is doing is done, which may be to open
    // another file. `popup` tells whether a menu or dialog has the keyboard.
    bool keeps(const InputArea::KeyData& key, bool popup);
    // Text of an input method that comes while a file is on its way: true when it is kept for that one.
    bool keepsText(const TextInputEdit& edit);
    // The user went to the list or to another folder: the file that was to be edited is only shown, what was typed for
    // it is given up, and the list is no longer on its way back to the edited file.
    void stay();
    // What the bar said of the keys before was read.
    void heard();
    // Gives the editor the keyboard, when it is on screen.
    void refocus();
    // Whether what is typed may be done later than it is typed: by the editor there is, or was last, or is to come.
    bool lags() const { return m_lags; }
    // Whether the user still waits for this file.
    bool awaits(const Location& file) const;
    // The list of its folder does not show it.
    std::string missing(const Location& file);
    // An open table cell field commits first, so its text counts.
    bool unsaved();
    bool saving() const { return m_gate.saving() || renaming(); }
    // The edited file changed on disk and is being read again.
    bool reloading() const noexcept { return m_reload.has_value(); }
    // The file being edited, or none.
    const std::optional<Location>& file() const noexcept { return m_file; }
    // Changes to a file of the drive at `root` are not saved yet, or a save of one or a program that formats one is
    // running.
    bool unsavedIn(const Location& root);
    bool savingIn(const Location& root) const;
    // Files are being changed for a new name.
    bool renaming() const noexcept { return m_nameChange != nullptr; }
    // True when the page may go now; otherwise the question opens and `resume` runs once it is answered No, or
    // Save and the save succeeded.
    // Closing the question without choosing No means stay: the changes and the editor stay, the list goes back to the
    // file, and `resume` runs with the changes still unsaved. Every request waiting with it is given up too.
    bool leave(std::function<void()> resume);
    // The page is deactivated while the question is shown: its popup closes without an answer and the question is
    // shown again by onFrame() once the page can show it.
    void keepQuestion();
    // Shows a question that waits.
    void onFrame();
    // Goes to a position in a file: in the edited one at once, and any other is opened and edited there, after the
    // question about unsaved changes. The place left is where Go Back leads.
    void goTo(const Location& file, std::uint32_t position);

    const editing::EditGate& gate() const noexcept { return m_gate; }
    // The lines or the cells of `file` as it is on disk, while it is edited; empty ones when they are not known.
    std::optional<FileShape> shapeOf(const Location& file) const {
      return m_file == file ? std::optional(m_fileShape) : std::nullopt;
    }

  private:
    // preview_edit_order.cpp
    // A file that was to be edited is only shown, and what was typed for it is given up.
    void dropAwaited();
    // A file is on its way to the editor, and what is typed meanwhile is for it.
    void waitForEditor();
    // It will not come; what was typed for it is given up.
    void stopWaiting();
    // Whether a file is still on its way; no longer than it may take.
    bool waitsForEditor();
    // Keys wait for something before them, typed for this text and not for a file that is on its way.
    bool typedHere() const;
    // Before a leave or the end of a save: such keys are text that is not saved, and the question waits for them.
    void countTyped();
    // They are done: whether there is something to save is the text's to say again.
    void takeTyped();
    // The file is being left and what was typed for it is still being done: that goes into its text, though the
    // keyboard is elsewhere by now.
    bool leaving() const { return m_session && m_typedAhead && m_gate.pending() > 0; }
    // A question is open that is not answered yet, or whose answer does not lead to another file.
    bool asksNow() const;
    bool late(const InputArea::KeyData& key);
    bool lateText(const TextInputEdit& edit);
    void remark(const std::string& sentence);
    // Keys were dropped. The bar says so, for long enough to be read, with the reason if it says one already.
    void tellOfLost();
    static bool tellsOfLost(const std::string& sentence);
    // The sentence, and that keys were lost when the bar says so and nobody had the time to read it.
    std::string withUnread(const std::string& sentence) const;
    // The command led nowhere, for this reason: what was typed after it is dropped, and the bar says so for long
    // enough to be read.
    void goesNowhere(const std::string& sentence);
    // Whether a window can open. If not, what was typed for it is dropped.
    bool opensWindow();
    // A sentence that says as well in which text the user still is, for as long.
    void staysHere(const std::string& sentence);

    // preview_edit_places.cpp
    // A place in a file that is not open yet, for as long as the user can be waiting for it.
    struct Destination {
      TextTarget place;
      std::chrono::steady_clock::time_point until;
    };
    void travel(TextTarget to, bool back);
    // Leaves the edited file, asking about its changes, for the place in another one.
    void depart(TextTarget to, std::optional<TextTarget> from, bool back);
    void left(std::optional<TextTarget> from, bool back);
    void findUses(incant::Places places);
    // preview_edit_rename.cpp
    void renameName(incant::Places places);
    bool renamingIn(const Location& root) const;
    void goBack();
    void arrive();

    enum class QuestionState : std::uint8_t { None, Wanted, Shown };

    struct Offer {
      DirectoryEntry entry;
      bool checked = false;
      std::string reason;  // why it cannot be edited; empty when it can
      bool probes = false; // the reason comes from reading the file, which depends on the encoding shown
    };

    // offer(), enable(), unsaved(), the table's opened() and settle() are in preview_edit_table.cpp.
    void enable();
    void startProbe();
    void restartProbe();
    void opened(std::expected<EditableText, std::string> text);
    void opened(std::expected<EditableTable, std::string> table);
    // preview_edit_engine_offer.cpp: the text engine for this file, or none when the built-in editor takes it; why the
    // file is too large for the editor it gets, or nothing; and going on without the engine.
    void opened(std::expected<EngineFile, std::string> file);
    std::optional<std::filesystem::path> engineFor(const DirectoryEntry& entry);
    std::string tooLarge(const DirectoryEntry& entry);
    void giveUpEngine(const std::string& reason);
    // The same for this file only.
    void passOver(const std::string& reason);
    void enableBuiltIn();
    // Of the application, for the editor's menu.
    std::vector<EditorCommand> moreCommands();
    void chooseWrap(bool prose, bool on);
    // The read that enables editing ended; true when it refused, which the bar then says, or the gate did.
    bool refusedOpening(const std::string* reason);
    void begin(
        std::unique_ptr<PreviewEditSession> session, const UserFileIdentity& identity, std::filesystem::path place,
        std::string notice
    );
    // Commits text typed into a table's cell field, before a save or a leave asks about changes.
    void settle();
    void save();
    // Writes the session's bytes; a text that cannot be written as the file is ends the save with its sentence.
    // What a question about leaving says before any save: nothing, unless the engine failed.
    std::string closedQuestionSentence() const;
    bool copyWritten() const {
      return m_copied && m_session->savesCopy() && m_copied->revision == m_session->revision();
    }
    void startSave();
    void stop();
    void saved(UserFileSaveResult result);
    // preview_edit_replace.cpp
    // What a save found in the place of the file. The user is told of it and asked, and only that may be replaced.
    struct OnDisk {
      bool missing = false;
      UserFileIdentity revision; // unless it is missing
      bool operator==(const OnDisk&) const = default;
    };
    // `said` is closedQuestionSentence() as it was when Save was asked for.
    void saveBytes(
        std::expected<std::string, std::string> bytes, const std::optional<OnDisk>& agreed, const std::string& said
    );
    void changedUnderSave(const UserFileSaveResult& result);
    void tellOf(const OnDisk& found);
    bool replaceQuestionShown() const { return m_replacing && m_replacing->question == QuestionState::Shown; }
    std::string sentenceOnDisk(bool leaves) const;
    // The file changed while the user is asked: the question becomes one about what is there now.
    void updateQuestion();
    // There is nothing to ask any more, for this reason.
    void withdrawQuestion(const std::string& sentence);
    void askToReplace();
    void replaceChanged(const OnDisk& asked);
    // Over this revision only.
    void write(std::string bytes, const UserFileIdentity& revision);
    void writeAnew(std::string bytes);
    void writeCopy(std::string bytes);
    void questionClosed();
    // The question was closed: true when that was no choice, and the user stays with the file.
    bool dismissed();
    // The list, the folder and the keyboard go back to the edited file.
    void comeBack();
    void requestLeave();
    void apply(const editing::GateResult& result);
    void failed(const std::string& sentence);
    void closeQuestion();
    void close();
    // preview_edit_reload.cpp: the edited file changed on disk.
    void changedElsewhere();
    void takeReloaded(std::expected<EngineFile, std::string> file);
    void cancelReload();
    void showView();
    // The slot is on screen and the editor has it: it shows, with the keyboard if it is still owed that.
    void showHeld();
    // Shows the edited text as it reads, or as it is edited.
    void showFormatted(bool formatted);
    void dropView();
    void listed(const DirectoryEntry& entry);
    void refresh();
    ColumnPreviewEditBar bar() const;

    Hooks m_hooks;
    editing::EditGate m_gate;
    ColumnPreviewView* m_view = nullptr;
    Slot m_slot;
    std::optional<Offer> m_offer;
    std::string m_shownEncoding;
    std::optional<SavedEncoding> m_savedEncoding;
    CancelToken m_probe;
    std::optional<CancelToken> m_opening; // the read that enables editing
    bool m_usesEngine = false;
    bool m_engineGivenUp = false;
    // The file the engine last refused, and what the user is still to be told of it.
    struct PassedOver {
      Location file;
      std::string notice;
    };
    std::optional<PassedOver> m_passedOver;
    bool m_marksChanges = false;
    bool m_completesWhileTyping = false;
    TextFormatters m_formatters;
    bool m_wrapsProse = false;
    bool m_wrapsCode = false;
    std::optional<std::chrono::milliseconds> m_copyInterval; // of the engine's sessions; their own when unset
    TextPlaceService* m_places = nullptr;
    std::string m_engineMissing;                        // why there is no engine, as last logged
    std::unique_ptr<EngineEditSession> m_engineOpening; // while the engine takes the file
    // The file being edited.
    std::unique_ptr<PreviewEditSession> m_session;
    TableEditSession* m_table = nullptr; // m_session while it edits a table
    std::optional<Location> m_file;
    // The file the list aims at while the selection could not go back to m_file: its leave waits for another aim.
    std::optional<std::optional<Location>> m_heldAim;
    bool m_holding = false;
    // Going back to m_file, until the list names it again: no other aim is a leave until then.
    std::optional<std::chrono::steady_clock::time_point> m_returnsUntil;
    bool m_takesKeyboard = false; // the editor has the keyboard once it is shown again
    bool m_aimedAt = false;       // the slot followed m_file last, so the user did not move from it
    bool m_fromRecent = false;    // m_file was edited from the list of recent files
    void endHold() {
      m_returnsUntil.reset();
      m_holding = false;
      m_heldAim.reset();
    }
    std::string m_name;
    UserFileIdentity m_identity;
    std::filesystem::path m_place; // the file its name led to when it was opened, which is the one that is saved
    Node* m_editorNode = nullptr;  // the session's view while the slot holds it
    std::string m_notice;
    std::string m_refusal; // why the last save wrote nothing, in the place of the notice until the next save or edit
    // Why the last command came to nothing, or that keys were lost, in the place of the notice until the next key.
    std::string m_remark;
    std::chrono::steady_clock::time_point m_remarkStays; // and until then, or a pause in what is typed, in any case
    // The file edited, and after editing the file saved last until the listing lists it anew.
    std::optional<EditedListing> m_listed;
    std::vector<TextTarget> m_history; // the places jumped away from, the last one at the end
    std::optional<Destination> m_destination;
    std::shared_ptr<EditorLine> m_line = std::make_shared<EditorLine>();
    std::optional<EditorLine::Turn> m_editorComes;
    std::optional<CancelToken> m_looksAhead; // the look at a file before the edited one is left for it
    bool m_lags = false;                     // see lags()
    bool m_stops = false;                    // the user closes the editor, perhaps after a question
    // Whether the dialog that looks for a declaration has one to choose; gone with that dialog.
    std::weak_ptr<bool> m_declarationListed;
    bool m_editorShown = false;
    bool m_hadKeyboard = false; // the editor had the keyboard in its last shown frame
    bool m_leaving = false;
    bool m_typedAhead = false; // keys that wait were counted as unsaved text
    bool m_noChosen = false;   // No was pressed, as against Escape or the close button
    // The save.
    FileShape m_fileShape; // of the file on disk
    FileShape m_savingShape;
    CancelToken m_saveToken;
    std::optional<CancelToken> m_reload; // the read of a file that changed on disk
    // The copy written of a text whose engine failed, so that no second one is, and what a question says of it.
    struct Copied {
      std::uint64_t revision = 0;
      std::string notice;  // for the bar
      std::string leaving; // for a question about leaving
      // A question tells of it, so the text stays unsaved until the editor closes or a save is asked for again.
      bool asked = false;
    };
    std::optional<Copied> m_copied;
    std::uint64_t m_saveRevision = 0;
    std::string m_saveRemark;
    // What the user is told of the file, with the question about replacing it: neither is there without the other. The
    // question about leaving tells it too, and then this one is None, or Wanted once that one is over.
    struct Replacing {
      OnDisk told;
      std::optional<OnDisk> before = std::nullopt; // what the user was told before that
      QuestionState question = QuestionState::None;
    };
    std::optional<Replacing> m_replacing;
    std::optional<OnDisk> m_agreed;  // what the next save may replace, or write anew when it is missing
    std::uint32_t m_fileMode = 0600; // the permissions it had when it was read, for writing it anew
    // The question.
    QuestionState m_question = QuestionState::None;
    std::string m_questionSentence;
    std::vector<std::function<void()>> m_resumes;
    std::unique_ptr<NameChange> m_nameChange;
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // answers from workers check it is still there
  };
} // namespace luciole
