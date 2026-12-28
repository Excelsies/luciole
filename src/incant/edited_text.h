#pragma once

#include "incant/engine.h"
#include "incant/moved.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace luciole::incant {
  // The lines an edit may have changed, one beside them included. All above are as they were, and all below only moved.
  struct TouchedLines {
    std::uint32_t first = 0;
    std::uint32_t last = 0; // in the text after the edit
    std::int64_t moved = 0; // by how many lines those below did
    std::int64_t lastBefore() const noexcept { return last - moved; }
    // Another edit came after it; what lies between the two counts as touched as well.
    void add(const TouchedLines& next);
  };

  // One text being edited in the engine, as this side knows it: the rows and the selections heard last, whether an
  // answer is still owed, and whether the text differs from the file. Edits are sent at once and never waited for. The
  // text itself is only in the engine: one that stops takes the unsaved changes with it. Main thread only.
  class EditedText {
  public:
    // What an update of the rows follows from.
    enum class Cause : std::uint8_t {
      Look,   // other lines were asked for, or colors became known
      Motion, // the selections were moved
      Edit,   // the text was changed, or undone
    };
    enum class ContentError : std::uint8_t {
      Lost,    // the engine stopped
      Refused, // the engine still runs and gave no content
    };
    using ContentHandler = std::move_only_function<void(std::expected<std::string, ContentError>)>;

    explicit EditedText(std::shared_ptr<Engine> engine);
    EditedText(const EditedText&) = delete;
    EditedText& operator=(const EditedText&) = delete;
    EditedText(EditedText&&) = delete;
    EditedText& operator=(EditedText&&) = delete;
    ~EditedText() = default;

    // Gives the engine the file's bytes and asks for its first rows. `done` gets the reason when the engine did not
    // take them. The other calls are for an opened text.
    void open(
        std::string_view fileName, std::string content,
        std::move_only_function<void(std::optional<std::string> refusal)> done
    );

    // The engine's name of the language the text is in.
    const std::string& language() const noexcept { return m_language; }
    // The rows, the selections and the caret heard last.
    const Rows& rows() const noexcept { return m_rows; }
    // Changes with every answer that brought rows.
    std::uint64_t heard() const noexcept { return m_heard; }
    // No edit and no motion is unanswered, so positions in rows() are the engine's.
    bool settled() const noexcept { return m_owed == 0; }
    // How many edits and motions were sent, and how many of them the engine has answered, in the same order.
    std::uint64_t sent() const noexcept { return m_sent; }
    std::uint64_t answered() const noexcept { return m_sent - m_owed; }
    // The text differs from the file, or an unanswered edit may make it so.
    bool modified() const noexcept { return m_owedEdits > 0 || m_rows.modified; }
    // Grows with every edit sent.
    std::uint64_t revision() const noexcept { return m_revision; }
    // Grows with every answer to an edit, a reload included.
    std::uint64_t answeredEdits() const noexcept { return m_answeredEdits; }
    // Grows with every answer to an edit after which a line may have another number: by one when only one place of the
    // text was edited, so that all lines below it moved alike, and by more for any other.
    std::uint64_t lineMoves() const noexcept { return m_lineMoves; }
    // What the last answered edit touched; none where only the engine knows, as for an undo or a reload.
    const std::optional<TouchedLines>& touched() const noexcept { return m_touched; }
    // The engine takes no more edits of this text: it stopped, or it failed on this text and only gives a copy.
    bool closed() const noexcept { return m_closed; }
    // The engine is gone, and the text with it.
    bool stopped() const noexcept { return m_document.stopped(); }
    // Whether the engine takes the request of this number.
    bool offers(std::uint8_t operation) const noexcept { return m_document.engine().offers(operation); }
    // Whether the engine has rules to lay this text out by.
    bool formats() const { return offers(request::kFormat) && m_document.engine().formats(m_language); }
    // The engine's program, for work that is better done in another one.
    const std::filesystem::path& program() const noexcept { return m_document.engine().program(); }

    // Asks for these lines; every later answer holds them.
    void look(std::uint32_t firstLine, std::uint32_t lineCount);
    // The same by the rows of a layout, while rows() is in one.
    void look(request::LookFrom from, std::uint32_t which, std::uint32_t above, std::uint32_t count);
    // An answer to look() is on its way.
    bool looking() const noexcept { return m_looks > 0; }

    // Breaks the lines into rows: rows() is in the layout from the answer on that has its number, which is another one
    // each time, and first holds those from `above` rows above the one with the position. Until then, or until a later
    // layout is there, laysOut() is true. onLayoutLost tells that the engine does not have it, or no longer.
    void layOut(const request::Layout& layout, std::uint32_t position, std::uint32_t above, std::uint32_t count);
    bool laysOut() const noexcept { return m_layout != 0 && !m_laidOut; }
    // The number of the one asked for last, 0 after its end.
    std::uint32_t layoutNumber() const noexcept { return m_layout; }
    // Not even an answer that says it takes longer is here.
    bool layoutUnanswered() const noexcept { return m_unanswered > 0; }
    // Gives each line as one row again, from these on.
    void endLayout(std::uint32_t firstLine, std::uint32_t lineCount);
    void move(Request request);
    void edit(Request request);
    // A request that changes nothing, such as follow or copy.
    void ask(Request request, Engine::Handler handler);
    // The uses of a name in this text, each that declares it with the kind of what it declares. The engine gets a copy
    // of the text for it and reads that at once, so this is for a command of the user.
    void scan(std::string name, Engine::Handler handler);
    // Puts these marks in the place of all of the layer's; rows() has those that touch it with the answer.
    void mark(std::uint32_t layer, const std::vector<Mark>& marks);
    // Runs `action` once settled() holds: now, or from the answer that settles it. A closed text drops it.
    void whenSettled(std::move_only_function<void()> action);

    // Runs `action` once rows() is the engine's and settled() holds: now, or later. Until the first rows are heard,
    // rows() does not even tell how many lines there are. A closed text drops it.
    void whenRows(std::move_only_function<void()> action);

    // The file's new bytes: the text after every edit sent so far. Refused once the text is closed.
    void content(ContentHandler handler);
    // The same for a copy that is not the file: saved() does not count it. A text the engine failed on still gives it,
    // perhaps without part of its last edit.
    void copy(ContentHandler handler);
    // The bytes of the last content(), asked for at `revision`, are in the file.
    void saved(std::uint64_t revision);
    // Takes over what the file holds now, for a text without changes of its own. The selections stay on their text.
    // The rows in view keep their numbers, so what is in them moves when rows above them come or go. It can be undone.
    void reload(std::string content);

    std::function<void(Cause cause)> onRows;
    // An edit was answered, a reload included; rows() is still the text before it.
    std::function<void(const Moved& moved)> onMoved;
    // modified() may have changed.
    std::function<void()> onModified;
    // The file was told to hold the text of some revision.
    std::function<void()> onSaved;
    // The engine refused an edit or a motion, in its words; nothing changed.
    std::function<void(const std::string& reason)> onRefused;
    std::function<void()> onLayoutLost;
    // closed() became true; called once.
    std::function<void()> onClosed;

  private:
    void send(Request request, Cause cause);
    void fetch(bool forFile, ContentHandler handler);
    void take(Rows rows, Cause cause);
    void sendLook(Request request);
    void loseLayout();
    // For an edit at the selections in m_rows; one that erases may go on into the lines beside them.
    std::optional<TouchedLines> touchedAtSelections(std::uint32_t lineCount, bool erases) const;
    std::optional<std::uint32_t> lineHolding(std::uint32_t position) const;
    void settle();
    // Closes the text when this answer says that the engine failed on it.
    void heed(const Reply& reply);
    void close();

    Document m_document;
    std::string m_fileName;
    std::string m_language;
    Rows m_rows;
    std::uint64_t m_heard = 0;
    std::uint32_t m_first = 0;
    std::uint32_t m_count = 0;
    std::uint32_t m_looks = 0;      // unanswered
    std::uint32_t m_layout = 0;     // the number of the one asked for last, 0 when there is to be none
    bool m_laidOut = false;         // it is there
    std::uint32_t m_unanswered = 0; // requests for one
    std::optional<Rows> m_unasked;  // came while an answer was owed that may be a refusal
    std::uint64_t m_sent = 0;
    std::uint32_t m_owed = 0;
    std::uint32_t m_owedEdits = 0;
    std::uint64_t m_revision = 0;
    std::uint64_t m_answeredEdits = 0;
    std::uint64_t m_lineMoves = 0;
    std::optional<TouchedLines> m_touched;
    bool m_editedApart = false; // some edit was at several places, so what is undone or done again may be as well
    bool m_opened = false;
    bool m_closed = false;
    std::vector<std::move_only_function<void()>> m_afterwards;
    std::vector<std::move_only_function<void()>> m_uponRows; // for whenRows(), until rows are heard

    std::optional<std::uint32_t> m_save;                     // number of the last content()
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // callbacks check it is still there
  };
} // namespace luciole::incant
