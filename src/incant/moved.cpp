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

    std::int64_t endOf(const Row& row) { return static_cast<std::int64_t>(row.position) + std::ssize(row.text); }

    const Row* lineOf(const Rows& known, std::int64_t line) {
      const auto index = line - known.firstLine;
      return index >= 0 && index < std::ssize(known.rows) ? &known.rows[static_cast<std::size_t>(index)] : nullptr;
    }

    // The known line that has this byte or ends there; none for the part of a long line that is not given.
    const Row* holding(const Rows& known, std::int64_t byte) {
      const auto after = std::ranges::upper_bound(known.rows, byte, {}, [](const Row& row) {
        return static_cast<std::int64_t>(row.position);
      });
      return after != known.rows.begin() && byte <= endOf(*std::prev(after)) ? &*std::prev(after) : nullptr;
    }

    std::optional<std::int64_t> sizeOf(const Rows& known) {
      const bool whole =
          !known.rows.empty() && known.firstLine + known.rows.size() >= known.lineCount && !known.rows.back().cut;
      return whole ? std::optional(endOf(known.rows.back())) : std::nullopt;
    }

    // The bytes from a line on that moved alike, and by how many. The first is kEnd when no line is left there.
    std::optional<Moved::Stretch> below(const Rows& before, const Rows& after, const TouchedLines& touched) {
      const auto end = static_cast<std::int64_t>(before.firstLine) + std::ssize(before.rows);
      for (auto line = std::max<std::int64_t>(touched.lastBefore() + 1, before.firstLine); line < end; ++line) {
        if (const auto* const now = lineOf(after, line + touched.moved)) {
          const auto& row = *lineOf(before, line);
          if (row.text != now->text) {
            return std::nullopt;
          }
          return Moved::Stretch{.first = row.position, .by = static_cast<std::int64_t>(now->position) - row.position};
        }
      }
      const auto was = sizeOf(before);
      const auto is = sizeOf(after);
      const bool none = touched.lastBefore() + 1 >= before.lineCount;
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
    std::optional<std::int64_t> behindBreak(const Rows& before, std::int64_t end, bool blanksGo) {
      const auto* const row = holding(before, end);
      if (row == nullptr) {
        return std::nullopt;
      }
      const auto text = std::string_view(row->text).substr(static_cast<std::size_t>(end - row->position));
      // The engine may take blanks away there.
      const auto next = blanksGo ? text.find_first_not_of(kBlanks) : (text.empty() ? std::string_view::npos : 0);
      if (next != std::string_view::npos) {
        return end + static_cast<std::int64_t>(next);
      }
      if (row->cut) {
        return std::nullopt;
      }
      // Whether the end of the line is before the new break or after it is anyone's guess.
      if (row != &before.rows.back()) {
        return (row + 1)->position;
      }
      return sizeOf(before) ? std::optional<std::int64_t>(kEnd) : std::nullopt;
    }

    // By how many bytes the text before a selection moved, where the selection after the edit tells.
    std::optional<std::int64_t> movedTo(const Rows& after, const Selection& was, const Selection& is, EditSent edit) {
      const auto by = static_cast<std::int64_t>(is.start()) - was.start();
      if (edit.kind == EditSent::Kind::EraseForward) {
        return by;
      }
      if (edit.pairs) {
        return by - 1;
      }
      // Between a new line break and the caret after it there is only indentation.
      const auto* const row = holding(after, is.start());
      if (row == nullptr || row == &after.rows.front()) {
        return std::nullopt;
      }
      const auto lineBreak = row->position - endOf(*(row - 1));
      return static_cast<std::int64_t>(row->position) - lineBreak - was.start();
    }

    // Whether erasing before this caret may have taken the partner behind it as well.
    bool mayTakePartner(const Rows& before, const Selection& was) {
      const auto* const row = holding(before, was.end());
      const auto byte = row != nullptr ? was.end() - row->position : 0;
      return row == nullptr || (was.empty() && byte < row->text.size() && kPairs.contains(row->text[byte]));
    }

    // One selection and what the edit did there, when the text after it moved by `next`.
    bool around(
        Around& out, const Rows& before, const Selection& was, const Selection& is, EditSent edit, std::int64_t next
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
    aroundSelections(const Rows& before, const Rows& after, EditSent edit, std::int64_t by) {
      using enum EditSent::Kind;
      const auto& was = before.selections;
      const auto& is = after.selections;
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
        const Rows& before, const Rows& after, const std::vector<Moved::Stretch>& stayed, const TouchedLines& touched
    ) {
      for (std::int64_t line = touched.first; line <= touched.lastBefore(); ++line) {
        const auto* const row = lineOf(before, line);
        if (row == nullptr) {
          return false;
        }
        for (const auto& stretch : stayed) {
          const auto first = std::max<std::int64_t>(stretch.first, row->position);
          const auto last = std::min<std::int64_t>(stretch.last, endOf(*row));
          const bool withEnd = !row->cut && first <= endOf(*row) && stretch.last > endOf(*row);
          if (first >= last && !withEnd) {
            continue;
          }
          const auto* const now = holding(after, first + stretch.by);
          if (now == nullptr) {
            return false;
          }
          const auto text = std::string_view(row->text).substr(static_cast<std::size_t>(first - row->position));
          const auto there =
              std::string_view(now->text).substr(static_cast<std::size_t>(first + stretch.by - now->position));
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

  Moved movedBy(const Rows& before, const Rows& after, EditSent edit, const std::optional<TouchedLines>& touched) {
    if (edit.indents && std::ranges::all_of(before.selections, &Selection::empty)) {
      edit.kind = EditSent::Kind::Insert;
    }
    if (!touched || edit.kind == EditSent::Kind::Other) {
      return {};
    }
    const auto under = below(before, after, *touched);
    if (under) {
      if (auto exact = aroundSelections(before, after, edit, under->by);
          exact && holds(before, after, *exact, *touched)) {
        return Moved(std::move(*exact));
      }
    }
    std::vector<Moved::Stretch> stayed;
    if (const auto* const row = lineOf(before, touched->first); row != nullptr && row->position > 0) {
      stayed.push_back({.last = row->position});
    } else if (row == nullptr && !before.rows.empty() && touched->first > before.firstLine && !before.rows.back().cut) {
      stayed.push_back({.last = static_cast<std::uint32_t>(endOf(before.rows.back()) + 1)}); // of what is known
    }
    if (under && under->first != kEnd) {
      stayed.push_back(*under);
    }
    return Moved(std::move(stayed));
  }
} // namespace luciole::incant
