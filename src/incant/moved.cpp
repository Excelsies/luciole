#include "incant/moved.h"

#include "incant/edited_text.h"

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>

namespace luciole::incant {
  namespace {
    constexpr std::uint8_t kInsert = 5;
    constexpr std::uint8_t kErase = 7;
    constexpr std::uint8_t kLines = 19;
    constexpr std::uint8_t kType = 27;
    constexpr std::size_t kTextAt = 4; // a text's bytes in the fields of a request, after their number
    constexpr std::string_view kBlanks = " \t";
    constexpr std::string_view kPairs = "()[]{}\"'`";
    constexpr auto kEnd = Moved::Stretch::kEnd;

    struct Line {
      std::int64_t number = 0;
      std::int64_t position = 0; // of the first byte known
      std::string_view text;
      bool late = false; // the line starts before that
      bool cut = false;  // the line goes on after the text

      std::int64_t end() const { return position + std::ssize(text); }
    };

    // The known rows as lines, however a layout broke them. Those it hides are missing between two others.
    class KnownLines {
    public:
      explicit KnownLines(const Rows& known) : m_count(known.lineCount), m_selections(known.selections) {
        std::size_t bytes = 0;
        for (const auto& row : known.rows) {
          bytes += known.layout != 0 ? row.text.size() : 0;
        }
        m_text.reserve(bytes); // so that no view into it moves
        m_lines.reserve(known.rows.size());
        const Row* before = nullptr;
        for (const auto& row : known.rows) {
          std::string_view text = row.text;
          if (known.layout != 0) {
            m_text += row.text;
            text = std::string_view(m_text).substr(m_text.size() - row.text.size());
          }
          if (before != nullptr && before->goesOn && row.goneOn && m_lines.back().end() == row.position) {
            auto& line = m_lines.back();
            line.text = {line.text.data(), line.text.size() + text.size()};
            line.cut = row.cut || row.goesOn;
          } else {
            m_lines.push_back({
                .number = row.line,
                .position = row.position,
                .text = text,
                .late = row.goneOn,
                .cut = row.cut || row.goesOn,
            });
          }
          before = &row;
        }
      }
      KnownLines(const KnownLines&) = delete;
      KnownLines& operator=(const KnownLines&) = delete;

      std::uint32_t count() const noexcept { return m_count; }
      const std::vector<Selection>& selections() const noexcept { return m_selections; }
      const std::vector<Line>& known() const noexcept { return m_lines; }

      const Line* at(std::int64_t number) const {
        const auto line = std::ranges::lower_bound(m_lines, number, {}, &Line::number);
        return line != m_lines.end() && line->number == number ? &*line : nullptr;
      }
      // The one right after another, or right before it.
      const Line* beside(const Line& line, std::int64_t by) const { return at(line.number + by); }
      // Whether a layout leaves it out between two others.
      bool hides(std::int64_t number) const {
        return !m_lines.empty() && m_lines.front().number < number && number < m_lines.back().number && !at(number);
      }
      // The last one above a line, with others between them that are not known perhaps.
      const Line* above(std::int64_t number) const {
        const auto line = std::ranges::lower_bound(m_lines, number, {}, &Line::number);
        return line != m_lines.begin() ? &*std::prev(line) : nullptr;
      }
      // The one that has this byte or ends there; none for a part of a line that is not given.
      const Line* holding(std::int64_t byte) const {
        const auto after = std::ranges::upper_bound(m_lines, byte, {}, &Line::position);
        return after != m_lines.begin() && byte <= std::prev(after)->end() ? &*std::prev(after) : nullptr;
      }
      // The bytes of the text, when its end is known.
      std::optional<std::int64_t> size() const {
        const bool whole = !m_lines.empty() && m_lines.back().number + 1 >= m_count && !m_lines.back().cut;
        return whole ? std::optional(m_lines.back().end()) : std::nullopt;
      }

    private:
      std::uint32_t m_count = 0;
      const std::vector<Selection>& m_selections;
      std::vector<Line> m_lines;
      std::string m_text; // of the lines, when the rows are not whole ones
    };

    // Whether two texts are the same as far as both are known.
    bool alike(const Line& one, const Line& other) {
      const auto size = std::min(one.cut ? one.text.size() : SIZE_MAX, other.cut ? other.text.size() : SIZE_MAX);
      return one.text.substr(0, size) == other.text.substr(0, size);
    }

    // The bytes from a line on that moved alike, and by how many. The first is kEnd when no line is left there.
    std::optional<Moved::Stretch>
    below(const KnownLines& before, const KnownLines& after, const TouchedLines& touched) {
      for (const auto& line : before.known()) {
        const auto* const now = line.number > touched.lastBefore() ? after.at(line.number + touched.moved) : nullptr;
        if (now == nullptr || line.late || now->late) {
          continue;
        }
        if (!alike(line, *now)) {
          return std::nullopt;
        }
        return Moved::Stretch{.first = static_cast<std::uint32_t>(line.position), .by = now->position - line.position};
      }
      const auto was = before.size();
      const auto is = after.size();
      const bool none = touched.lastBefore() + 1 >= before.count();
      return none && was && is ? std::optional(Moved::Stretch{.first = kEnd, .by = *is - *was}) : std::nullopt;
    }

    // Collects what stayed around the places an edit was at, from the first to the last.
    class Around {
    public:
      std::int64_t by() const noexcept { return m_by; }
      // The bytes [first, last) are gone, and those after them moved by so many. False when that cannot be.
      bool gone(std::int64_t first, std::int64_t last, std::int64_t by) {
        if (first < m_from || last < first) {
          return false;
        }
        stayed(first);
        m_from = last;
        m_by = by;
        return true;
      }
      std::vector<Moved::Stretch> end() {
        stayed(kEnd);
        return std::move(m_stayed);
      }

    private:
      void stayed(std::int64_t to) {
        if (m_from < to) {
          m_stayed.push_back(
              {.first = static_cast<std::uint32_t>(m_from), .last = static_cast<std::uint32_t>(to), .by = m_by}
          );
        }
      }
      std::vector<Moved::Stretch> m_stayed;
      std::int64_t m_from = 0;
      std::int64_t m_by = 0;
    };

    // The first byte behind a new line break that surely stayed behind it, or kEnd when there is none.
    std::optional<std::int64_t> behindBreak(const KnownLines& before, std::int64_t end, bool blanksGo) {
      const auto* const line = before.holding(end);
      if (line == nullptr) {
        return std::nullopt;
      }
      const auto text = line->text.substr(static_cast<std::size_t>(end - line->position));
      // The engine may take blanks away there.
      const auto next = blanksGo ? text.find_first_not_of(kBlanks) : (text.empty() ? std::string_view::npos : 0);
      if (next != std::string_view::npos) {
        return end + static_cast<std::int64_t>(next);
      }
      if (line->cut) {
        return std::nullopt;
      }
      // Whether the end of the line is before the new break or after it is anyone's guess.
      if (const auto* const following = before.beside(*line, 1)) {
        return following->position;
      }
      return before.size() ? std::optional<std::int64_t>(kEnd) : std::nullopt;
    }

    // By how many bytes the text before a selection moved, where the selection after the edit tells.
    std::optional<std::int64_t>
    movedTo(const KnownLines& after, const Selection& was, const Selection& is, EditSent edit) {
      const auto by = static_cast<std::int64_t>(is.start()) - was.start();
      if (edit.kind == EditSent::Kind::EraseForward) {
        return by;
      }
      if (edit.pairs) {
        return by - 1;
      }
      // Between a new line break and the caret after it there is only indentation.
      const auto* const line = after.holding(is.start());
      const auto* const broken = line != nullptr ? after.beside(*line, -1) : nullptr;
      if (broken == nullptr || broken->cut) {
        return std::nullopt;
      }
      return broken->end() - was.start();
    }

    // Whether erasing before this caret may have taken the partner behind it as well.
    bool mayTakePartner(const KnownLines& before, const Selection& was) {
      const auto* const line = before.holding(was.end());
      if (line == nullptr || !was.empty()) {
        return line == nullptr;
      }
      const auto behind = line->text.substr(static_cast<std::size_t>(was.end() - line->position));
      return behind.empty() ? line->cut : kPairs.contains(behind.front());
    }

    // One selection and what the edit did there, when the text after it moved by `next`.
    bool around(
        Around& out, const KnownLines& before, const Selection& was, const Selection& is, EditSent edit,
        std::int64_t next
    ) {
      using enum EditSent::Kind;
      const auto start = static_cast<std::int64_t>(was.start());
      const auto end = static_cast<std::int64_t>(was.end());
      const auto size = end - start;
      const auto more = next - out.by();
      if (!is.empty()) { // brackets or quotes around what was selected
        return edit.pairs
            && size > 0
            && more == 2
            && is.end() - is.start() == was.end() - was.start()
            && out.gone(start, start, out.by() + 1)
            && out.gone(end, end, next);
      }
      if (edit.kind == EraseBackward || edit.kind == EraseForward) {
        const auto first = static_cast<std::int64_t>(is.start()) - out.by();
        return first <= start && first - more >= end && out.gone(first, first - more, next);
      }
      if (edit.pairs && size == 0) {
        // It stepped over the partner that was there, or came alone, or with its partner.
        return more >= 0 && more <= 2 && out.gone(start, end, next);
      }
      if (edit.breaks) {
        const auto behind = behindBreak(before, end, edit.kind == Type);
        return behind && out.gone(start, *behind, next);
      }
      return more == is.start() - (start + out.by()) - size && out.gone(start, end, next);
    }

    std::optional<std::vector<Moved::Stretch>>
    aroundSelections(const KnownLines& before, const KnownLines& after, EditSent edit, std::int64_t by) {
      using enum EditSent::Kind;
      const auto& was = before.selections();
      const auto& is = after.selections();
      const bool inOrder =
          std::ranges::is_sorted(was, {}, &Selection::start) && std::ranges::is_sorted(is, {}, &Selection::start);
      if (was.empty() || was.size() != is.size() || !inOrder) {
        return std::nullopt;
      }
      const bool told = edit.kind == EraseForward || edit.pairs || (edit.kind == Type && edit.breaks);
      if (told && movedTo(after, was.front(), is.front(), edit) != 0) {
        return std::nullopt;
      }
      Around out;
      for (std::size_t i = 0; i < was.size(); ++i) {
        auto next = i + 1 < was.size() ? std::nullopt : std::optional(by);
        if (i + 1 < was.size() && told) {
          next = movedTo(after, was[i + 1], is[i + 1], edit);
        } else if (i + 1 < was.size() && (edit.kind != EraseBackward || !mayTakePartner(before, was[i]))) {
          // What was put in is before the caret now, and what was erased backward is between it and the one before.
          next = static_cast<std::int64_t>(is[i].start()) - was[i].end();
        }
        if (!next || !around(out, before, was[i], is[i], edit, *next)) {
          return std::nullopt;
        }
      }
      return out.end();
    }

    // Whether the text of the lines touched is where the stretches say. What is not given of a long line is not looked
    // at.
    bool holds(
        const KnownLines& before, const KnownLines& after, const std::vector<Moved::Stretch>& stayed,
        const TouchedLines& touched
    ) {
      for (std::int64_t number = touched.first; number <= touched.lastBefore(); ++number) {
        const auto* const line = before.at(number);
        if (line == nullptr && before.hides(number)) {
          continue; // nothing of it is drawn, and by how much it moved shows in the lines below
        }
        if (line == nullptr) {
          return false;
        }
        for (const auto& stretch : stayed) {
          const auto first = std::max<std::int64_t>(stretch.first, line->position);
          const auto last = std::min<std::int64_t>(stretch.last, line->end());
          const bool withEnd = !line->cut && first <= line->end() && stretch.last > line->end();
          if (first >= last && !withEnd) {
            continue;
          }
          const auto* const now = after.holding(first + stretch.by);
          if (now == nullptr) {
            return false;
          }
          const auto text = line->text.substr(static_cast<std::size_t>(first - line->position));
          const auto there = now->text.substr(static_cast<std::size_t>(first + stretch.by - now->position));
          const auto size = static_cast<std::size_t>(last - first);
          const bool same = now->cut ? text.substr(0, size).starts_with(there.substr(0, size))
                                     : there.starts_with(text.substr(0, size));
          if (!same || (withEnd && !now->cut && there.size() != size)) {
            return false;
          }
        }
      }
      return true;
    }
  } // namespace

  std::optional<std::uint32_t> Moved::of(std::uint32_t byte) const {
    const auto after = std::ranges::upper_bound(m_stayed, byte, {}, &Stretch::first);
    if (after == m_stayed.begin() || byte >= std::prev(after)->last) {
      return std::nullopt;
    }
    return static_cast<std::uint32_t>(byte + std::prev(after)->by);
  }

  EditSent::EditSent(const Request& request) {
    const auto& fields = request.fields;
    if (request.operation == kErase && !fields.empty()) {
      kind = fields.front() == static_cast<char>(Direction::Backward) ? Kind::EraseBackward : Kind::EraseForward;
    } else if (request.operation == kInsert || request.operation == kType) {
      const auto text = std::string_view(fields).substr(std::min(kTextAt, fields.size()));
      const bool lineBreak = text == "\n" || text == "\r\n" || text == "\r";
      pairs = request.operation == kType && text.size() == 1 && kPairs.contains(text.front());
      kind = pairs || (request.operation == kType && lineBreak) ? Kind::Type : Kind::Insert;
      breaks = text.find_first_of("\r\n") != std::string_view::npos;
    } else if (request.operation == kLines && !fields.empty()) {
      indents = fields.front() == static_cast<char>(LineAction::Indent);
    }
  }

  Moved movedBy(const Rows& was, const Rows& is, EditSent edit, const std::optional<TouchedLines>& touched) {
    if (edit.indents && std::ranges::all_of(was.selections, &Selection::empty)) {
      edit.kind = EditSent::Kind::Insert;
    }
    if (!touched || edit.kind == EditSent::Kind::Other) {
      return {};
    }
    const KnownLines before(was);
    const KnownLines after(is);
    const auto under = below(before, after, *touched);
    if (under) {
      if (auto exact = aroundSelections(before, after, edit, under->by);
          exact && holds(before, after, *exact, *touched)) {
        return Moved(std::move(*exact));
      }
    }
    std::vector<Moved::Stretch> stayed;
    const auto* const first = before.at(touched->first);
    const auto* const above = before.above(touched->first);
    if (first != nullptr && !first->late && first->position > 0) {
      stayed.push_back({.last = static_cast<std::uint32_t>(first->position)});
    } else if (above != nullptr) {
      stayed.push_back({.last = static_cast<std::uint32_t>(above->end() + 1)});
    }
    if (under && under->first != kEnd) {
      stayed.push_back(*under);
    }
    return Moved(std::move(stayed));
  }
} // namespace luciole::incant
