#pragma once

#include "editing/diff_layout.h"
#include "editing/row_cells.h"
#include "incant/engine.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace luciole {
  // A line as a view of changes draws it.
  struct DiffLine {
    incant::Row row;
    editing::RowCells cells;
    std::optional<std::uint8_t> breakBytes; // 0 at the end of a text without a last break, 1 for LF, 2 for CR LF
  };

  // What the engine says of two documents: what changed from one to the other, the lines a view wants, and the words
  // changed within them. Only the lines and words wanted last are held. The view it belongs to hears of news and asks
  // for what it lacks; nothing is asked for otherwise. Main thread only.
  class DiffTexts {
  public:
    enum class News : std::uint8_t {
      Changes, // changes(), lines() and endsWithBreak() are of the texts as they are now
      Lines,   // lines or words wanted have come
      Failure, // failure() says why nothing more comes
    };
    // Stands for the end of a line, whatever its length.
    static constexpr std::uint32_t kLineEnd = std::numeric_limits<std::uint32_t>::max();
    // A stretch of one text, from a byte of its first line to a byte of its last. The line after the last one of the
    // text stands for the text's end.
    struct Piece {
      editing::DiffSide side = editing::DiffSide::Newer;
      std::uint32_t firstLine = 0;
      std::uint32_t firstByte = 0;
      std::uint32_t lastLine = 0;
      std::uint32_t lastByte = 0;
      bool operator==(const Piece&) const = default;
    };
    struct Wanted {
      std::vector<incant::request::LineRange> older;
      std::vector<incant::request::LineRange> newer;
      std::vector<std::uint32_t> words; // changes, by their number
    };

    // Both are open in the same engine and outlive this object, which uses their selections and takes their onStopped.
    DiffTexts(incant::Document& older, incant::Document& newer, std::function<void(News)> news);
    ~DiffTexts();
    DiffTexts(const DiffTexts&) = delete;
    DiffTexts& operator=(const DiffTexts&) = delete;
    DiffTexts(DiffTexts&&) = delete;
    DiffTexts& operator=(DiffTexts&&) = delete;

    // Compares the texts, and again after each change of one of them. An answer to an earlier call is dropped.
    void compare(bool ignoreBlanks);
    // Puts `text` in place of the newer one and compares. With `keep`, a byte of the newer text, keptLine() then tells
    // on which line that place is now.
    void replaceNewer(std::string text, std::optional<std::uint32_t> keep);
    bool comparing() const noexcept { return m_comparing; }

    // The changes heard last, given out once.
    std::vector<editing::DiffChange> takeChanges() { return std::move(m_changes); }
    // Whether each text starts with a byte order mark, which no change tells of.
    bool startsWithMark(editing::DiffSide side) const noexcept {
      return side == editing::DiffSide::Older ? m_olderMark : m_newerMark;
    }
    // Lines of a text; one that ends in a line break has no line after it.
    std::uint32_t lines(editing::DiffSide side) const { return tail(side).lines; }
    // False for a text whose last line has no line break; true for an empty text.
    bool endsWithBreak(editing::DiffSide side) const { return tail(side).endsWithBreak; }
    std::optional<std::uint32_t> keptLine() const noexcept { return m_keptLine; }

    // `changes` are those the numbers in `wanted` stand for.
    void want(Wanted wanted, const std::vector<editing::DiffChange>& changes);
    // Everything wanted has come.
    bool complete() const noexcept;
    const DiffLine* line(editing::DiffSide side, std::uint32_t line) const;
    // None while they have not come, or when a text has no line in the change.
    const incant::Words* words(std::uint32_t change) const;
    std::size_t linesHeld() const;
    std::size_t changesHeld() const noexcept { return m_words.size(); } // with their changed words

    // The text of the pieces one after the other, each on a line of its own. `done` is not called when the texts change
    // or fail first.
    void copy(std::vector<Piece> pieces, std::function<void(std::string)> done);

    // Empty until the engine stopped, failed on a text or turned out to lack what this needs. For the log.
    const std::string& failure() const noexcept { return m_failure; }

  private:
    struct Part {
      std::uint32_t firstLine = 0;
      std::vector<DiffLine> lines;
    };
    struct Side {
      std::vector<incant::request::LineRange> wanted;
      std::vector<incant::request::LineRange> asked; // on the way, or here
      bool owed = false;
      std::vector<Part> parts;
    };
    struct Tail {
      std::uint32_t lines = 0;
      bool endsWithBreak = true;
    };
    struct Copy;

    incant::Document& document(editing::DiffSide side) { return side == editing::DiffSide::Older ? m_older : m_newer; }
    const Tail& tail(editing::DiffSide side) const {
      return side == editing::DiffSide::Older ? m_olderTail : m_newerTail;
    }
    // Sends a request whose answer is wanted only while no other comparison was asked for since. A failure ends all.
    template <typename Answer>
    void ask(incant::Document& document, incant::Request request, std::move_only_function<void(Answer)> done);
    void askTail(editing::DiffSide side);
    void askLines(editing::DiffSide side);
    void askWords(std::uint32_t change, const editing::DiffChange& lines);
    void takeLines(editing::DiffSide side, incant::Lines given);
    void copyPieces(const std::shared_ptr<Copy>& copy);
    void fail(std::string reason);
    void tell(News news);

    incant::Document& m_older;
    incant::Document& m_newer;
    std::function<void(News)> m_news;
    bool m_ignoreBlanks = false;
    bool m_comparing = false;
    std::uint64_t m_run = 0; // comparisons asked for
    std::vector<editing::DiffChange> m_changes;
    Tail m_olderTail;
    Tail m_newerTail;
    std::optional<std::uint32_t> m_keptLine;
    Side m_olderLines;
    Side m_newerLines;
    bool m_olderMark = false;
    bool m_newerMark = false;
    std::map<std::uint32_t, std::optional<incant::Words>> m_words; // none while the answer is owed
    std::string m_failure;
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // answers check it is still there
  };
} // namespace luciole
