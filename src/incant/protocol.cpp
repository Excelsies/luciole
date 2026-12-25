#include "incant/protocol.h"

#include <algorithm>
#include <format>
#include <glib.h>
#include <memory>
#include <optional>
#include <utility>

namespace luciole::incant {
  namespace {
    void put(std::string& out, std::size_t value) {
      // Four passes, the lowest byte first.
      for (unsigned shift = 0; shift < 32; shift += 8) {
        out += static_cast<char>((value >> shift) & 0xFFU);
      }
    }

    void putText(std::string& out, std::string_view text) {
      put(out, text.size());
      out += text;
    }

    // A file's name, which may be any bytes, as the engine takes texts: what is not UTF-8 becomes U+FFFD. The engine
    // reads only the language off it.
    void putName(std::string& out, std::string_view name) {
      const std::string whole(name);
      const std::unique_ptr<gchar, decltype(&g_free)> valid(g_utf8_make_valid(whole.c_str(), -1), &g_free);
      putText(out, valid.get());
    }

    template <typename T> char byte(T value) { return static_cast<char>(value); }

    // Reads fields from the front of a frame. After the first field that is not there every read gives an empty value
    // and failed() is true.
    class Fields {
    public:
      explicit Fields(std::string_view bytes) : m_rest(bytes) {}

      bool failed() const { return !m_error.empty(); }
      const std::string& error() const { return m_error; }
      std::size_t left() const { return m_rest.size(); }

      void fail(std::string error) {
        if (m_error.empty()) {
          m_error = std::move(error);
          m_rest = {};
        }
      }

      std::uint8_t byte() {
        const auto taken = take(1);
        return taken.empty() ? std::uint8_t{0} : static_cast<std::uint8_t>(taken[0]);
      }

      std::uint32_t number() {
        const auto taken = take(4);
        std::uint32_t value = 0;
        // Four passes at most, the highest byte first.
        for (std::size_t i = taken.size(); i > 0; --i) {
          value = (value << 8U) | static_cast<std::uint8_t>(taken[i - 1]);
        }
        return value;
      }

      std::string_view bytes() { return take(number()); }

      std::string text() {
        const auto taken = bytes();
        if (g_utf8_validate_len(taken.data(), taken.size(), nullptr) == FALSE) {
          fail("text that is not valid UTF-8");
          return {};
        }
        return std::string(taken);
      }

      // A count of items of at least `size` bytes each: one the bytes left cannot hold is an error, so nothing is
      // reserved for items that are not there.
      std::size_t count(std::size_t size) {
        const std::size_t value = number();
        if (value > m_rest.size() / size) {
          fail(std::format("a list of {} items in {} bytes", value, m_rest.size()));
          return 0;
        }
        return value;
      }

    private:
      std::string_view take(std::size_t size) {
        if (failed() || size > m_rest.size()) {
          fail(std::format("a field of {} bytes with {} left", size, m_rest.size()));
          return {};
        }
        const auto taken = m_rest.substr(0, size);
        m_rest.remove_prefix(size);
        return taken;
      }

      std::string_view m_rest;
      std::string m_error;
    };

    TokenKind tokenKind(std::uint8_t kind) {
      return kind <= static_cast<std::uint8_t>(TokenKind::Punctuation) ? static_cast<TokenKind>(kind) : TokenKind::Name;
    }

    // Tokens that must lie in their text, in order.
    std::vector<Token> readTokens(Fields& fields, std::string_view text) {
      std::vector<Token> out(fields.count(9));
      std::uint32_t reached = 0;
      for (auto& token : out) {
        token.start = fields.number();
        token.end = fields.number();
        token.kind = tokenKind(fields.byte());
        if (token.start < reached || token.end < token.start || token.end > text.size()) {
          fields.fail("a token outside its row");
          break;
        }
        reached = token.end;
      }
      return out;
    }

    Row readRow(Fields& fields, std::size_t line) {
      Row row;
      row.line = static_cast<std::uint32_t>(line);
      row.position = fields.number();
      row.text = fields.text();
      const auto flags = fields.byte();
      row.colored = (flags & 1U) != 0;
      row.cut = (flags & 2U) != 0;
      row.tokens = readTokens(fields, row.text);
      return row;
    }

    std::vector<Mark> readMarks(Fields& fields) {
      std::vector<Mark> out(fields.count(17));
      for (auto& mark : out) {
        mark.layer = fields.number();
        mark.start = fields.number();
        mark.end = fields.number();
        mark.id = fields.number();
        mark.changed = fields.byte() != 0;
        if (mark.end < mark.start) {
          fields.fail("a mark that ends before it starts");
          break;
        }
      }
      return out;
    }

    void readHead(Fields& fields, Rows& out) {
      out.document = fields.number();
      out.lineCount = fields.number();
      out.modified = fields.byte() != 0;
      out.selections.resize(fields.count(8));
      for (auto& selection : out.selections) {
        selection.anchor = fields.number();
        selection.head = fields.number();
      }
    }

    Rows readRows(Fields& fields) {
      Rows out;
      readHead(fields, out);
      out.caretLine = fields.number();
      out.caretColumn = fields.number();
      out.rowCount = out.lineCount;
      out.caretRow = out.caretLine;
      out.firstRow = fields.number();
      const auto count = fields.count(13);
      if (!fields.failed()
          && (out.lineCount == 0
              || out.selections.empty()
              || out.caretLine >= out.lineCount
              || out.firstRow > out.lineCount
              || count > out.lineCount - out.firstRow)) {
        fields.fail("rows outside the text");
      }
      out.rows.reserve(fields.failed() ? 0 : count);
      for (std::size_t i = 0; i < count && !fields.failed(); ++i) {
        auto row = readRow(fields, out.firstRow + i);
        // Positions are looked up by halves, so they have to rise.
        if (!out.rows.empty() && row.position <= out.rows.back().position) {
          fields.fail("rows out of order");
        }
        out.rows.push_back(std::move(row));
      }
      // A document without marks has no list of them.
      if (!fields.failed() && fields.left() > 0) {
        out.marks = readMarks(fields);
      }
      return out;
    }

    // The cells of the characters of a row: they have to be those of its text, which is then never measured here.
    std::string readCharacters(Fields& fields, std::string_view text) {
      const auto count = fields.count(2);
      std::string out;
      out.reserve(count * 2);
      std::size_t reached = 0;
      for (std::size_t i = 0; i < count && !fields.failed(); ++i) {
        const auto size = fields.byte();
        out += static_cast<char>(size);
        out += static_cast<char>(fields.byte());
        reached += size;
        const bool inside = reached < text.size() && (static_cast<std::uint8_t>(text[reached]) & 0xC0U) == 0x80U;
        if (size == 0 || reached > text.size() || inside) {
          fields.fail("a character that is none of its row");
        }
      }
      const auto ascii = [](char c) { return static_cast<std::uint8_t>(c) < 0x80U; };
      const bool all = count > 0 ? reached == text.size() : std::ranges::all_of(text, ascii);
      if (!fields.failed() && !all) {
        fields.fail("characters that are not all of their row");
      }
      return out;
    }

    Row readLaidOutRow(Fields& fields) {
      Row row;
      row.line = fields.number();
      row.position = fields.number();
      row.indent = fields.number();
      row.text = fields.text();
      const auto flags = fields.byte();
      row.colored = (flags & 1U) != 0;
      row.goesOn = (flags & 2U) != 0;
      row.goneOn = (flags & 4U) != 0;
      row.tokens = readTokens(fields, row.text);
      row.characters = readCharacters(fields, row.text);
      if (row.indent > request::kMostWidth) {
        fields.fail("a row that is indented too far");
      }
      return row;
    }

    // Whether a row can stand below another.
    bool follows(const Row& row, const Row& before) {
      const bool same = row.line == before.line;
      return row.position > before.position && row.line >= before.line && same == before.goesOn && same == row.goneOn;
    }

    Rows readLaidOut(Fields& fields) {
      Rows out;
      readHead(fields, out);
      out.caretPosition = fields.number();
      out.caretLine = fields.number();
      out.caretColumn = fields.number();
      out.layout = fields.number();
      out.rowCount = fields.number();
      out.caretRow = fields.number();
      out.below.resize(fields.count(4));
      for (auto& row : out.below) {
        row = fields.number();
      }
      out.firstRow = fields.number();
      const auto count = fields.count(25);
      if (!fields.failed()
          && (out.layout == 0
              || out.lineCount == 0
              || out.selections.empty()
              || out.caretLine >= out.lineCount
              || out.caretRow >= out.rowCount
              || !std::ranges::is_sorted(out.below)
              || (!out.below.empty() && (out.below.front() == 0 || out.below.back() > out.rowCount))
              || out.firstRow > out.rowCount
              || count > out.rowCount - out.firstRow)) {
        fields.fail("rows outside the layout");
      }
      out.rows.reserve(fields.failed() ? 0 : count);
      for (std::size_t i = 0; i < count && !fields.failed(); ++i) {
        auto row = readLaidOutRow(fields);
        if (row.line >= out.lineCount || (!out.rows.empty() && !follows(row, out.rows.back()))) {
          fields.fail("laid out rows out of order");
        }
        out.rows.push_back(std::move(row));
      }
      out.marks = readMarks(fields);
      return out;
    }

    Places readPlaces(Fields& fields) {
      Places out;
      const auto of = fields.byte();
      if (of > static_cast<std::uint8_t>(PlacesOf::Matches)) {
        fields.fail(std::format("places of the unknown kind {}", of));
      }
      out.of = static_cast<PlacesOf>(of);
      out.name = fields.text();
      out.places.resize(fields.count(21));
      for (auto& place : out.places) {
        place.start = fields.number();
        place.end = fields.number();
        place.line = fields.number();
        place.depth = fields.number();
        const auto kind = fields.byte();
        const bool known =
            kind <= static_cast<std::uint8_t>(PlaceKind::Import) || kind >= static_cast<std::uint8_t>(PlaceKind::Match);
        place.kind = known ? static_cast<PlaceKind>(kind) : PlaceKind::Variable;
        place.text = fields.text();
        if (place.end < place.start) {
          fields.fail("a place that ends before it starts");
        }
      }
      return out;
    }

    Hello readHello(Fields& fields) {
      Hello out;
      out.version = fields.text();
      out.operations.resize(fields.count(1));
      for (auto& operation : out.operations) {
        operation = fields.byte();
      }
      constexpr std::uint8_t kFormats = 1;
      constexpr std::uint8_t kComments = 2;
      out.languages.resize(fields.count(5));
      for (auto& language : out.languages) {
        language.name = fields.text();
        const auto abilities = fields.byte();
        language.formats = (abilities & kFormats) != 0;
        language.comments = (abilities & kComments) != 0;
      }
      return out;
    }

    // Of what it says only the host's part is kept.
    Style readStyle(Fields& fields) {
      (void)fields.byte();   // tabs or spaces
      (void)fields.number(); // the size of an indentation
      (void)fields.number(); // the width of a tab
      (void)fields.byte();   // the line break
      Style out;
      out.tidies.lineEnds = fields.byte() == 1;
      out.tidies.textEnd = fields.byte() == 1;
      return out;
    }

    Names readNames(Fields& fields) {
      Names out;
      out.start = fields.number();
      out.end = fields.number();
      if (out.end < out.start) {
        fields.fail("a part of a name that ends before it starts");
      }
      out.names.resize(fields.count(5));
      for (auto& name : out.names) {
        name.text = fields.text();
        name.kind = tokenKind(fields.byte());
      }
      return out;
    }

    Lines readLines(Fields& fields) {
      Lines out;
      out.lineCount = fields.number();
      out.parts.resize(fields.count(12));
      for (auto& part : out.parts) {
        part.firstLine = fields.number();
        const auto count = fields.count(13);
        if (!fields.failed() && (part.firstLine >= out.lineCount || count > out.lineCount - part.firstLine)) {
          fields.fail("lines outside the text");
        }
        part.rows.reserve(fields.failed() ? 0 : count);
        for (std::size_t i = 0; i < count && !fields.failed(); ++i) {
          auto row = readRow(fields, part.firstLine + i);
          if (!part.rows.empty() && row.position <= part.rows.back().position) {
            fields.fail("lines out of order");
          }
          part.rows.push_back(std::move(row));
        }
        part.marks = readMarks(fields);
      }
      return out;
    }

    Bracket readBracket(Fields& fields) {
      Bracket out;
      const auto state = fields.byte();
      if (state > static_cast<std::uint8_t>(BracketState::OutOfReach)) {
        fields.fail(std::format("a bracket of the unknown state {}", state));
      }
      out.state = static_cast<BracketState>(state);
      out.position = fields.number();
      out.partner = fields.number();
      return out;
    }

    Folds readFolds(Fields& fields) {
      Folds out;
      out.folds.resize(fields.count(9));
      const Fold* before = nullptr;
      for (auto& fold : out.folds) {
        fold.firstLine = fields.number();
        fold.lastLine = fields.number();
        const auto kind = fields.byte();
        fold.kind =
            kind <= static_cast<std::uint8_t>(FoldKind::Section) ? static_cast<FoldKind>(kind) : FoldKind::Block;
        // They are looked up by halves, so they have to rise.
        if (fold.lastLine < fold.firstLine || (before != nullptr && fold.firstLine <= before->firstLine)) {
          fields.fail("folds out of order");
          break;
        }
        before = &fold;
      }
      return out;
    }

    MarkdownText readRuns(Fields& fields) {
      MarkdownText out(fields.count(5));
      for (auto& run : out) {
        run.style = fields.byte();
        run.text = fields.text();
        run.link = (run.style & RunStyle::kLink) != 0 ? fields.number() : 0;
        run.image = (run.style & RunStyle::kImage) != 0 ? fields.number() : 0;
        if (fields.failed()) {
          break;
        }
      }
      return out;
    }

    void readCode(Fields& fields, Block& block) {
      block.language = fields.text();
      block.codeLine = fields.number();
      block.code.resize(fields.count(8));
      for (auto& line : block.code) {
        line.text = fields.text();
        line.tokens = readTokens(fields, line.text);
        if (fields.failed()) {
          break;
        }
      }
    }

    void readTable(Fields& fields, Block& block) {
      block.alignments.resize(fields.count(1));
      for (auto& align : block.alignments) {
        const auto value = fields.byte();
        align = value <= static_cast<std::uint8_t>(CellAlign::Right) ? static_cast<CellAlign>(value) : CellAlign::None;
      }
      block.rows.resize(fields.count(4));
      for (auto& row : block.rows) {
        row.resize(fields.count(4));
        for (auto& cell : row) {
          cell = readRuns(fields);
        }
        if (fields.failed()) {
          break;
        }
      }
    }

    Block readBlock(Fields& fields) {
      Block out;
      const auto kind = fields.byte();
      if (kind > static_cast<std::uint8_t>(BlockKind::FrontMatter)) {
        fields.fail("a block of an unknown kind"); // where the next one starts is not known
        return out;
      }
      out.kind = static_cast<BlockKind>(kind);
      out.depth = fields.byte();
      out.firstLine = fields.number();
      out.lastLine = fields.number();
      switch (out.kind) {
      case BlockKind::Heading:
        out.level = fields.byte();
        out.text = readRuns(fields);
        break;
      case BlockKind::Paragraph:
      case BlockKind::Image:
        out.text = readRuns(fields);
        break;
      case BlockKind::ListItem: {
        out.numbered = fields.byte() != 0;
        out.number = fields.number();
        const auto task = fields.byte();
        out.task = task <= static_cast<std::uint8_t>(TaskState::Done) ? static_cast<TaskState>(task) : TaskState::None;
        break;
      }
      case BlockKind::Code:
      case BlockKind::FrontMatter:
        readCode(fields, out);
        break;
      case BlockKind::Table:
        readTable(fields, out);
        break;
      case BlockKind::Quote:
      case BlockKind::Rule:
        break;
      }
      return out;
    }

    Blocks readBlocks(Fields& fields) {
      Blocks out;
      const auto count = fields.count(10);
      out.blocks.reserve(count);
      std::uint32_t reached = 0;
      for (std::size_t i = 0; i < count && !fields.failed(); ++i) {
        auto block = readBlock(fields);
        // They are looked up by halves, so they have to rise.
        if (block.firstLine < reached || block.lastLine < block.firstLine) {
          fields.fail("blocks out of order");
          break;
        }
        reached = block.firstLine;
        out.blocks.push_back(std::move(block));
      }
      out.targets.resize(fields.count(4));
      for (auto& target : out.targets) {
        target = fields.text();
      }
      return out;
    }

    Failure readFailure(Fields& fields) {
      Failure out{.message = fields.text(), .reason = FailureReason::Refused};
      const auto reason = fields.byte();
      if (reason <= static_cast<std::uint8_t>(FailureReason::Closed)) { // a later engine may know more
        out.reason = static_cast<FailureReason>(reason);
      }
      return out;
    }

    Changes readChanges(Fields& fields) {
      Changes out;
      out.changes.resize(fields.count(17));
      std::uint64_t older = 0; // the lines after the change before, which are the same in both
      std::uint64_t newer = 0;
      for (std::size_t i = 0; i < out.changes.size(); ++i) {
        auto& change = out.changes[i];
        change.olderFirst = fields.number();
        change.olderCount = fields.number();
        change.newerFirst = fields.number();
        change.newerCount = fields.number();
        const auto kind = fields.byte();
        change.kind = kind <= static_cast<std::uint8_t>(ChangeKind::LineBreaks) ? static_cast<ChangeKind>(kind)
                                                                                : ChangeKind::Text;
        const auto between = std::uint64_t{change.olderFirst} - older;
        if (change.olderFirst < older
            || change.newerFirst < newer
            || change.newerFirst - newer != between
            || (i > 0 && between == 0)
            || (change.olderCount == 0 && change.newerCount == 0)) {
          fields.fail("changes that do not follow each other");
          break;
        }
        older = std::uint64_t{change.olderFirst} + change.olderCount;
        newer = std::uint64_t{change.newerFirst} + change.newerCount;
      }
      const auto marks = fields.byte();
      out.olderMark = (marks & 1U) != 0;
      out.newerMark = (marks & 2U) != 0;
      return out;
    }

    std::vector<Span> readSpans(Fields& fields) {
      std::vector<Span> out(fields.count(8));
      std::uint32_t reached = 0;
      for (auto& span : out) {
        span.start = fields.number();
        span.end = fields.number();
        if (span.start < reached || span.end < span.start) {
          fields.fail("changed words out of order");
          break;
        }
        reached = span.end;
      }
      return out;
    }

    Request made(std::uint8_t operation, std::string fields = {}) {
      return {.operation = operation, .fields = std::move(fields), .content = {}};
    }

    char bits(FindOptions options) {
      return static_cast<char>((options.matchCase ? 1 : 0) | (options.wholeWords ? 2 : 0) | (options.pattern ? 4 : 0));
    }

    Request numbered(std::uint8_t operation, std::uint32_t value) {
      std::string fields;
      put(fields, value);
      return made(operation, std::move(fields));
    }
  } // namespace

  std::expected<NumberedReply, std::string> readReply(std::string bytes) {
    Fields fields(bytes);
    NumberedReply out;
    out.request = fields.number();
    const auto kind = fields.byte();
    std::optional<std::size_t> content; // where a content's bytes start
    switch (kind) {
    case 0:
      out.reply = readFailure(fields);
      break;
    case 1: {
      Opened opened{.language = fields.text(), .crlf = false};
      opened.crlf = fields.byte() == 1;
      out.reply = std::move(opened);
      break;
    }
    case 2:
      out.reply = readRows(fields);
      break;
    case 3:
      out.reply = readPlaces(fields);
      break;
    case 4: {
      const auto save = fields.number();
      const auto size = fields.bytes().size();
      content = bytes.size() - fields.left() - size;
      out.reply = Content{.save = save, .bytes = {}};
      break;
    }
    case 5:
      out.reply = Done{};
      break;
    case 6: {
      Copied copied{.wholeLines = fields.byte() != 0, .text = {}};
      copied.text = fields.text();
      out.reply = std::move(copied);
      break;
    }
    case 8:
      out.reply = readBracket(fields);
      break;
    case 7:
      out.reply = readBlocks(fields);
      break;
    case 9:
      out.reply = readFolds(fields);
      break;
    case 10:
      out.reply = readHello(fields);
      break;
    case 11:
      out.reply = Marks{.marks = readMarks(fields)};
      break;
    case 12:
      out.reply = readLines(fields);
      break;
    case 13:
      out.reply = readChanges(fields);
      break;
    case 14: {
      Words words;
      words.older = readSpans(fields);
      words.newer = readSpans(fields);
      out.reply = std::move(words);
      break;
    }
    case 15:
      out.reply = readNames(fields);
      break;
    case 16:
      out.reply = readStyle(fields);
      break;
    case 17:
      out.reply = readLaidOut(fields);
      break;
    default:
      fields.fail(std::format("a reply of the unknown kind {}", kind));
    }
    if (!fields.failed() && fields.left() != 0) {
      fields.fail(std::format("{} bytes after the last field", fields.left()));
    }
    if (fields.failed()) {
      return std::unexpected(fields.error());
    }
    if (content) {
      // The frame's own memory becomes the content.
      bytes.erase(0, *content);
      std::get<Content>(out.reply).bytes = std::move(bytes);
    }
    return out;
  }

  namespace request {
    Request open(std::string_view fileName, std::string content) {
      std::string fields;
      putName(fields, fileName);
      put(fields, content.size());
      return {.operation = 1, .fields = std::move(fields), .content = std::move(content)};
    }

    Request close() { return made(2); }

    Request view(std::uint32_t firstLine, std::uint32_t lineCount) {
      auto out = numbered(3, firstLine);
      put(out.fields, lineCount);
      return out;
    }

    Request select(const std::vector<Selection>& selections) {
      auto out = numbered(4, static_cast<std::uint32_t>(selections.size()));
      for (const auto& selection : selections) {
        put(out.fields, selection.anchor);
        put(out.fields, selection.head);
      }
      return out;
    }

    Request insert(std::string_view text) {
      std::string fields;
      putText(fields, text);
      return made(5, std::move(fields));
    }

    Request type(std::string_view text) {
      std::string fields;
      putText(fields, text);
      return made(kType, std::move(fields));
    }

    Request erase(Direction direction, EraseUnit unit) { return made(kErase, {byte(direction), byte(unit)}); }

    Request undo() { return made(8); }
    Request redo() { return made(9); }
    Request follow(std::uint32_t position) { return numbered(10, position); }
    Request uses(std::uint32_t position) { return numbered(11, position); }
    Request outline() { return made(12); }
    Request find(std::string_view text, FindOptions options) {
      std::string fields;
      putText(fields, text);
      fields += bits(options);
      return made(18, std::move(fields));
    }

    Request replace(std::string_view text, FindOptions options, std::string_view replacement, bool selected) {
      std::string fields;
      putText(fields, text);
      fields += bits(options);
      putText(fields, replacement);
      fields += byte(selected);
      return made(28, std::move(fields));
    }

    Request scan(std::string_view name, std::string_view fileName, std::string content) {
      std::string fields;
      putText(fields, name);
      putName(fields, fileName);
      put(fields, content.size());
      return {.operation = 20, .fields = std::move(fields), .content = std::move(content)};
    }

    Request changePlaces(std::string_view from, std::string_view to, const std::vector<std::uint32_t>& starts) {
      std::string fields;
      putText(fields, from);
      putText(fields, to);
      put(fields, starts.size());
      for (const auto start : starts) {
        put(fields, start);
      }
      return made(kChangePlaces, std::move(fields));
    }

    Request
    rewrite(std::string_view from, std::string_view to, const std::vector<std::uint32_t>& starts, std::string content) {
      auto out = changePlaces(from, to, starts);
      out.operation = kRewrite;
      put(out.fields, content.size());
      out.content = std::move(content);
      return out;
    }

    Request format() { return made(kFormat); }

    Request replaceAll(std::string_view text) {
      std::string fields;
      putText(fields, text);
      return made(kReplaceAll, std::move(fields));
    }

    Request tidy(TidyOptions options) {
      return made(kTidy, {byte(static_cast<std::uint8_t>((options.lineEnds ? 1U : 0U) | (options.textEnd ? 2U : 0U)))});
    }

    Request configure(const std::vector<ConfigFile>& files) {
      std::string fields;
      put(fields, files.size());
      for (const auto& file : files) {
        putName(fields, file.path);
        putName(fields, file.content);
      }
      return made(kConfigure, std::move(fields));
    }

    Request save() { return made(13); }
    Request rescue() { return made(21); }
    Request saved(std::uint32_t save) { return numbered(14, save); }

    Request reload(std::string content) {
      auto out = numbered(36, static_cast<std::uint32_t>(content.size()));
      out.content = std::move(content);
      return out;
    }

    Request move(Direction direction, MoveUnit unit, std::uint32_t count, bool extend) {
      auto out = made(15, {byte(direction), byte(unit)});
      put(out.fields, count);
      out.fields += byte(extend);
      return out;
    }

    Request layOut(const Layout& layout, std::uint32_t position, std::uint32_t above, std::uint32_t count) {
      auto out = numbered(kLayOut, layout.number);
      for (const auto value : {layout.width, layout.tab, position, above, count}) {
        put(out.fields, value);
      }
      put(out.fields, layout.hidden.size());
      for (const auto& [first, last] : layout.hidden) {
        put(out.fields, first);
        put(out.fields, last);
      }
      put(out.fields, layout.listed.size());
      for (const auto line : layout.listed) {
        put(out.fields, line);
      }
      return out;
    }

    Request look(LookFrom from, std::uint32_t which, std::uint32_t above, std::uint32_t count) {
      auto out = made(kLook, {byte(from)});
      for (const auto value : {which, above, count}) {
        put(out.fields, value);
      }
      return out;
    }

    Request pick(std::uint32_t position, PickUnit unit, bool add) {
      auto out = numbered(16, position);
      out.fields += byte(unit);
      out.fields += byte(add);
      return out;
    }

    Request go(std::uint32_t line, std::uint32_t character) {
      auto out = numbered(kGo, line);
      put(out.fields, character);
      return out;
    }

    Request occurrence() { return made(kOccurrence, {byte(false)}); }
    Request complete(std::uint32_t position) { return numbered(kComplete, position); }

    Request putChosen(std::string_view name) {
      std::string fields;
      putText(fields, name);
      return made(kPutName, std::move(fields));
    }

    Request copy() { return made(17); }
    Request lines(LineAction action) { return made(19, {byte(action)}); }

    Request bracket(std::uint32_t position) { return numbered(25, position); }
    Request blocks(std::uint32_t firstLine, std::uint32_t lineCount) {
      auto out = numbered(24, firstLine);
      put(out.fields, lineCount);
      return out;
    }

    Request folds() { return made(26); }
    Request hello() { return made(30); }

    Request read(const std::vector<LineRange>& ranges) {
      auto out = numbered(33, static_cast<std::uint32_t>(ranges.size()));
      for (const auto& range : ranges) {
        put(out.fields, range.firstLine);
        put(out.fields, range.lineCount);
      }
      return out;
    }

    Request mark(std::uint32_t layer, const std::vector<Mark>& marks) {
      auto out = numbered(31, layer);
      out.fields.reserve(8 + (marks.size() * 12));
      put(out.fields, marks.size());
      for (const auto& mark : marks) {
        put(out.fields, mark.start);
        put(out.fields, mark.end);
        put(out.fields, mark.id);
      }
      return out;
    }

    Request marks(std::uint32_t layer) { return numbered(32, layer); }

    Request compare(std::uint32_t older, bool ignoreBlanks) {
      auto out = numbered(34, older);
      out.fields += byte(ignoreBlanks);
      return out;
    }

    namespace {
      Request ofChange(std::uint8_t operation, std::uint32_t older, const Change& change) {
        auto out = numbered(operation, older);
        put(out.fields, change.olderFirst);
        put(out.fields, change.olderCount);
        put(out.fields, change.newerFirst);
        put(out.fields, change.newerCount);
        return out;
      }
    } // namespace

    Request changedWords(std::uint32_t older, const Change& change, bool ignoreBlanks) {
      auto out = ofChange(35, older, change);
      out.fields += byte(ignoreBlanks);
      return out;
    }

    Request take(std::uint32_t older, const Change& change) { return ofChange(kTake, older, change); }
  } // namespace request

  std::string frameHead(const Request& request, std::uint32_t number, std::uint32_t document) {
    std::string out;
    out.reserve(13 + request.fields.size());
    put(out, 9 + request.fields.size() + request.content.size());
    put(out, number);
    out += static_cast<char>(request.operation);
    put(out, document);
    out += request.fields;
    return out;
  }
} // namespace luciole::incant
