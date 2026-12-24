#include "incant/line_anchors.h"

#include "incant/line_places.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <numeric>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

namespace luciole::incant {
  namespace {
    constexpr std::uint32_t kMostTouched = kReadLimit - 2;
    constexpr std::uint32_t kNear = 256;
    constexpr std::uint32_t kSteps = 32;
    // As many marks take the engine about as long as one line more in an answer.
    constexpr std::size_t kMarksInALine = 1000;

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
    const auto answered = m_text.answeredEdits();
    if (const auto before = std::exchange(m_answered, answered); before != answered) {
      const auto& touched = m_text.touched();
      m_anywhere = m_anywhere || !touched || answered - before != 1; // it was not told of every one
      if (m_touched && touched) {
        m_touched->add(*touched);
      } else {
        m_touched = touched;
      }
    }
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
      if (!look()) {
        locate();
      }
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

  bool LineAnchors::leaveOut() {
    if (m_follow != Follow::Text || m_next->empty() || m_marksThere > 2 * m_next->size()) {
      return false;
    }
    std::vector<std::size_t> kept;
    kept.reserve(m_next->size());
    std::size_t old = 0;
    for (const auto& anchor : *m_next) {
      while (old < m_anchors.size() && m_anchors[old].id != anchor.id) {
        ++old;
      }
      if (old == m_anchors.size() || m_anchors[old] != anchor) {
        return false;
      }
      kept.push_back(old++);
    }
    for (std::size_t i = 0; i < kept.size(); ++i) {
      m_places[i] = m_places[kept[i]];
      m_marks[i] = m_marks[kept[i]];
    }
    m_places.resize(kept.size());
    m_marks.resize(kept.size());
    m_anchors = std::move(*m_next);
    m_next.reset();
    return true;
  }

  std::vector<std::optional<LineAnchors::Place>> LineAnchors::knownPlaces(const std::vector<Anchor>& anchors) const {
    std::vector<std::optional<Place>> places;
    places.reserve(anchors.size());
    // Those that stay are in the order they were in, before the new ones.
    std::size_t old = 0;
    for (const auto& anchor : anchors) {
      while (old < m_anchors.size() && m_anchors[old].id != anchor.id) {
        ++old;
      }
      // Without Follow::Text the places are those before the last edits that moved no line.
      const bool stays = m_follow == Follow::Text && old < m_anchors.size() && m_anchors[old] == anchor;
      places.push_back(stays ? std::optional(m_places[old]) : std::nullopt);
    }
    return places;
  }

  void LineAnchors::plant() {
    const auto count = m_text.rows().lineCount;
    m_nextLineCount = count;
    m_nextCaretLine = m_text.rows().caretLine;
    std::erase_if(*m_next, [count](const Anchor& a) {
      return a.last < a.first || a.last >= count || (a.joined && a.first == 0);
    });
    if (leaveOut()) {
      moved();
      run();
      return;
    }
    auto places = knownPlaces(*m_next);
    if (!std::ranges::is_sorted(*m_next, {}, &Anchor::first)) {
      std::vector<std::uint32_t> order(m_next->size());
      std::ranges::iota(order, 0U);
      std::ranges::stable_sort(order, {}, [this](std::uint32_t i) { return (*m_next)[i].first; });
      const auto inOrder = [&](const auto& from) {
        std::remove_cvref_t<decltype(from)> to;
        to.reserve(order.size());
        std::ranges::transform(order, std::back_inserter(to), [&](std::uint32_t i) { return from[i]; });
        return to;
      };
      *m_next = inOrder(*m_next);
      places = inOrder(places);
    }
    std::vector<request::LineRange> lines;
    for (std::size_t i = 0; i < places.size(); ++i) {
      const auto& anchor = (*m_next)[i];
      if (places[i]) {
        continue;
      }
      if (anchor.joined) {
        lines.push_back({.firstLine = anchor.first - 1, .lineCount = 1});
        lines.push_back({.firstLine = anchor.last + 1, .lineCount = 0});
      } else {
        lines.push_back({.firstLine = anchor.first, .lineCount = anchor.last - anchor.first + 1});
      }
    }
    m_asking = true;
    askStretches(
        m_text, std::move(lines),
        [this, alive = std::weak_ptr<int>(m_alive), places = std::move(places)](auto stretches) {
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
          countFromHere();
          std::vector<Mark> marks;
          marks.reserve(m_anchors.size());
          m_places.clear();
          m_places.reserve(m_anchors.size());
          auto found = stretches->begin();
          for (std::size_t i = 0; i < m_anchors.size(); ++i) {
            const auto& anchor = m_anchors[i];
            Place place;
            if (places[i]) {
              place = *places[i];
            } else if (anchor.joined) {
              place = {.start = found->end, .end = std::next(found)->end, .toEnd = anchor.last + 1 == m_lineCount};
              found += 2;
            } else {
              place = {.start = found->start, .end = found->end};
              ++found;
            }
            marks.push_back({.start = place.start, .end = place.end, .id = static_cast<std::uint32_t>(marks.size())});
            m_places.push_back(place);
          }
          m_marks.resize(marks.size());
          std::ranges::iota(m_marks, 0U);
          m_marksThere = static_cast<std::uint32_t>(marks.size());
          m_text.ask(request::mark(m_layer, marks), [](const Reply&) {});
          m_planted = !m_anchors.empty();
          moved();
          run();
        }
    );
  }

  bool LineAnchors::look() {
    if (m_follow != Follow::Text || m_anywhere || !m_touched || m_touched->last - m_touched->first > kMostTouched) {
      return false;
    }
    std::optional<std::size_t> below;
    for (std::size_t i = 0; i < m_anchors.size(); ++i) {
      if (startLine(m_anchors[i]) > m_touched->lastBefore()
          && (!below || startLine(m_anchors[i]) < startLine(m_anchors[*below]))) {
        below = i;
      }
    }
    std::vector<request::LineRange> ranges{
        {.firstLine = m_touched->first, .lineCount = m_touched->last - m_touched->first + 1}
    };
    if (below) {
      ranges.push_back(
          {.firstLine = static_cast<std::uint32_t>(startLine(m_anchors[*below]) + m_touched->moved), .lineCount = 1}
      );
    }
    ask(request::read(ranges), [this, below](Reply& reply) {
      const auto* const lines = std::get_if<Lines>(&reply);
      if (lines == nullptr || !takeTouched(*lines, below)) {
        locate();
      }
    });
    return true;
  }

  bool LineAnchors::takeTouched(const Lines& lines, std::optional<std::size_t> below) {
    const auto& touched = *m_touched;
    if (lines.parts.size() != (below ? 2 : 1) || lines.parts[0].rows.empty()) {
      return false;
    }
    const auto ownMarks = [this](const Lines::Part& part) {
      std::vector<Mark> marks;
      std::ranges::copy_if(part.marks, std::back_inserter(marks), [this](const Mark& mark) {
        return mark.layer == m_layer;
      });
      sortById(marks);
      return marks;
    };
    const auto markOf = [this](const std::vector<Mark>& marks, std::size_t index) {
      const auto at = std::ranges::lower_bound(marks, m_marks[index], {}, &Mark::id);
      return at != marks.end() && at->id == m_marks[index] ? &*at : nullptr;
    };
    std::int64_t further = 0; // bytes, for all below
    if (below) {
      const auto& part = lines.parts[1];
      const auto marks = ownMarks(part);
      const auto* const mark = markOf(marks, *below);
      if (mark == nullptr || part.rows.empty() || mark->start < part.rows[0].position) {
        return false;
      }
      further = static_cast<std::int64_t>(mark->start) - m_places[*below].start;
    }
    const auto& rows = lines.parts[0].rows;
    const auto marks = ownMarks(lines.parts[0]);
    struct Near {
      std::size_t index = 0;
      std::uint32_t line = 0;
      const Mark* mark = nullptr;
      bool changed = false;
    };
    std::vector<Near> near;
    for (std::size_t i = 0; i < m_anchors.size(); ++i) {
      const auto& anchor = m_anchors[i];
      if (anchor.changed) {
        return false; // it is not known where it ends
      }
      if (startLine(anchor) > touched.lastBefore() || anchor.last < touched.first) {
        continue;
      }
      const auto* const mark = markOf(marks, i);
      if (mark == nullptr) {
        return false;
      }
      auto line = startLine(anchor);
      if (mark->start >= rows.front().position) {
        const auto after = std::ranges::upper_bound(rows, mark->start, {}, &Row::position);
        const auto& row = *std::prev(after);
        if (after == rows.end() && !row.cut && mark->start > row.position + row.text.size()) {
          return false;
        }
        line = touched.first + static_cast<std::uint32_t>(std::distance(rows.begin(), after)) - 1;
      } else if (mark->start != m_places[i].start) {
        return false;
      }
      bool changed = mark->changed;
      const auto last = static_cast<std::size_t>(line) + 1 + anchor.last - anchor.first;
      if (m_places[i].toEnd && last >= touched.first && last - touched.first < rows.size()) {
        // Text put in where a joined anchor ends at the end of the text is not in its mark.
        const auto& row = rows[last - touched.first];
        changed = changed || row.cut || row.position + row.text.size() != mark->end;
      }
      near.push_back({.index = i, .line = line, .mark = mark, .changed = changed});
    }
    bool same = true;
    if (touched.moved != 0 || further != 0) {
      for (std::size_t i = 0; i < m_anchors.size(); ++i) {
        auto& anchor = m_anchors[i];
        if (startLine(anchor) > touched.lastBefore()) {
          anchor.first = static_cast<std::uint32_t>(anchor.first + touched.moved);
          anchor.last = static_cast<std::uint32_t>(anchor.last + touched.moved);
          m_places[i].start = static_cast<std::uint32_t>(m_places[i].start + further);
          m_places[i].end = static_cast<std::uint32_t>(m_places[i].end + further);
          same = same && touched.moved == 0;
        }
      }
    }
    for (const auto& [index, start, mark, changed] : near) {
      auto& anchor = m_anchors[index];
      const auto line = start + (anchor.joined ? 1 : 0);
      same = same && line == anchor.first && !changed;
      anchor.last = line + (anchor.last - anchor.first);
      anchor.first = line;
      anchor.changed = changed;
      m_places[index].start = mark->start;
      m_places[index].end = mark->end;
    }
    upToDate(same);
    return true;
  }

  void LineAnchors::locate() {
    ++m_wholeLooks;
    ask(request::marks(m_layer), [this](Reply& reply) {
      auto* marks = std::get_if<Marks>(&reply);
      if (marks == nullptr || marks->marks.size() != m_marksThere) {
        return;
      }
      sortById(marks->marks);
      std::size_t used = 0; // those of the anchors go to the front
      for (const auto& mark : marks->marks) {
        if (used < m_marks.size() && mark.id == m_marks[used]) {
          marks->marks[used++] = mark;
        }
      }
      if (used != m_marks.size()) {
        return;
      }
      const auto count = m_text.rows().lineCount;
      const auto moves = m_text.lineMoves() - m_lineMoves;
      m_searches.assign(m_anchors.size(), {});
      m_runs.clear();
      for (std::size_t i = 0; i < m_anchors.size(); ++i) {
        const auto& [layer, start, end, id, changed] = marks->marks[i];
        m_searches[i] = {.position = start, .end = end, .changed = changed, .low = 0, .high = count};
      }
      m_order.resize(m_anchors.size());
      std::ranges::iota(m_order, 0U);
      std::ranges::stable_sort(m_order, {}, [this](std::uint32_t i) { return m_searches[i].position; });
      std::int64_t lastMove = 0;
      for (std::size_t at = 0; at < m_order.size(); ++at) {
        const auto i = m_order[at];
        const auto& search = m_searches[i];
        if (moves == 0) {
          put(i, startLine(m_anchors[i]));
          continue;
        }
        const auto move = static_cast<std::int64_t>(search.position) - m_places[i].start;
        // One that starts in replaced text may be on another line than those around it that moved by as many bytes.
        if (moves > 1 || m_runs.empty() || move != lastMove || search.changed) {
          m_runs.push_back({.first = at, .last = at});
        } else {
          auto& run = m_runs.back();
          m_searches[m_order[run.last]].waits = run.last != run.first;
          run.last = at;
        }
        lastMove = move;
      }
      m_sought = 0;
      m_missed = false;
      m_spent = 0;
      seek();
    });
  }

  void LineAnchors::seek() {
    const auto known = [this](std::uint32_t i) { return m_searches[i].found || m_searches[i].waits; };
    while (m_sought < m_order.size() && known(m_order[m_sought])) {
      ++m_sought;
    }
    if (m_sought == m_order.size()) {
      if (!fillRuns()) {
        m_sought = 0;
        seek();
        return;
      }
      lookAtEnds();
      return;
    }
    std::vector<std::uint32_t> lines;
    const auto count = m_text.rows().lineCount;
    const auto& next = m_searches[m_order[m_sought]];
    if (m_spent > count) {
      // Too many moved by themselves: to read on from here costs no more than what was done so far.
      for (auto line = next.low; line < count && lines.size() + 1 < kReadLimit; ++line) {
        lines.push_back(line);
      }
    } else if (m_missed) {
      // It is near those before it, or it takes a few steps, each of which leaves only a small part of the lines.
      const auto span = next.high - next.low;
      for (std::uint32_t i = 0; i < std::min(span, kNear); ++i) {
        lines.push_back(next.low + i);
      }
      for (std::uint64_t i = 1; i < kSteps; ++i) {
        lines.push_back(next.low + static_cast<std::uint32_t>(span * i / kSteps));
      }
    } else {
      // Each is as far from the one before it as it was, or has moved as the end of the text has.
      const auto* const before = m_sought > 0 ? &m_anchors[m_order[m_sought - 1]] : nullptr;
      const auto by = before != nullptr && m_searches[m_order[m_sought - 1]].found
          ? static_cast<std::int64_t>(m_searches[m_order[m_sought - 1]].line) - startLine(*before)
          : 0;
      const auto all = static_cast<std::int64_t>(count) - m_lineCount;
      for (auto i = m_sought; i < m_order.size() && lines.size() < kReadLimit; ++i) {
        if (known(m_order[i])) {
          continue;
        }
        for (const auto move : {by, all}) {
          const auto line = std::clamp<std::int64_t>(startLine(m_anchors[m_order[i]]) + move, 0, count - 1);
          // With the one after it, which tells that it is not there.
          lines.push_back(static_cast<std::uint32_t>(line));
          lines.push_back(static_cast<std::uint32_t>(std::min<std::int64_t>(line + 1, count - 1)));
        }
      }
    }
    std::ranges::sort(lines);
    lines.erase(std::ranges::unique(lines).begin(), lines.end());
    // For every range the engine goes through all marks.
    const auto beside = kBesideRead + static_cast<std::uint32_t>(m_anchors.size() / kMarksInALine);
    const auto together = readTogether(lines, beside);
    m_spent += together.lines + (together.ranges.size() * beside);
    ask(request::read(together.ranges), [this](Reply& reply) {
      if (const auto* const lines = std::get_if<Lines>(&reply)) {
        takeSought(*lines);
        seek();
      }
    });
  }

  void LineAnchors::takeSought(const Lines& lines) {
    // Where each part begins and ends, in the text and in lines.
    const auto count = m_text.rows().lineCount;
    std::uint32_t low = 0; // the last line known to start at or before the position
    auto part = lines.parts.begin();
    std::size_t row = 0;
    const auto more = [&] { return part != lines.parts.end(); };
    const auto skipEmpty = [&] {
      while (more() && row >= part->rows.size()) {
        ++part;
        row = 0;
      }
    };
    skipEmpty();
    for (auto i = m_sought; i < m_order.size(); ++i) {
      auto& search = m_searches[m_order[i]];
      while (more() && part->rows[row].position <= search.position) {
        low = part->firstLine + static_cast<std::uint32_t>(row);
        ++row;
        skipEmpty();
      }
      const auto high = more() ? part->firstLine + static_cast<std::uint32_t>(row) : count;
      if (search.found || search.waits) {
        continue;
      }
      search.low = std::max(search.low, low);
      search.high = std::min(search.high, std::max(high, search.low + 1));
      if (search.high - search.low == 1) {
        put(m_order[i], search.low);
      } else if (!more()) {
        break;
      }
    }
    m_missed = !m_searches[m_order[m_sought]].found;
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
    m_order = {};
    m_runs = {};
    upToDate(same);
  }

  void LineAnchors::countFromHere() {
    m_edits = edits();
    m_lineMoves = m_text.lineMoves();
    m_lineCount = m_text.rows().lineCount;
    m_touched.reset();
    m_anywhere = false;
    m_answered = m_text.answeredEdits();
  }

  void LineAnchors::upToDate(bool same) {
    countFromHere();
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
      const auto first = moved(m_order[run.first]);
      const bool together = first == moved(m_order[run.last]);
      for (auto at = run.first + 1; at < run.last; ++at) {
        const auto i = m_order[at];
        if (!m_searches[i].waits) {
          break; // done already
        }
        m_searches[i].waits = false;
        if (together) {
          put(i, static_cast<std::uint32_t>(startLine(m_anchors[i]) + first));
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

  void LineAnchors::moved() {
    if (onMoved) {
      onMoved();
    }
  }
} // namespace luciole::incant
