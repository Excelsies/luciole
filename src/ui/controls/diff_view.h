#pragma once

#include "core/timer_manager.h"
#include "editing/diff_layout.h"
#include "render/core/color.h"
#include "render/scene/input_area.h"
#include "render/scene/node.h"
#include "ui/controls/diff_hooks.h"
#include "ui/controls/diff_texts.h"
#include "ui/controls/edge_scroll.h"
#include "ui/controls/row_painter.h"
#include "ui/signal.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class Box;
class GlyphBatchNode;
class Scrollbar;
class TextClipboard;
class TextureManager;

// What became of the byte order mark a text may start with. It is in no line, so no change shows it.
enum class DiffStartMark : std::uint8_t { Same, Added, Removed };

// What a view of changes says of the two texts as a whole.
struct DiffSummary {
  std::size_t changes = 0;
  std::uint32_t added = 0; // lines
  std::uint32_t removed = 0;
  bool onlyLineBreaks = false; // every change is in line breaks, a missing last one included
  DiffStartMark startMark = DiffStartMark::Same;
  bool operator==(const DiffSummary&) const = default;
};

// Shows what changed from one text to another, both held by the text engine: below each other, removed lines before the
// added ones, or side by side with changed lines paired in order. Long unchanged stretches are folded to one row. It
// knows neither files nor where the texts come from, and the texts cannot be edited in it.
//
// What stands in which row is DiffLayout's to say, what the lines hold DiffTexts'. The view asks for the lines in view
// and kRowsBeside more on each side, holds nothing of the others, and draws from the glyph texture the editors use. A
// scroll to lines it does not have waits for them for at most kPatience. A hidden view holds no texture and no mesh,
// and one that shows all it has to runs nothing.
//
// The owner calls update() once per frame before layout; hooks.frameNeeded asks for that frame.
class DiffView final : public Node {
public:
  using Side = luciole::editing::DiffSide;

  static constexpr std::chrono::microseconds kDrawBudget{2000};
  static constexpr std::chrono::milliseconds kPatience{50};
  static constexpr std::uint32_t kRowsBeside = 16;
  static constexpr float kDefaultTextSize = 12.0F;
  static constexpr float kMinTextSize = 6.0F;
  static constexpr float kMaxTextSize = 48.0F;

  // The documents are open in one engine; they and the clipboard belong to the caller and outlive the view. The view
  // uses the documents' selections.
  DiffView(luciole::incant::Document& older, luciole::incant::Document& newer, TextClipboard& clipboard);
  ~DiffView() override;
  DiffView(const DiffView&) = delete;
  DiffView& operator=(const DiffView&) = delete;

  // Puts `text` in place of the newer one and compares again. What is read stays where it is on the screen.
  void replaceNewer(std::string text);
  void setIgnoreBlanks(bool ignore);
  bool ignoresBlanks() const noexcept { return m_ignoreBlanks; }
  // Side by side is shown while there is room for it, else the texts are below each other.
  void setSideBySide(bool wanted);
  bool sideBySide() const noexcept { return m_layout.sideBySide(); }
  bool sideBySideFits() const;

  // Goes to the change after or before the one in view; false when there is none.
  bool nextChange() { return stepChange(true); }
  bool previousChange() { return stepChange(false); }
  // Opens what hides the line and scrolls until it is in view.
  void reveal(Side side, std::uint32_t line);
  // Handles a pressed key the view knows; true when it was consumed. Every key is left to the caller while hidden.
  bool key(const InputArea::KeyData& key);

  // Logical pixels of prose; code is a little smaller. Clamped to [kMinTextSize, kMaxTextSize].
  void setTextSize(float size);
  void setShown(bool shown);
  void update();
  // Logical pixels, clamped to the content.
  void scrollTo(double x, double y);

  // Of the last comparison; none before the first.
  const std::optional<DiffSummary>& summary() const noexcept { return m_summary; }
  // Lines of the newer text.
  std::uint32_t newerLines() const { return m_texts.lines(Side::Newer); }
  std::optional<std::size_t> changeInView() const noexcept { return m_inView; }
  // Why nothing is compared any more, for the log; empty while all is well.
  const std::string& failure() const noexcept { return m_failure; }
  const luciole::editing::DiffLayout& rowLayout() const noexcept { return m_layout; }

  double scrollX() const { return m_left / m_scale; }
  double scrollY() const { return m_top / m_scale; }
  double maxScrollX() const { return overflow().first / m_scale; }
  double maxScrollY() const { return overflow().second / m_scale; }
  // A row across the view, and the place of a byte of a line in view, in logical pixels from the view's top left.
  LayoutRect rowRect(std::uint32_t row) const;
  std::optional<LayoutRect> cellRect(Side side, std::uint32_t line, std::uint32_t byte) const;
  // All in view is drawn as the engine has it, and nothing is on its way.
  bool settled() const;
  std::size_t textureBytes() const { return m_painter.textureBytes(); }
  // Rectangles and characters in the meshes.
  std::size_t quads() const;
  std::size_t linesHeld() const { return m_texts.linesHeld(); }
  std::size_t changesHeld() const { return m_texts.changesHeld(); }

  InputArea& inputArea() const noexcept { return *m_area; }

  // The colors taken from the palette.
  struct Colors {
    Color removedLine;
    Color removedWord;
    Color removedSign;
    Color addedLine;
    Color addedWord;
    Color addedSign;
    Color blank; // beside a line that has no partner
    Color fold;
    Color selection;
    Color inView; // marks the change gone to
  };
  const Colors& colors() const noexcept { return m_colors; }

  DiffHooks hooks;

protected:
  void doLayout(Renderer& renderer) override;
  void doInvalidateGpuResources(Renderer& renderer) override;

private:
  using Layout = luciole::editing::DiffLayout;
  using Row = luciole::editing::DiffRow;
  using RowKind = luciole::editing::DiffRowKind;
  using Texts = luciole::DiffTexts;

  // One column of text with its line numbers; below each other there is only one.
  struct Pane {
    Node* layer = nullptr;
    GlyphBatchNode* text = nullptr;
    GlyphBatchNode* gutter = nullptr;
  };
  struct RowRange {
    std::uint32_t first = 0;
    std::uint32_t last = 0; // exclusive
  };
  // A place in the text that stays the same when rows come and go.
  struct Point {
    Side side = Side::Newer;
    std::uint32_t line = 0;
    std::uint32_t byte = 0;
    bool operator==(const Point&) const = default;
  };
  struct Selection {
    Point anchor;
    Point head;
  };
  // A line and how far above the top of the view it begins, in device pixels.
  struct Reading {
    Side side = Side::Newer;
    std::uint32_t line = 0;
    double above = 0;
  };
  // What a press on a fold's row does, by the cells it takes in the row.
  struct FoldRow {
    std::string text;
    luciole::editing::RowCells cells;
    std::vector<luciole::incant::Token> tokens;
    std::uint32_t aboveEnd = 0; // the first cells show more above the fold, those up to belowEnd more below it
    std::uint32_t belowEnd = 0;
  };

  // diff_view.cpp
  void heard(Texts::News news);
  void compared();
  void refresh();
  void ensureFont();
  void releaseGraphics();
  void applyLayoutChoice();
  // What is read at the top of the view: its first row, or the first one of `side` whose line is held.
  std::optional<Reading> reading(std::optional<Side> side = std::nullopt) const;
  void keepReading(const std::optional<Reading>& place);
  void ask();
  // Moves what is shown to where it is to stand; false while that waits for its lines.
  bool follow();
  void noteChangeInView();
  bool stepChange(bool forward);
  void openFold(std::uint32_t row, Layout::Open how);
  void scrollToDevice(double left, double top);
  void needFrame();
  void layoutBars(Renderer& renderer);

  bool changeShows(std::size_t change) const;

  // Device pixels.
  int margin() const;
  int cellWidth() const noexcept { return m_painter.cellWidth(); }
  int cellHeight() const noexcept { return m_painter.cellHeight(); }
  std::uint32_t digits() const;
  // Only the number of the text a line is in is shown when two would leave too little room.
  bool twoNumbers() const;
  int gutter() const;
  int paneWidth() const;
  int paneLeft(std::size_t pane) const;
  int textWidth() const { return paneWidth() - gutter(); }
  std::pair<double, double> overflow() const;
  RowRange rowsAt(double top) const;
  double rowTop(std::uint32_t row) const { return margin() - m_shownTop + m_layout.top(row, cellHeight()); }
  bool known(RowRange rows) const;
  // The text whose line a row shows in the only pane.
  static Side shownSide(const Row& row) { return row.kind == RowKind::Removed ? Side::Older : Side::Newer; }

  // diff_view_draw.cpp
  void readPalette();
  void buildMeshes();
  void buildPane(std::size_t index, RowRange rows);
  // The colors under a row's text.
  void addGround(const Pane& pane, std::uint32_t at, const Row& row, Side side, double y, double width);
  void addLine(const Pane& pane, std::uint32_t at, const Row& row, Side side, double y, double width);
  // What is selected of the line a row shows in the text of `side`.
  std::optional<luciole::RowPainter::Columns>
  selectedColumns(std::uint32_t at, Side side, const luciole::DiffLine& line) const;
  void addWords(const Pane& pane, const Row& row, Side side, const luciole::DiffLine& line, double y);
  void addNumbers(const Pane& pane, const Row& row, Side side, double y);
  void buildFolds(RowRange rows);
  FoldRow foldRow(const Row& row) const;
  std::string breakNote(const Row& row, const luciole::DiffLine& line) const;

  // diff_view_input.cpp
  void wirePointer();
  void press(const InputArea::PointerData& pointer);
  void hover(const InputArea::PointerData& pointer);
  void drag(float x, float y);
  bool wheel(const InputArea::PointerData& pointer);
  std::optional<std::uint32_t> rowUnder(float y) const;
  // The end of a fold a press at this place opens.
  std::optional<Layout::Open> foldPartAt(std::uint32_t row, float x) const;
  Point pointAt(float x, float y, Side side) const;
  double columnAt(float x, Side side) const;
  // The rows of the selection from its first to its last point.
  struct Extent {
    Point from;
    Point to;
    std::uint32_t first = 0;
    std::uint32_t last = 0; // inclusive
  };
  std::optional<Extent> extent() const;
  bool before(const Point& a, const Point& b) const;
  // The word or line at a place, as m_granularity says.
  Selection around(const Point& at) const;
  std::vector<Texts::Piece> selectedPieces() const;
  void selectAll();
  void copy();

  TextClipboard& m_clipboard;
  Texts m_texts;
  Layout m_layout;
  std::optional<DiffSummary> m_summary;
  std::string m_failure;
  bool m_ignoreBlanks = false;
  bool m_wantsSideBySide = false;

  Box* m_background = nullptr;
  std::array<Pane, 2> m_panes{};
  GlyphBatchNode* m_foldBatch = nullptr; // rows that go across both panes
  Box* m_divider = nullptr;
  InputArea* m_area = nullptr;
  Scrollbar* m_verticalBar = nullptr;
  Scrollbar* m_horizontalBar = nullptr;

  TextureManager* m_textures = nullptr;
  luciole::RowPainter m_painter; // holds glyphs only while the view is shown
  Colors m_colors;
  Signal<>::ScopedConnection m_paletteConn;
  float m_textSize = kDefaultTextSize;
  double m_scale = 1;
  float m_viewportWidth = 0;
  float m_viewportHeight = 0;

  // Where the view is to stand and where it stands, in device pixels.
  double m_left = 0;
  double m_top = 0;
  double m_shownLeft = 0;
  double m_shownTop = 0;
  Timer m_patience; // runs while what is to be shown waits for its lines
  bool m_waitedEnough = false;
  bool m_moved = false;              // what is drawn is not of the rows as they are now
  bool m_dirty = true;               // the meshes are not what is to be shown
  bool m_drawn = false;              // the meshes show rows
  std::optional<Reading> m_kept;     // the place read when the comparison now running was asked for
  std::optional<std::string> m_next; // a text to replace the newer one with once that comparison is answered
  std::uint32_t m_widest = 0;        // cells of the widest line seen

  std::optional<std::size_t> m_goneTo;
  std::optional<std::size_t> m_inView;

  std::optional<Selection> m_selection;
  std::optional<Selection> m_pivot; // the word or line the press selected, which a drag extends
  enum class Granularity : std::uint8_t { None, Character, Word, Line };
  Granularity m_granularity = Granularity::None;
  std::pair<float, float> m_dragAt; // where the pointer dragged last
  EdgeScroll m_edge;
  std::chrono::steady_clock::time_point m_lastPress;
  float m_lastPressX = 0;
  float m_lastPressY = 0;
  int m_clicks = 0;
};
