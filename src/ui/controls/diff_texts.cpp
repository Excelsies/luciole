#include "ui/controls/diff_texts.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>
#include <variant>

namespace luciole {
  namespace request = incant::request;
  using editing::DiffChange;
  using editing::DiffSide;

  namespace {
    constexpr std::uint32_t kTextEnd = std::numeric_limits<std::uint32_t>::max(); // the engine takes the nearest place
    constexpr std::array<std::uint8_t, 4> kNeeded{23, 33, 34, 35}; // replace all, read, compare and changed words
  } // namespace

  // A copy on its way: first where its pieces begin and end, then their texts.
  struct DiffTexts::Copy {
    std::vector<Piece> pieces;
    std::vector<incant::Span> places;
    std::vector<bool> pastBreak; // the place goes past the line's end to where the next line begins
    std::size_t copied = 0;
    std::string text;
    std::function<void(std::string)> done;
  };

  DiffTexts::DiffTexts(incant::Document& older, incant::Document& newer, std::function<void(News)> news)
      : m_older(older), m_newer(newer), m_news(std::move(news)) {
    m_newer.onStopped = [this] { fail(m_newer.engine().reason()); };
    m_newer.send(request::hello(), [this, alive = std::weak_ptr<int>(m_alive)](incant::Reply reply) {
      if (alive.expired()) {
        return;
      }
      const auto* hello = std::get_if<incant::Hello>(&reply);
      if (hello == nullptr || !std::ranges::all_of(kNeeded, [&](std::uint8_t operation) {
            return std::ranges::contains(hello->operations, operation);
          })) {
        fail("the engine cannot compare texts");
      }
    });
  }

  DiffTexts::~DiffTexts() { m_newer.onStopped = {}; }

  void DiffTexts::tell(News news) {
    if (m_news) {
      m_news(news);
    }
  }

  void DiffTexts::fail(std::string reason) {
    if (m_failure.empty()) {
      m_failure = reason.empty() ? "no reason given" : std::move(reason);
      m_comparing = false;
      tell(News::Failure);
    }
  }

  template <typename Answer>
  void DiffTexts::ask(incant::Document& document, incant::Request request, std::move_only_function<void(Answer)> done) {
    document.send(
        std::move(request),
        [this, alive = std::weak_ptr<int>(m_alive), run = m_run, done = std::move(done)](incant::Reply reply) mutable {
          if (alive.expired() || run != m_run || !m_failure.empty()) {
            return;
          }
          if (auto* answer = std::get_if<Answer>(&reply)) {
            done(std::move(*answer));
            return;
          }
          const auto* failure = std::get_if<incant::Failure>(&reply);
          fail(failure != nullptr ? failure->message : std::string("an answer of another kind"));
        }
    );
  }

  // A cursor at the end of a text tells its last line, and whether that is the empty one after a last break. Reading
  // the last line would tell as much, but color the whole text first.
  void DiffTexts::askTail(DiffSide side) {
    ask<incant::Rows>(
        document(side), request::pick(kTextEnd, incant::PickUnit::Cursor, false),
        [this, side](const incant::Rows& rows) {
          const bool empty = rows.caretColumn == 0;
          (side == DiffSide::Older ? m_olderTail
                                   : m_newerTail) = {.lines = rows.lineCount - (empty ? 1 : 0), .endsWithBreak = empty};
        }
    );
  }

  void DiffTexts::compare(bool ignoreBlanks) {
    if (!m_failure.empty()) {
      return;
    }
    ++m_run;
    m_ignoreBlanks = ignoreBlanks;
    m_comparing = true;
    m_keptLine.reset();
    // What was asked of the texts as they were is not waited for.
    m_olderLines.owed = false;
    m_newerLines.owed = false;
    askTail(DiffSide::Older);
    askTail(DiffSide::Newer);
    ask<incant::Changes>(
        m_newer, request::compare(m_older.number(), ignoreBlanks), [this](const incant::Changes& found) {
          m_comparing = false;
          m_changes.clear();
          m_changes.reserve(found.changes.size());
          for (const auto& change : found.changes) {
            m_changes.push_back(
                {.olderFirst = change.olderFirst,
                 .olderCount = change.olderCount,
                 .newerFirst = change.newerFirst,
                 .newerCount = change.newerCount,
                 .kind = static_cast<editing::DiffChangeKind>(change.kind)}
            );
          }
          m_olderMark = found.olderMark;
          m_newerMark = found.newerMark;
          m_olderLines = {};
          m_newerLines = {};
          m_words.clear();
          tell(News::Changes);
        }
    );
  }

  void DiffTexts::replaceNewer(std::string text, std::optional<std::uint32_t> keep) {
    if (!m_failure.empty()) {
      return;
    }
    ++m_run; // answers about the text that goes are of no use
    if (keep) {
      m_newer.send(request::pick(*keep, incant::PickUnit::Cursor, false), [](const incant::Reply&) {});
    }
    m_newer.send(
        request::reload(std::move(text)),
        [this, alive = std::weak_ptr<int>(m_alive), kept = keep.has_value()](incant::Reply reply) {
          if (alive.expired()) {
            return;
          }
          if (const auto* rows = std::get_if<incant::Rows>(&reply)) {
            m_keptLine = kept ? std::optional(rows->caretLine) : std::nullopt;
          } else if (const auto* failure = std::get_if<incant::Failure>(&reply)) {
            fail(failure->message);
          }
        }
    );
    compare(m_ignoreBlanks);
  }

  void DiffTexts::want(Wanted wanted, const std::vector<DiffChange>& changes) {
    if (!m_failure.empty() || m_comparing) {
      return;
    }
    m_olderLines.wanted = std::move(wanted.older);
    m_newerLines.wanted = std::move(wanted.newer);
    askLines(DiffSide::Older);
    askLines(DiffSide::Newer);
    std::erase_if(m_words, [&](const auto& entry) { return !std::ranges::contains(wanted.words, entry.first); });
    for (const auto change : wanted.words) {
      if (changes[change].olderCount > 0 && changes[change].newerCount > 0 && !m_words.contains(change)) {
        askWords(change, changes[change]);
      }
    }
  }

  void DiffTexts::askLines(DiffSide side) {
    auto& lines = side == DiffSide::Older ? m_olderLines : m_newerLines;
    // One request at a time: while a scroll goes on, the next one is for where it is by then.
    if (lines.owed || lines.wanted == lines.asked) {
      return;
    }
    lines.asked = lines.wanted;
    if (lines.asked.empty()) {
      lines.parts.clear();
      return;
    }
    lines.owed = true;
    ask<incant::Lines>(document(side), request::read(lines.asked), [this, side](incant::Lines answer) {
      takeLines(side, std::move(answer));
      askLines(side);
      tell(News::Lines);
    });
  }

  void DiffTexts::takeLines(DiffSide side, incant::Lines given) {
    auto& lines = side == DiffSide::Older ? m_olderLines : m_newerLines;
    lines.owed = false;
    lines.parts.clear();
    for (auto& range : given.parts) {
      Part part{.firstLine = range.firstLine, .lines = {}};
      part.lines.reserve(range.rows.size());
      for (auto& row : range.rows) {
        if (!part.lines.empty()) {
          auto& before = part.lines.back();
          const auto bytes = row.position - before.row.position - before.row.text.size();
          if (bytes == 1 || bytes == 2) { // more when the line was cut
            before.breakBytes = static_cast<std::uint8_t>(bytes);
          }
        }
        editing::RowCells cells(row.text);
        part.lines.push_back({.row = std::move(row), .cells = std::move(cells), .breakBytes = std::nullopt});
      }
      const auto& end = tail(side);
      if (!part.lines.empty() && !end.endsWithBreak && part.firstLine + part.lines.size() == end.lines) {
        part.lines.back().breakBytes = 0;
      }
      lines.parts.push_back(std::move(part));
    }
  }

  void DiffTexts::askWords(std::uint32_t change, const DiffChange& lines) {
    m_words.emplace(change, std::nullopt);
    const incant::Change asked{
        .olderFirst = lines.olderFirst,
        .olderCount = lines.olderCount,
        .newerFirst = lines.newerFirst,
        .newerCount = lines.newerCount,
        .kind = incant::ChangeKind::Text,
    };
    ask<incant::Words>(
        m_newer, request::changedWords(m_older.number(), asked, m_ignoreBlanks), [this, change](incant::Words words) {
          if (const auto at = m_words.find(change); at != m_words.end()) { // else it went out of view meanwhile
            at->second = std::move(words);
            tell(News::Lines);
          }
        }
    );
  }

  bool DiffTexts::complete() const noexcept {
    const auto here = [](const Side& side) { return !side.owed && side.asked == side.wanted; };
    return !m_comparing
        && here(m_olderLines)
        && here(m_newerLines)
        && std::ranges::all_of(m_words, [](const auto& entry) { return entry.second.has_value(); });
  }

  const DiffLine* DiffTexts::line(DiffSide side, std::uint32_t line) const {
    const auto& parts = (side == DiffSide::Older ? m_olderLines : m_newerLines).parts;
    const auto after = std::ranges::upper_bound(parts, line, {}, &Part::firstLine);
    if (after == parts.begin()) {
      return nullptr;
    }
    const auto& part = *std::prev(after);
    const auto within = line - part.firstLine;
    return within < part.lines.size() ? &part.lines[within] : nullptr;
  }

  const incant::Words* DiffTexts::words(std::uint32_t change) const {
    const auto at = m_words.find(change);
    return at != m_words.end() && at->second ? &*at->second : nullptr;
  }

  std::size_t DiffTexts::linesHeld() const {
    std::size_t count = 0;
    for (const auto* side : {&m_olderLines, &m_newerLines}) {
      for (const auto& part : side->parts) {
        count += part.lines.size();
      }
    }
    return count;
  }

  void DiffTexts::copy(std::vector<Piece> pieces, std::function<void(std::string)> done) {
    if (pieces.empty() || !m_failure.empty() || m_comparing) {
      return;
    }
    const auto copy = std::make_shared<Copy>();
    copy->pieces = std::move(pieces);
    copy->places.resize(copy->pieces.size());
    copy->pastBreak.resize(copy->pieces.size());
    copy->done = std::move(done);
    // Each piece asks its text for its first line, its last one and the one after that, so this many fit one request.
    constexpr std::size_t kPieces = incant::kReadLimit / 3;
    std::vector<std::pair<std::size_t, std::size_t>> groups;
    for (std::size_t at = 0; at < copy->pieces.size(); at += kPieces) {
      groups.emplace_back(at, std::min(at + kPieces, copy->pieces.size()));
    }
    for (const auto [first, last] : groups) {
      for (const auto side : {DiffSide::Older, DiffSide::Newer}) {
        std::vector<request::LineRange> ranges;
        std::vector<std::size_t> which;
        for (auto i = first; i < last; ++i) {
          const auto& piece = copy->pieces[i];
          if (piece.side == side) {
            ranges.push_back({.firstLine = piece.firstLine, .lineCount = 1});
            ranges.push_back({.firstLine = std::min(piece.lastLine, lines(side)), .lineCount = 2});
            which.push_back(i);
          }
        }
        const bool all = last == copy->pieces.size() && side == DiffSide::Newer;
        if (ranges.empty() && !all) {
          continue;
        }
        ask<incant::Lines>(
            document(side), request::read(ranges),
            [this, copy, which = std::move(which), side, all](const incant::Lines& answer) {
              for (std::size_t i = 0; i < which.size() && (2 * i) + 1 < answer.parts.size(); ++i) {
                const auto& piece = copy->pieces[which[i]];
                const auto& from = answer.parts[2 * i].rows;
                const auto& to = answer.parts[(2 * i) + 1].rows;
                if (from.empty() || to.empty()) {
                  continue;
                }
                const auto byteIn = [](const incant::Row& row, std::uint32_t byte) {
                  return row.position + std::min(byte, static_cast<std::uint32_t>(row.text.size()));
                };
                auto& place = copy->places[which[i]];
                place.start = byteIn(from.front(), piece.firstByte);
                if (piece.lastLine >= lines(side)) {
                  place.end = kTextEnd;
                } else if (piece.lastByte == kLineEnd && to.front().cut) {
                  // The line goes on past its row, and only where the next one begins is known.
                  copy->pastBreak[which[i]] = to.size() > 1;
                  place.end = to.size() > 1 ? to.back().position : kTextEnd;
                } else {
                  place.end = byteIn(to.front(), piece.lastByte);
                }
              }
              if (all) {
                copyPieces(copy);
              }
            }
        );
      }
    }
  }

  void DiffTexts::copyPieces(const std::shared_ptr<Copy>& copy) {
    for (std::size_t i = 0; i < copy->pieces.size(); ++i) {
      auto& text = document(copy->pieces[i].side);
      const auto& place = copy->places[i];
      ask<incant::Rows>(text, request::select({{.anchor = place.start, .head = place.end}}), [](const incant::Rows&) {
      });
      ask<incant::Copied>(text, request::copy(), [copy, i](const incant::Copied& copied) {
        // A cursor copies its whole line, which here means that the piece is empty.
        if (!copied.wholeLines) {
          if (!copy->text.empty() && !copy->text.ends_with('\n')) {
            copy->text += '\n'; // the last line of a text that has no last break
          }
          copy->text += copied.text;
          if (copy->pastBreak[i]) {
            copy->text.erase(copy->text.size() - (copy->text.ends_with("\r\n") ? 2 : 1));
          }
        }
        if (++copy->copied == copy->pieces.size()) {
          copy->done(std::move(copy->text));
        }
      });
    }
  }
} // namespace luciole
