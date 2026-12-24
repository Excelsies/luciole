#pragma once

#include "incant/edited_text.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace luciole::incant {
  // Keeps things on the lines of an edited text through its edits. Each one is a mark in the engine, which stays on its
  // text; what line that is now is asked for only after an edit that may have moved lines. After an edit at one place,
  // anchors whose text moved by the same number of bytes moved by the same number of lines, which is asked for the
  // first and the last of them. After any other, each one is looked at. With Follow::Text, after edits at the
  // selections, only the anchors there are looked at, and all below move alike. Without anchors nothing is asked and
  // nothing is held.
  //
  // The owner calls heard() for every answer that brought rows. The layer belongs to these anchors alone, and the text
  // outlives them. Main thread only.
  class LineAnchors {
  public:
    struct Anchor {
      std::uint32_t id = 0; // the caller's, each one once
      std::uint32_t first = 0;
      std::uint32_t last = 0;
      // Its text did since it was anchored, so `last` may be wrong. With `joined`, so did a line that was joined to it.
      bool changed = false;
      // The line breaks before and after its lines belong to it. It is not for one that begins with the first line.
      bool joined = false;
      bool operator==(const Anchor&) const = default;
    };
    // Where the text of an anchor is, with the line breaks when it is joined to them.
    struct Place {
      std::uint32_t start = 0;
      std::uint32_t end = 0;
      // No line break was there to end a joined one, as its lines were the text's last. `end` is before that of a line
      // too long to be given whole, and after any edit such an anchor counts as changed.
      bool toEnd = false;
    };
    enum class Follow : std::uint8_t {
      Lines, // `changed` and the places are up to date only after an edit that may have moved lines
      Text,  // these are asked for after every edit
    };

    LineAnchors(EditedText& text, std::uint32_t layer, Follow follow = Follow::Lines)
        : m_text(text), m_layer(layer), m_follow(follow) {}
    ~LineAnchors();
    LineAnchors(const LineAnchors&) = delete;
    LineAnchors& operator=(const LineAnchors&) = delete;
    LineAnchors(LineAnchors&&) = delete;
    LineAnchors& operator=(LineAnchors&&) = delete;

    // Changes what is anchored: `change` gets the anchors with the lines they are on, now or once these are known.
    void change(std::move_only_function<void(std::vector<Anchor>& anchors)> change);
    void heard();

    // While !settled() the lines are those before the last edit.
    const std::vector<Anchor>& anchors() const noexcept { return m_anchors; }
    // By the index of the anchor.
    const std::vector<Place>& places() const noexcept { return m_places; }
    bool settled() const noexcept {
      return !m_asking && !m_next && m_changes.empty() && (!m_planted || m_edits == edits());
    }
    // How often an edit made it look at all of them, not only at those where it was.
    std::size_t wholeLooks() const noexcept { return m_wholeLooks; }
    // Anchors came, went, are on other lines or changed.
    std::function<void()> onMoved;
    // settled() holds again after an edit that did none of that.
    std::function<void()> onSettled;

  private:
    // What is found out about an anchor. The line its text starts in is in [low, high).
    struct Search {
      std::uint32_t position = 0;
      std::uint32_t end = 0; // of its text
      bool changed = false;
      std::uint32_t low = 0;
      std::uint32_t high = 0;
      std::uint32_t line = 0; // once found
      bool found = false;
      bool waits = false; // for the two at the ends of its run
    };
    // Those from first to last in m_order, whose text moved by the same number of bytes.
    struct Run {
      std::size_t first = 0;
      std::size_t last = 0;
    };

    // Of the edits answered, those that anchors are looked at after.
    std::uint64_t edits() const noexcept {
      return m_follow == Follow::Text ? m_text.answeredEdits() : m_text.lineMoves();
    }
    // The line that holds the start of the anchor's text.
    static std::uint32_t startLine(const Anchor& anchor) { return anchor.first - (anchor.joined ? 1 : 0); }

    void run();
    void plant();
    // When m_next only leaves out some anchors, their marks stay in the engine without a use, as long as these are not
    // the most. False otherwise.
    bool leaveOut();
    // Of these anchors, by their index; none for one that is new or on other lines.
    std::vector<std::optional<Place>> knownPlaces(const std::vector<Anchor>& anchors) const;
    // An edit came before the engine had the marks of m_next.
    void carryNext();
    // Looks at the anchors in the lines that were touched; false when these are not known or too many.
    bool look();
    // What look() asked for: the lines touched, and the one the first anchor below them starts in. False when that does
    // not fit what is known, which leaves the anchors as they are.
    bool takeTouched(const Lines& lines, std::optional<std::size_t> below);
    void locate();
    // Looks for the lines of all that locate() asked about.
    void seek();
    void takeSought(const Lines& lines);
    // Text put in where a joined anchor ends at the end of the text is not in its mark.
    void lookAtEnds();
    void finish();
    // Gives the anchors between the ends of each run their lines; false when some have to be looked for as well.
    bool fillRuns();
    void put(std::size_t index, std::uint32_t line);
    // The places and the lines are those of the text as it is now.
    void upToDate(bool same);
    void countFromHere();
    // Gives `take` an answer about the text as it is now; when an edit came between, all of it starts anew.
    void ask(Request request, std::move_only_function<void(Reply& reply)> take);
    void moved();

    EditedText& m_text;
    std::uint32_t m_layer;
    Follow m_follow;
    std::vector<Anchor> m_anchors;      // those the engine has marks for
    std::vector<std::uint32_t> m_marks; // the numbers of their marks, which ascend
    std::uint32_t m_marksThere = 0;     // in the engine
    std::vector<Place> m_places;        // when the lines were right
    std::vector<std::move_only_function<void(std::vector<Anchor>&)>> m_changes; // waiting for the lines
    std::optional<std::vector<Anchor>> m_next;                                  // on their way to the engine
    std::uint32_t m_nextLineCount = 0;                                          // of the text they are for
    std::uint32_t m_nextCaretLine = 0;                                          // in it
    std::vector<Search> m_searches;     // by the index of the anchor, which stays as it was until all are found
    std::vector<std::uint32_t> m_order; // of the searches by their positions
    std::size_t m_sought = 0;           // in m_order: all before are found, or wait
    bool m_missed = false;              // the next one was not where it was expected
    std::uint64_t m_spent = 0;          // on looking for them, in lines that could have been read
    std::vector<Run> m_runs;
    std::uint64_t m_edits = 0;             // edits() when the lines were right
    std::uint64_t m_lineMoves = 0;         // of the text then
    std::uint32_t m_lineCount = 0;         // then
    std::uint64_t m_answered = 0;          // the edits heard of
    std::optional<TouchedLines> m_touched; // since then
    bool m_anywhere = false;               // some edit since then touched it is not known what
    std::size_t m_wholeLooks = 0;
    bool m_asking = false;
    bool m_waiting = false; // for the text to settle
    bool m_planted = false; // there are marks in the engine
    std::shared_ptr<int> m_alive = std::make_shared<int>(0);
  };
} // namespace luciole::incant
