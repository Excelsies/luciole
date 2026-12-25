#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// The messages exchanged with incant-engine: requests are built here and replies are read here. A frame is a length and
// that many bytes; numbers are 32-bit little-endian. Positions are byte offsets in a document's text after any byte
// order mark, and lines count from 0.
namespace luciole::incant {
  // The engine ends when it is sent a longer frame, and every text with it.
  inline constexpr std::size_t kRequestLimit = std::size_t{257} * 1024 * 1024;
  // A longer answer is damaged. The engine keeps texts below half of it.
  inline constexpr std::size_t kReplyLimit = std::size_t{512} * 1024 * 1024;

  struct Selection {
    std::uint32_t anchor = 0;
    std::uint32_t head = 0;
    std::uint32_t start() const { return anchor < head ? anchor : head; }
    std::uint32_t end() const { return anchor < head ? head : anchor; }
    bool empty() const { return anchor == head; }
    bool operator==(const Selection&) const = default;
  };

  enum class TokenKind : std::uint8_t {
    Comment,
    String,
    Escape,
    Number,
    Keyword,
    Type,
    Function,
    Constant,
    Name,
    Property,
    Annotation,
    Directive,
    Operator,
    Punctuation,
  };

  // Bytes [start, end) of a row's text. A kind this version does not know is read as Name.
  struct Token {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    TokenKind kind = TokenKind::Name;
    bool operator==(const Token&) const = default;
  };

  struct Row {
    std::uint32_t position = 0; // of the row's first byte
    std::uint32_t line = 0;     // of the text
    std::uint32_t indent = 0;   // cells before the text
    // In a layout, bytes and cells of each character by turns; none when all are one byte in one cell.
    std::string characters;
    bool goesOn = false;       // the line does, in the next row
    bool goneOn = false;       // the row starts inside its line
    std::string text;          // valid UTF-8 without its line ending
    bool colored = false;      // the tokens are known, not a guess
    bool cut = false;          // the line goes on after the text
    std::vector<Token> tokens; // in order, inside the text
  };

  enum class PlaceKind : std::uint8_t {
    Module,
    Type,
    Function,
    Variable,
    Parameter,
    Member,
    Import,
    Match = 254,
    Use = 255,
  };

  struct Place {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    std::uint32_t line = 0;
    std::uint32_t depth = 0;
    PlaceKind kind = PlaceKind::Use;
    std::string text; // of the line
  };

  // Why a request got no answer. The engine sends the first five; Stopped is this side's, for an engine that ended.
  enum class FailureReason : std::uint8_t {
    Refused,     // the request cannot be done; the message says why
    Document,    // the engine failed on this document, which only gives a copy now
    TextChanged, // the text changed before the answer was found
    Superseded,  // a later request of the kind took its place
    Closed,      // the document was closed
    Stopped = 255,
  };
  struct Failure {
    std::string message;
    FailureReason reason = FailureReason::Refused;
  };
  struct Opened {
    std::string language;
    bool crlf = false;
  };
  // Something of the host's on bytes [start, end) of a document, which stays on its text through every edit. The layer
  // keeps the marks of one purpose apart, and the id means what the host wants.
  struct Mark {
    std::uint32_t layer = 0;
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    std::uint32_t id = 0;
    bool changed = false; // text inside it did, since it was put there
    bool operator==(const Mark&) const = default;
  };
  struct Marks {
    std::vector<Mark> marks;
  };
  struct Rows {
    std::uint32_t document = 0;
    std::uint32_t lineCount = 1;
    bool modified = false;
    std::vector<Selection> selections;
    // The head of the selection that moved last; the column counts bytes.
    std::uint32_t caretLine = 0;
    std::uint32_t caretColumn = 0;
    // Of the layout the rows are in; 0 for none, when each line is one row. Rows are numbered from the top of the text,
    // without those of hidden lines.
    std::uint32_t layout = 0;
    std::uint32_t caretPosition = 0;  // only in a layout
    std::vector<std::uint32_t> below; // for each line listed in the layout, the first row below it
    std::uint32_t rowCount = 1;
    std::uint32_t caretRow = 0;
    std::uint32_t firstRow = 0;
    std::vector<Row> rows;
    std::vector<Mark> marks; // those that touch the rows
  };
  enum class PlacesOf : std::uint8_t { Declarations, Uses, Outline, Matches };
  struct Places {
    PlacesOf of = PlacesOf::Uses;
    std::string name;
    std::vector<Place> places;
  };
  struct Content {
    std::uint32_t save = 0;
    std::string bytes;
  };
  struct Done {};
  // An .editorconfig: the path of the document's file below the folder it is in, with a / between folders.
  struct ConfigFile {
    std::string path;
    std::string content;
  };
  // What a text is cleaned of: blanks at line ends, and all but one line break at its end, which is added if missing.
  struct TidyOptions {
    bool lineEnds = false;
    bool textEnd = false;
  };
  // What the .editorconfig files say of a document. The engine follows what they say of indents and line breaks.
  struct Style {
    TidyOptions tidies;         // for the application, which asks for it before a save
    std::uint32_t tabWidth = 0; // cells; 0 when they do not say
  };
  struct Copied {
    bool wholeLines = false;
    std::string text;
  };

  // What an engine can do, for a host that needs more than the first engines had. `operations` are the numbers of the
  // requests it takes.
  struct Language {
    std::string name;
    bool formats = false;  // the engine can format it
    bool comments = false; // it has comments to put lines in and out of
    bool operator==(const Language&) const = default;
  };
  struct Hello {
    std::string version;
    std::vector<std::uint8_t> operations;
    std::vector<Language> languages;
  };
  // Rows asked for by read(), in the parts asked for; a part past the end begins at the last line.
  struct Lines {
    struct Part {
      std::uint32_t firstLine = 0;
      std::vector<Row> rows;
      std::vector<Mark> marks; // that touch them
    };
    std::uint32_t lineCount = 1;
    std::vector<Part> parts;
  };
  enum class ChangeKind : std::uint8_t { Text, Blanks, LineBreaks };
  // Lines of the older document that became lines of the newer one; either count may be 0, but not both.
  struct Change {
    std::uint32_t olderFirst = 0;
    std::uint32_t olderCount = 0;
    std::uint32_t newerFirst = 0;
    std::uint32_t newerCount = 0;
    ChangeKind kind = ChangeKind::Text;
    bool operator==(const Change&) const = default;
  };
  // An answer holds no more of them than this. When there are more, the last one covers all the rest.
  inline constexpr std::size_t kMostChanges = 20'000;
  // They ascend, with as many unchanged lines between two of them in both documents, and at least one.
  struct Changes {
    std::vector<Change> changes;
    // Whether each text starts with a byte order mark, which is in no line and so in no change.
    bool olderMark = false;
    bool newerMark = false;
  };
  // Bytes [start, end) of a document.
  struct Span {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    bool operator==(const Span&) const = default;
  };
  // What differs within one change. With nothing on either side, all of its lines do.
  struct Words {
    std::vector<Span> older;
    std::vector<Span> newer;
  };

  enum class BracketState : std::uint8_t {
    None,       // no bracket is at the place
    Pair,       // `partner` is the other one
    Alone,      // it has no partner
    OutOfReach, // its partner is too far away to be looked for
  };
  struct Bracket {
    BracketState state = BracketState::None;
    std::uint32_t position = 0;
    std::uint32_t partner = 0;
    bool operator==(const Bracket&) const = default;
  };
  // What a run of text is, as bits.
  struct RunStyle {
    static constexpr std::uint8_t kStrong = 1;
    static constexpr std::uint8_t kEmphasis = 2;
    static constexpr std::uint8_t kStrikethrough = 4;
    static constexpr std::uint8_t kCode = 8;
    static constexpr std::uint8_t kLink = 16;
    static constexpr std::uint8_t kImage = 32; // the text is its description, which may be empty
    static constexpr std::uint8_t kHtml = 64;  // a tag or a comment of the source, never to be interpreted
  };

  struct TextRun {
    std::uint8_t style = 0;
    std::string text; // a line break in it is one to draw
    // Indexes in the targets, for a run with the bit.
    std::uint32_t link = 0;
    std::uint32_t image = 0;
    bool operator==(const TextRun&) const = default;
  };
  using MarkdownText = std::vector<TextRun>;

  enum class BlockKind : std::uint8_t {
    Paragraph,
    Heading,
    Quote,
    ListItem,
    Code,
    Table,
    Rule,
    Image, // a text of one run that is an image
    FrontMatter,
  };
  enum class CellAlign : std::uint8_t { None, Left, Center, Right };
  enum class TaskState : std::uint8_t { None, Open, Done };

  struct CodeLine {
    std::string text;
    std::vector<Token> tokens; // in order, inside the text
  };

  // A part of a Markdown document. Quotes and list items come before the blocks they hold, which are one deeper.
  struct Block {
    BlockKind kind = BlockKind::Paragraph;
    std::uint8_t depth = 0;
    std::uint8_t level = 0; // of a heading, from 1
    bool numbered = false;  // a list item, which has the number then
    TaskState task = TaskState::None;
    std::uint32_t number = 0;
    std::uint32_t firstLine = 0;
    std::uint32_t lastLine = 0;
    std::uint32_t codeLine = 0; // the source line of the first line of code
    MarkdownText text;
    std::string language; // of code, by the engine's name or as the source has it
    std::vector<CodeLine> code;
    std::vector<CellAlign> alignments;
    std::vector<std::vector<MarkdownText>> rows; // of a table, the head first; one may have fewer cells than others
  };

  struct Blocks {
    std::vector<Block> blocks;        // their first lines never fall
    std::vector<std::string> targets; // of links and images, as the document has them: any scheme, any path
  };

  enum class FoldKind : std::uint8_t { Block, Comment, Imports, Section };
  // The lines after the first one through the last one are those to hide.
  struct Fold {
    std::uint32_t firstLine = 0;
    std::uint32_t lastLine = 0;
    FoldKind kind = FoldKind::Block;
    bool operator==(const Fold&) const = default;
  };
  // They ascend, and no two start on one line.
  struct Folds {
    std::vector<Fold> folds;
  };

  // Names of a text that start with what is before a position, bytes [start, end), nearest first.
  struct Names {
    struct Name {
      std::string text;
      TokenKind kind = TokenKind::Name; // what it is at its nearest place
      bool operator==(const Name&) const = default;
    };
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    std::vector<Name> names;
  };

  using Reply = std::variant<
      Failure, Opened, Rows, Places, Content, Done, Copied, Hello, Lines, Changes, Words, Marks, Bracket, Folds, Blocks,
      Names, Style>;

  struct NumberedReply {
    std::uint32_t request = 0; // 0 for one that was not asked for
    Reply reply;
  };

  // Reads the bytes of one frame. Every length and count is checked against the bytes that are there; text must be
  // valid UTF-8, except a content, and tokens must lie in their row in order. The error says what is wrong.
  std::expected<NumberedReply, std::string> readReply(std::string bytes);

  enum class Direction : std::uint8_t { Backward, Forward };
  enum class EraseUnit : std::uint8_t { Character, Word, Line };
  enum class MoveUnit : std::uint8_t { Character, Word, LineEdge, Line, Document };
  enum class PickUnit : std::uint8_t { Cursor = 0, Word = 1, Line = 2, Document = 4 };
  enum class LineAction : std::uint8_t { Indent, Outdent, ToggleComment, MoveUp, MoveDown, Duplicate, Delete };

  // A request without its number and document, which the engine client adds.
  struct Request {
    std::uint8_t operation = 0;
    std::string fields;
    std::string content; // the bytes of the last field, kept apart so that a large text is not copied
  };

  struct FindOptions {
    bool matchCase = false;
    bool wholeWords = false;
    bool pattern = false; // the text is a regular expression
  };

  namespace request {
    Request open(std::string_view fileName, std::string content);
    Request close();
    Request view(std::uint32_t firstLine, std::uint32_t lineCount);
    Request select(const std::vector<Selection>& selections);
    // Text as it is, such as a pasted one.
    Request insert(std::string_view text);
    inline constexpr std::uint8_t kErase = 7;
    Request erase(Direction direction, EraseUnit unit);
    Request undo();
    Request redo();
    Request follow(std::uint32_t position);
    Request uses(std::uint32_t position);
    // Everything the text declares, in its order, without parameters and imports.
    Request outline();
    Request find(std::string_view text, FindOptions options);
    // Puts `replacement` in the place of every match, or of those selected, in one undo step.
    Request replace(std::string_view text, FindOptions options, std::string_view replacement, bool selected);
    // The uses of a name in a file that is not open, which is the content.
    Request scan(std::string_view name, std::string_view fileName, std::string content);
    // Lays the text out by the engine's rules for its language, or refuses when there are none or it is wrong.
    inline constexpr std::uint8_t kFormat = 22;
    Request format();
    // Makes the text this one with as few changes as it takes, in one undo step.
    inline constexpr std::uint8_t kReplaceAll = 23;
    Request replaceAll(std::string_view text);
    inline constexpr std::uint8_t kTidy = 44;
    Request tidy(TidyOptions options);
    // The files that say how the document is written, the nearest first, in place of those given before.
    inline constexpr std::uint8_t kConfigure = 45;
    Request configure(const std::vector<ConfigFile>& files);
    Request save();
    // The text of one that failed, for a copy that is not the file.
    Request rescue();
    // What one keystroke types, a line break for Enter: brackets and quotes come in pairs and lines are indented.
    inline constexpr std::uint8_t kType = 27;
    Request type(std::string_view text);
    Request saved(std::uint32_t save);
    Request move(Direction direction, MoveUnit unit, std::uint32_t count, bool extend);
    // One cursor before a character of a line, the first one 0. What is past the end leads to the end.
    inline constexpr std::uint8_t kGo = 38;
    Request go(std::uint32_t line, std::uint32_t character);
    Request pick(std::uint32_t position, PickUnit unit, bool add);
    // Breaks the lines at a width into rows, or ends that with a width of 0. Lines are listed to learn where they end.
    struct Layout {
      std::uint32_t number = 0;                                    // not 0
      std::uint32_t width = 0;                                     // cells, from kLeastWidth to kMostWidth
      std::uint32_t tab = 1;                                       // cells, at most kMostTab
      std::vector<std::pair<std::uint32_t, std::uint32_t>> hidden; // first and last lines, in order
      std::vector<std::uint32_t> listed;                           // in order
      bool operator==(const Layout&) const = default;
    };
    inline constexpr std::uint32_t kLeastWidth = 10;
    inline constexpr std::uint32_t kMostWidth = 1000;
    inline constexpr std::uint32_t kMostTab = 16;
    inline constexpr std::uint8_t kLayOut = 46;
    // Gives `count` rows from `above` rows above the one that holds the position.
    Request layOut(const Layout& layout, std::uint32_t position, std::uint32_t above, std::uint32_t count);
    enum class LookFrom : std::uint8_t { Row, Position, Line };
    inline constexpr std::uint8_t kLook = 47;
    Request look(LookFrom from, std::uint32_t which, std::uint32_t above, std::uint32_t count);
    // Selects the next place that holds what is selected too, or first the word at a plain cursor. The last selection
    // made is the caret.
    inline constexpr std::uint8_t kOccurrence = 37;
    Request occurrence();
    // The names that may be meant at the position, 50 at most.
    inline constexpr std::uint8_t kComplete = 39;
    Request complete(std::uint32_t position);
    // Puts a name in the place of the part of one before every cursor, and of what is selected.
    inline constexpr std::uint8_t kPutName = 40;
    Request putChosen(std::string_view name);
    // Puts one text in the place of another at every start, in one undo step, or refuses when one does not hold it.
    inline constexpr std::uint8_t kChangePlaces = 41;
    Request changePlaces(std::string_view from, std::string_view to, const std::vector<std::uint32_t>& starts);
    // The same in a file that is not open, which is the content; the answer is all of its new content.
    inline constexpr std::uint8_t kRewrite = 42;
    Request
    rewrite(std::string_view from, std::string_view to, const std::vector<std::uint32_t>& starts, std::string content);
    Request copy();
    Request lines(LineAction action);
    // What the file holds now, byte for byte. Marks and selections stay on their text; it counts as saved.
    Request reload(std::string content);
    // The bracket at the position, or else the one just before it, and its partner.
    Request bracket(std::uint32_t position);
    // The blocks of a Markdown document that touch these lines, whole, and the quotes and list items around them. Other
    // documents get a failure.
    Request blocks(std::uint32_t firstLine, std::uint32_t lineCount);
    // What can be folded. This reads the whole text.
    Request folds();
    // Needs no document.
    Request hello();
    struct LineRange {
      std::uint32_t firstLine = 0;
      std::uint32_t lineCount = 0;
      bool operator==(const LineRange&) const = default;
    };
    // Rows without changing the view, at most kReadLimit lines with every range counted as one at least.
    Request read(const std::vector<LineRange>& ranges);
    // Puts these marks in the place of all of the layer's; its answer is rows, and the text counts as unchanged. Only
    // start, end and id are sent. The engine refuses more than kMarkLimit in a document.
    Request mark(std::uint32_t layer, const std::vector<Mark>& marks);
    Request marks(std::uint32_t layer);
    // The document it is sent to is the newer one, `older` the number of the other.
    Request compare(std::uint32_t older, bool ignoreBlanks);
    // The lines of a change as the older document has them, in the place of those here. Selections and marks stay on
    // their text, line breaks follow this document, and one undo takes it all back.
    inline constexpr std::uint8_t kTake = 43;
    Request take(std::uint32_t older, const Change& change);
    Request changedWords(std::uint32_t older, const Change& change, bool ignoreBlanks);
  } // namespace request
  inline constexpr std::uint32_t kReadLimit = 2000;
  inline constexpr std::size_t kMarkLimit = 100'000;

  // The bytes before a request's content: the frame's length, the number, the operation, the document and the fields.
  std::string frameHead(const Request& request, std::uint32_t number, std::uint32_t document);
} // namespace luciole::incant
