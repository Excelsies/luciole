#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// The messages exchanged with incant-engine: requests are built here and replies are read here. A frame is a length and
// that many bytes; numbers are 32-bit little-endian. Positions are byte offsets in a document's text after any byte
// order mark, and lines count from 0.
namespace luciole::incant {
  // The longest frame either side accepts.
  inline constexpr std::size_t kFrameLimit = std::size_t{512} * 1024 * 1024;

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
    std::string text;           // valid UTF-8 without its line ending
    bool colored = false;       // the tokens are known, not a guess
    bool cut = false;           // the line goes on after the text
    std::vector<Token> tokens;  // in order, inside the text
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

  enum class FailureReason : std::uint8_t {
    Refused,  // the request cannot be done; the message says why
    Failed,   // the engine failed on this document, which only gives a copy now
    Changed,  // the text changed before the answer was found
    Replaced, // a later request of the kind took its place
    Closed,   // the document was closed, or the engine stopped
  };
  struct Failure {
    std::string message;
    FailureReason reason = FailureReason::Refused;
  };
  struct Opened {
    std::string language;
    bool crlf = false;
  };
  struct Rows {
    std::uint32_t document = 0;
    std::uint32_t lineCount = 1;
    bool modified = false;
    std::vector<Selection> selections;
    // The head of the selection that moved last; the column counts bytes.
    std::uint32_t caretLine = 0;
    std::uint32_t caretColumn = 0;
    std::uint32_t firstLine = 0;
    std::vector<Row> rows;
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
  struct Copied {
    bool wholeLines = false;
    std::string text;
  };

  using Reply = std::variant<Failure, Opened, Rows, Places, Content, Done, Copied>;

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
    Request erase(Direction direction, EraseUnit unit);
    Request undo();
    Request redo();
    Request follow(std::uint32_t position);
    Request uses(std::uint32_t position);
    Request find(std::string_view text, FindOptions options);
    // Puts `replacement` in the place of every match, or of those selected, in one undo step.
    Request replace(std::string_view text, FindOptions options, std::string_view replacement, bool selected);
    // The uses of a name in a file that is not open, which is the content.
    Request scan(std::string_view name, std::string_view fileName, std::string content);
    Request save();
    // The text of one that failed, for a copy that is not the file.
    Request rescue();
    // What one keystroke types, a line break for Enter: brackets and quotes come in pairs and lines are indented.
    Request type(std::string_view text);
    Request saved(std::uint32_t save);
    // What the file holds now, to the byte. It counts as saved.
    Request reload(std::string content);
    Request move(Direction direction, MoveUnit unit, std::uint32_t count, bool extend);
    Request pick(std::uint32_t position, PickUnit unit, bool add);
    Request copy();
    Request lines(LineAction action);
  } // namespace request

  // The bytes before a request's content: the frame's length, the number, the operation, the document and the fields.
  std::string frameHead(const Request& request, std::uint32_t number, std::uint32_t document);
} // namespace luciole::incant
