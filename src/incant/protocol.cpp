#include "incant/protocol.h"

#include <format>
#include <glib.h>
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

    Row readRow(Fields& fields) {
      Row row;
      row.position = fields.number();
      row.text = fields.text();
      const auto flags = fields.byte();
      row.colored = (flags & 1U) != 0;
      row.cut = (flags & 2U) != 0;
      row.tokens.resize(fields.count(9));
      std::uint32_t reached = 0;
      for (auto& token : row.tokens) {
        token.start = fields.number();
        token.end = fields.number();
        const auto kind = fields.byte();
        token.kind =
            kind <= static_cast<std::uint8_t>(TokenKind::Punctuation) ? static_cast<TokenKind>(kind) : TokenKind::Name;
        if (token.start < reached || token.end < token.start || token.end > row.text.size()) {
          fields.fail("a token outside its row");
          break;
        }
        reached = token.end;
      }
      return row;
    }

    Rows readRows(Fields& fields) {
      Rows out;
      out.document = fields.number();
      out.lineCount = fields.number();
      out.modified = fields.byte() != 0;
      out.selections.resize(fields.count(8));
      for (auto& selection : out.selections) {
        selection.anchor = fields.number();
        selection.head = fields.number();
      }
      out.caretLine = fields.number();
      out.caretColumn = fields.number();
      out.firstLine = fields.number();
      const auto count = fields.count(13);
      if (!fields.failed()
          && (out.lineCount == 0
              || out.selections.empty()
              || out.caretLine >= out.lineCount
              || out.firstLine > out.lineCount
              || count > out.lineCount - out.firstLine)) {
        fields.fail("rows outside the text");
      }
      out.rows.reserve(fields.failed() ? 0 : count);
      for (std::size_t i = 0; i < count && !fields.failed(); ++i) {
        auto row = readRow(fields);
        // Positions are looked up by halves, so they have to rise.
        if (!out.rows.empty() && row.position <= out.rows.back().position) {
          fields.fail("rows out of order");
        }
        out.rows.push_back(std::move(row));
      }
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
    case 0: {
      Failure failure{.message = fields.text()};
      const auto reason = fields.byte();
      failure.reason = reason <= static_cast<std::uint8_t>(FailureReason::Closed) ? static_cast<FailureReason>(reason)
                                                                                  : FailureReason::Refused;
      out.reply = std::move(failure);
      break;
    }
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
      putText(fields, fileName);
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
      return made(27, std::move(fields));
    }

    Request erase(Direction direction, EraseUnit unit) { return made(7, {byte(direction), byte(unit)}); }

    Request undo() { return made(8); }
    Request redo() { return made(9); }
    Request follow(std::uint32_t position) { return numbered(10, position); }
    Request uses(std::uint32_t position) { return numbered(11, position); }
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
      putText(fields, fileName);
      put(fields, content.size());
      return {.operation = 20, .fields = std::move(fields), .content = std::move(content)};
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

    Request pick(std::uint32_t position, PickUnit unit, bool add) {
      auto out = numbered(16, position);
      out.fields += byte(unit);
      out.fields += byte(add);
      return out;
    }

    Request copy() { return made(17); }
    Request lines(LineAction action) { return made(19, {byte(action)}); }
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
