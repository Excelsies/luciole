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

    // The file's new bytes: the text after every edit sent so far. Refused once the text is closed.
    void content(ContentHandler handler);
    // The same for a copy that is not the file: saved() does not count it. A text the engine failed on still gives it,
    // perhaps without part of its last edit.
    void copy(ContentHandler handler);
    // The bytes of the last content(), asked for at `revision`, are in the file.
    void saved(std::uint64_t revision);
    // Takes over what the file holds now, for a text without changes of its own. The selections stay on their text,
    // and what is in view stays there. It can be undone.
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
    // closed() became true; called once.
    std::function<void()> onClosed;

  private:
    void send(Request request, Cause cause);
    void fetch(bool forFile, ContentHandler handler);
    void take(Rows rows, Cause cause);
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

    std::optional<std::uint32_t> m_save;                     // number of the last content()
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // callbacks check it is still there
  };
} // namespace luciole::incant
