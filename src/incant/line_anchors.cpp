#include "incant/line_anchors.h"

#include "incant/line_places.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <utility>
#include <variant>

namespace luciole::incant {
  namespace {
    // Ranges for one read, each of a line and the one after it.
    constexpr std::size_t kMostReads = kReadLimit / 2;

    request::LineRange withNext(std::uint32_t line) { return {.firstLine = line, .lineCount = 2}; }

    void sortById(std::vector<Mark>& marks) { std::ranges::sort(marks, {}, &Mark::id); }
  } // namespace

  LineAnchors::~LineAnchors() {
    if (m_planted) {
      m_text.ask(request::mark(m_layer, {}), [](const Reply&) {});
    }
  }

  void LineAnchors::change(std::move_only_function<void(std::vector<Anchor>& anchors)> change) {
    m_changes.push_back(std::move(change));
    run();
  }

  void LineAnchors::heard() {
    if (!m_anchors.empty()) { // what else waits runs on its own
      run();
    }
  }

  void LineAnchors::run() {
    if (m_asking) {
      return; // called again with the answer
    }
    if (!m_text.settled()) {
      // The last answer to come may be a refusal, which brings no rows.
      if (!std::exchange(m_waiting, true)) {
        m_text.whenSettled([this, alive = std::weak_ptr<int>(m_alive)] {
          if (!alive.expired()) {
            m_waiting = false;
            run();
          }
        });
      }
      return;
    }
    if (m_planted && m_edits != edits()) {
      locate();
      return;
    }
    if (m_next) {
      carryNext();
    } else if (!m_changes.empty()) {
      m_next = m_anchors;
    } else {
      return;
    }
    // A change may ask for another one.
    for (auto& change : std::exchange(m_changes, {})) {
      change(*m_next);
    }
    plant();
  }

  void LineAnchors::carryNext() {
    const auto by = static_cast<std::int64_t>(m_text.rows().lineCount) - m_nextLineCount;
    std::vector<const Anchor*> known;
    known.reserve(m_anchors.size());
    std::ranges::transform(m_anchors, std::back_inserter(known), [](const Anchor& anchor) { return &anchor; });
    std::ranges::sort(known, {}, &Anchor::id);
    std::erase_if(*m_next, [&](Anchor& anchor) {
      const auto at = std::ranges::lower_bound(known, anchor.id, {}, &Anchor::id);
      if (at != known.end() && (*at)->id == anchor.id) {
        anchor = **at;
        return false;
      }
      if (m_follow == Follow::Text) {
        return true; // no mark tells whether the edit changed its text
      }
      // Lines under the caret took the way the end of the text took.
      if (anchor.first > m_nextCaretLine) {
        anchor.first = static_cast<std::uint32_t>(std::max<std::int64_t>(0, anchor.first + by));
        anchor.last = static_cast<std::uint32_t>(std::max<std::int64_t>(0, anchor.last + by));
      }
      return false;
    });
  }

  void LineAnchors::ask(Request request, std::move_only_function<void(Reply& reply)> take) {
    m_asking = true;
    m_text.ask(
        std::move(request),
        [this, alive = std::weak_ptr<int>(m_alive), edits = edits(), revision = m_text.revision(),
         take = std::move(take)](Reply reply) mutable {
          if (alive.expired()) {
            return;
          }
          m_asking = false;
          if (edits == this->edits() && revision == m_text.revision()) {
            take(reply);
          } else {
            run();
          }
        }
    );
  }

  void LineAnchors::plant() {
    const auto count = m_text.rows().lineCount;
    m_nextLineCount = count;
    m_nextCaretLine = m_text.rows().caretLine;
    std::erase_if(*m_next, [count](const Anchor& a) {
      return a.last < a.first || a.last >= count || (a.joined && a.first == 0);
    });
    std::ranges::stable_sort(*m_next, {}, &Anchor::first);
    std::vector<request::LineRange> lines;
    lines.reserve(m_next->size());
    for (const auto& anchor : *m_next) {
      if (anchor.joined) {
        lines.push_back({.firstLine = anchor.first - 1, .lineCount = 1});
        lines.push_back({.firstLine = anchor.last + 1, .lineCount = 0});
      } else {
        lines.push_back({.firstLine = anchor.first, .lineCount = anchor.last - anchor.first + 1});
      }
    }
    m_asking = true;
    askStretches(m_text, std::move(lines), [this, alive = std::weak_ptr<int>(m_alive)](auto stretches) {
      if (alive.expired()) {
        return;
      }
      m_asking = false;
      if (!stretches) {
        if (m_text.closed()) {
          m_next.reset();
        }
        run();
        return;
      }
      m_anchors = std::move(*m_next);
      m_next.reset();
      m_edits = edits();
      m_lineMoves = m_text.lineMoves();
      m_lineCount = m_text.rows().lineCount;
      std::vector<Mark> marks;
      marks.reserve(m_anchors.size());
      m_places.clear();
      m_places.reserve(m_anchors.size());
      auto found = stretches->begin();
      for (const auto& anchor : m_anchors) {
        Place place{.start = found->start, .end = found->end};
        if (anchor.joined) {
          place = {.start = found->end, .end = std::next(found)->end, .toEnd = anchor.last + 1 == m_lineCount};
          ++found;
        }
        ++found;
        marks.push_back({.start = place.start, .end = place.end, .id = static_cast<std::uint32_t>(marks.size())});
        m_places.push_back(place);
      }
      m_text.ask(request::mark(m_layer, marks), [](const Reply&) {});
      m_planted = !m_anchors.empty();
      moved();
      run();
    });
  }

  void LineAnchors::locate() {
    ask(request::marks(m_layer), [this](Reply& reply) {
      auto* marks = std::get_if<Marks>(&reply);
      if (marks == nullptr || marks->marks.size() != m_anchors.size()) {
        return;
      }
      sortById(marks->marks);
      const auto count = m_text.rows().lineCount;
      const auto moves = m_text.lineMoves() - m_lineMoves;
      m_searches.assign(m_anchors.size(), {});
      m_runs.clear();
      std::int64_t lastMove = 0;
      for (std::size_t i = 0; i < m_anchors.size(); ++i) {
        const auto& [layer, start, end, id, changed] = marks->marks[i];
        m_searches[i] = {.position = start, .end = end, .changed = changed, .low = 0, .high = count};
        if (moves == 0) {
          put(i, startLine(m_anchors[i]));
          continue;
        }
        const auto move = static_cast<std::int64_t>(start) - m_places[i].start;
        if (moves > 1 || m_runs.empty() || move != lastMove) {
          m_runs.push_back({.first = i, .last = i});
        } else {
          m_searches[m_runs.back().last].waits = m_runs.back().last != m_runs.back().first;
          m_runs.back().last = i;
        }
        lastMove = move;
      }
      probe();
    });
  }

  // A line is nearly always where it was, or as many lines further on as the text got longer.
  void LineAnchors::probe() {
    const auto count = m_text.rows().lineCount;
    const auto shifted = [&](std::uint32_t line) {
      const auto by = static_cast<std::int64_t>(count) - m_lineCount;
      return static_cast<std::uint32_t>(std::clamp<std::int64_t>(line + by, 0, count - 1));
    };
    std::vector<request::LineRange> ranges;
    std::vector<std::pair<std::size_t, std::size_t>> asked; // an anchor and the range it hopes to be in
    const auto look = [&](std::size_t anchor, std::uint32_t line) {
      const auto range = withNext(line);
      const auto known =
          std::ranges::find(ranges.end() - std::min<std::ptrdiff_t>(2, std::ssize(ranges)), ranges.end(), range);
      asked.emplace_back(anchor, static_cast<std::size_t>(known - ranges.begin()));
      if (known == ranges.end()) {
        ranges.push_back(range);
      }
    };
    for (std::size_t i = 0; i < m_searches.size() && ranges.size() + 2 <= kMostReads; ++i) {
      const auto& search = m_searches[i];
      if (search.found || search.waits) {
        continue;
      }
      if (!search.guessed) {
        const auto before = std::min(startLine(m_anchors[i]), count - 1);
        const auto after = shifted(startLine(m_anchors[i]));
        look(i, before);
        look(i, after);
      } else {
        look(i, search.low + ((search.high - search.low) / 2));
      }
    }
    if (ranges.empty()) {
      if (!fillRuns()) {
        probe();
        return;
      }
      lookAtEnds();
      return;
    }
    ask(request::read(ranges), [this, asked = std::move(asked), count = ranges.size()](Reply& reply) {
      const auto* lines = std::get_if<Lines>(&reply);
      if (lines == nullptr || lines->parts.size() != count) {
        return;
      }
      for (const auto& [anchor, part] : asked) {
        narrow(anchor, lines->parts[part]);
      }
      probe();
    });
  }

  void LineAnchors::lookAtEnds() {
    std::vector<request::LineRange> ranges;
    std::vector<std::size_t> asked;
    for (std::size_t i = 0; i < m_searches.size(); ++i) {
      auto& search = m_searches[i];
      if (!m_places[i].toEnd || search.changed || m_anchors[i].changed) {
        continue;
      }
      ranges.push_back({.firstLine = search.line + 1 + m_anchors[i].last - m_anchors[i].first, .lineCount = 1});
      asked.push_back(i);
    }
    if (ranges.empty()) {
      finish();
      return;
    }
    ask(request::read(ranges), [this, asked = std::move(asked)](Reply& reply) {
      const auto* lines = std::get_if<Lines>(&reply);
      for (std::size_t i = 0; i < asked.size(); ++i) {
        const auto* const part = lines != nullptr && i < lines->parts.size() ? &lines->parts[i] : nullptr;
        // A row that was cut off does not tell where its line ends, and of very many some get no answer.
        const bool known = part != nullptr && !part->rows.empty() && !part->rows[0].cut;
        auto& search = m_searches[asked[i]];
        search.changed = !known || part->rows[0].position + part->rows[0].text.size() != search.end;
      }
      finish();
    });
  }

  // Only now, as an edit may have ended the search at any step of it, and the next one starts from what was right last.
  void LineAnchors::finish() {
    bool same = true;
    for (std::size_t i = 0; i < m_anchors.size(); ++i) {
      auto& anchor = m_anchors[i];
      const auto& search = m_searches[i];
      const auto line = search.line + (anchor.joined ? 1 : 0);
      same = same && line == anchor.first && (anchor.changed || !search.changed);
      anchor.last = line + (anchor.last - anchor.first);
      anchor.first = line;
      anchor.changed |= search.changed;
      m_places[i].start = search.position;
      m_places[i].end = search.end;
    }
    m_searches = {};
    m_runs = {};
    m_edits = edits();
    m_lineMoves = m_text.lineMoves();
    m_lineCount = m_text.rows().lineCount;
    if (!same) {
      moved();
    } else if (onSettled) {
      onSettled();
    }
    run();
  }

  bool LineAnchors::fillRuns() {
    bool all = true;
    const auto moved = [this](std::size_t i) {
      return static_cast<std::int64_t>(m_searches[i].line) - startLine(m_anchors[i]);
    };
    for (const auto& run : m_runs) {
      const bool together = moved(run.first) == moved(run.last);
      for (auto i = run.first + 1; i < run.last; ++i) {
        if (!m_searches[i].waits) {
          break; // done already
        }
        m_searches[i].waits = false;
        if (together) {
          put(i, static_cast<std::uint32_t>(startLine(m_anchors[i]) + moved(run.first)));
        }
        all = all && together;
      }
    }
    return all;
  }

  void LineAnchors::put(std::size_t index, std::uint32_t line) {
    m_searches[index].line = line;
    m_searches[index].found = true;
  }

  void LineAnchors::narrow(std::size_t index, const Lines::Part& part) {
    auto& search = m_searches[index];
    const bool last = search.high - search.low <= 1;
    search.guessed = true;
    if (search.found || part.rows.empty()) {
      return;
    }
    if (!last && search.position < part.rows[0].position) {
      search.high = std::max(search.low + 1, std::min(search.high, part.firstLine));
    } else if (!last && part.rows.size() > 1 && search.position >= part.rows[1].position) {
      search.low = std::min(search.high - 1, std::max(search.low, part.firstLine + 1));
    } else {
      put(index, part.firstLine);
    }
  }

  void LineAnchors::moved() {
    if (onMoved) {
      onMoved();
    }
  }
} // namespace luciole::incant
