#include "incant/line_anchors.h"

#include "incant/line_places.h"

#include <algorithm>
#include <cstddef>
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
    if (!m_anchors.empty() || !m_changes.empty()) {
      run();
    }
  }

  void LineAnchors::run() {
    if (m_asking || !m_text.settled()) {
      return; // called again with the answer that is on its way
    }
    if (m_planted && m_moves != m_text.lineMoves()) {
      locate();
      return;
    }
    if (m_changes.empty() && !m_interrupted) {
      return;
    }
    if (std::exchange(m_interrupted, false)) {
      // No mark followed that edit: lines under the caret took the way the end of the text took.
      const auto by = static_cast<std::int64_t>(m_text.rows().lineCount) - m_lineCount;
      for (auto& anchor : m_anchors) {
        if (anchor.first > m_caretLine) {
          anchor.first = static_cast<std::uint32_t>(std::max<std::int64_t>(0, anchor.first + by));
          anchor.last = static_cast<std::uint32_t>(std::max<std::int64_t>(0, anchor.last + by));
        }
      }
    }
    // A change may ask for another one.
    for (auto& change : std::exchange(m_changes, {})) {
      change(m_anchors);
    }
    plant();
  }

  void LineAnchors::ask(Request request, std::move_only_function<void(Reply& reply)> take) {
    m_asking = true;
    m_text.ask(
        std::move(request),
        [this, alive = std::weak_ptr<int>(m_alive), moves = m_text.lineMoves(), revision = m_text.revision(),
         take = std::move(take)](Reply reply) mutable {
          if (alive.expired()) {
            return;
          }
          m_asking = false;
          if (moves == m_text.lineMoves() && revision == m_text.revision()) {
            take(reply);
          } else {
            run();
          }
        }
    );
  }

  void LineAnchors::plant() {
    m_planted = false;
    m_moves = m_text.lineMoves();
    m_lineCount = m_text.rows().lineCount;
    m_caretLine = m_text.rows().caretLine;
    std::erase_if(m_anchors, [this](const Anchor& a) { return a.last < a.first || a.last >= m_lineCount; });
    std::ranges::stable_sort(m_anchors, {}, &Anchor::first);
    std::vector<request::LineRange> lines;
    lines.reserve(m_anchors.size());
    for (const auto& anchor : m_anchors) {
      lines.push_back({.firstLine = anchor.first, .lineCount = anchor.last - anchor.first + 1});
    }
    m_asking = true;
    askStretches(m_text, std::move(lines), [this, alive = std::weak_ptr<int>(m_alive)](auto stretches) {
      if (alive.expired()) {
        return;
      }
      m_asking = false;
      if (!stretches) {
        m_interrupted = !m_text.closed();
        run();
        return;
      }
      std::vector<Mark> marks;
      marks.reserve(stretches->size());
      m_starts.clear();
      for (const auto& [start, end] : *stretches) {
        m_starts.push_back(start);
        marks.push_back({.start = start, .end = end, .id = static_cast<std::uint32_t>(marks.size())});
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
      m_searches.assign(m_anchors.size(), {});
      m_runs.clear();
      std::int64_t lastMove = 0;
      for (std::size_t i = 0; i < m_anchors.size(); ++i) {
        const auto start = marks->marks[i].start;
        const auto move = static_cast<std::int64_t>(start) - m_starts[i];
        m_anchors[i].changed |= marks->marks[i].changed;
        m_searches[i] = {.position = start, .low = 0, .high = count};
        if (m_runs.empty() || move != lastMove) {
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
    std::vector<std::size_t> asked;
    for (std::size_t i = 0; i < m_searches.size() && ranges.size() + 2 <= kMostReads; ++i) {
      const auto& search = m_searches[i];
      if (search.found || search.waits) {
        continue;
      }
      if (!search.guessed) {
        ranges.push_back(withNext(std::min(m_anchors[i].first, count - 1)));
        ranges.push_back(withNext(shifted(m_anchors[i].first)));
        asked.insert(asked.end(), 2, i);
      } else {
        ranges.push_back(withNext(search.low + ((search.high - search.low) / 2)));
        asked.push_back(i);
      }
    }
    if (ranges.empty()) {
      if (!fillRuns()) {
        probe();
        return;
      }
      finish();
      return;
    }
    ask(request::read(ranges), [this, asked = std::move(asked)](Reply& reply) {
      const auto* lines = std::get_if<Lines>(&reply);
      if (lines == nullptr || lines->parts.size() != asked.size()) {
        return;
      }
      for (std::size_t i = 0; i < asked.size(); ++i) {
        narrow(asked[i], lines->parts[i]);
      }
      probe();
    });
  }

  // Only now, as an edit may have ended the search at any step of it, and the next one starts from what was right last.
  void LineAnchors::finish() {
    for (std::size_t i = 0; i < m_anchors.size(); ++i) {
      auto& anchor = m_anchors[i];
      anchor.last = m_searches[i].line + (anchor.last - anchor.first);
      anchor.first = m_searches[i].line;
      m_starts[i] = m_searches[i].position;
    }
    m_searches = {};
    m_runs = {};
    m_moves = m_text.lineMoves();
    m_lineCount = m_text.rows().lineCount;
    moved();
    run();
  }

  bool LineAnchors::fillRuns() {
    bool all = true;
    const auto moved = [this](std::size_t i) {
      return static_cast<std::int64_t>(m_searches[i].line) - m_anchors[i].first;
    };
    for (const auto& run : m_runs) {
      const bool together = moved(run.first) == moved(run.last);
      for (auto i = run.first + 1; i < run.last; ++i) {
        if (!m_searches[i].waits) {
          break; // done already
        }
        m_searches[i].waits = false;
        if (together) {
          put(i, static_cast<std::uint32_t>(m_anchors[i].first + moved(run.first)));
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
