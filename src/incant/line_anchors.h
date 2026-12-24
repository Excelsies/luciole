#pragma once

#include "incant/edited_text.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace luciole::incant {
  // Keeps things on the lines of an edited text through its edits. Each one is a mark in the engine, which stays on its
  // text; what line that is now is asked for only after an edit that may have moved lines. Anchors whose text moved by
  // the same number of bytes moved by the same number of lines, which is asked for the first and the last of them.
  // Without anchors nothing is asked and nothing is held.
  //
  // The owner calls heard() for every answer that brought rows. The layer belongs to these anchors alone, and the text
  // outlives them. Main thread only.
  class LineAnchors {
  public:
    struct Anchor {
      std::uint32_t id = 0; // the caller's, each one once
      std::uint32_t first = 0;
      std::uint32_t last = 0;
      bool changed = false; // its text did since it was anchored, so `last` may be wrong
      bool operator==(const Anchor&) const = default;
    };

    LineAnchors(EditedText& text, std::uint32_t layer) : m_text(text), m_layer(layer) {}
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
    bool settled() const noexcept {
      return !m_asking && m_changes.empty() && (!m_planted || m_moves == m_text.lineMoves());
    }
    // Anchors came, went or are on other lines.
    std::function<void()> onMoved;

  private:
    // An anchor whose line is being looked for, which is in [low, high).
    struct Search {
      std::uint32_t position = 0;
      std::uint32_t low = 0;
      std::uint32_t high = 0;
      std::uint32_t line = 0; // once found
      bool guessed = false;
      bool found = false;
      bool waits = false; // for the two at the ends of its run
    };
    // Anchors [first, last] whose text moved by the same number of bytes.
    struct Run {
      std::size_t first = 0;
      std::size_t last = 0;
    };

    void run();
    void plant();
    void locate();
    void probe();
    void finish();
    // Gives the anchors between the ends of each run their lines; false when some have to be looked for as well.
    bool fillRuns();
    void put(std::size_t index, std::uint32_t line);
    void narrow(std::size_t index, const Lines::Part& part);
    // Gives `take` an answer about the text as it is now; when an edit came between, all of it starts anew.
    void ask(Request request, std::move_only_function<void(Reply& reply)> take);
    void moved();

    EditedText& m_text;
    std::uint32_t m_layer;
    std::vector<Anchor> m_anchors;
    std::vector<std::move_only_function<void(std::vector<Anchor>&)>> m_changes; // waiting for the lines
    std::vector<std::uint32_t> m_starts; // of the anchors' marks when the lines were right
    std::vector<Search> m_searches;      // by the index of the anchor, which stays as it was until all are found
    std::vector<Run> m_runs;
    std::uint64_t m_moves = 0;     // of the text when the lines were right
    std::uint32_t m_lineCount = 0; // then
    std::uint32_t m_caretLine = 0; // then
    bool m_asking = false;
    bool m_planted = false;     // the engine has marks for m_anchors
    bool m_interrupted = false; // an edit came while they were put there
    std::shared_ptr<int> m_alive = std::make_shared<int>(0);
  };
} // namespace luciole::incant
