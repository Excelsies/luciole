#pragma once

#include "editing/row_cells.h"
#include "incant/edited_text.h"
#include "render/core/color.h"
#include "render/scene/input_area.h"
#include "render/scene/node.h"
#include "ui/controls/line_place.h"
#include "ui/controls/markdown_items.h"
#include "ui/controls/row_painter.h"
#include "ui/signal.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class Box;
class GlyphBatchNode;
class Label;
class Renderer;
class Scrollbar;
class TextNode;
class TextSelectionLayout;

// Shows a Markdown text held by the text engine as it reads: headings, paragraphs, lists, quotes, tables, code in its
// colors, and rules. It changes nothing, and loads nothing: a picture is its description in words. A link that leads
// to a web page or a mail address opens on a click, through the application.
//
// The engine is asked for the blocks around the lines in view only, and nodes exist only for the parts in view, so how
// long the text is does not matter, nor how long one paragraph, one line of code or one table is. How high the whole
// is stays unknown: the scroll bar counts lines of the source.
//
// A table with more columns than fit without breaking words shows some of them, as many as fit whole, and words above
// it say which and lead to the others. Left, Right and the sideways wheel move by one. Only the columns shown are
// measured, and only they decide how high a row is.
// A hidden view holds neither glyphs nor nodes, and an idle one runs no timer.
//
// The owner calls update() once per frame before layout; hooks.frameNeeded asks for that frame.
class MarkdownView final : public Node {
public:
  static constexpr std::uint32_t kLinesBeside = 150; // asked for on each side of those in view
  static constexpr std::uint32_t kSpareLines = 40;   // with fewer left it asks again
  static constexpr float kDefaultTextSize = 12.0F;

  // Every one may stay empty; all are called on the main thread and may use the view.
  struct Hooks {
    std::function<void()> frameNeeded;
    std::function<void()> saveRequested;                        // Ctrl+S
    std::function<void()> closed;                               // Escape, or the key that opens it
    std::function<void(const std::string& address)> linkOpened; // a click on a link that may be opened
  };

  // The text belongs to the caller and outlives the view. The view starts with this place of the source at its top.
  MarkdownView(luciole::incant::EditedText& text, luciole::LinePlace place);
  ~MarkdownView() override;
  MarkdownView(const MarkdownView&) = delete;
  MarkdownView& operator=(const MarkdownView&) = delete;

  Hooks hooks;

  // Handles a pressed key; true when it was consumed, which every key is that would edit a text or type in it.
  bool key(const InputArea::KeyData& key);
  void setTextSize(float size);
  // What the renderer multiplies the size of every text by, for the system's font. The editor does not, so it is taken
  // out again: a text keeps its size from one to the other, and prose is as large as the code beside it.
  void setTextScale(float scale);
  void setShown(bool shown);
  void update();
  // The text may have another revision, or be complete now.
  void textChanged();
  // Logical pixels, down positive.
  void scrollBy(double by);
  void scrollToLine(std::uint32_t line);

  // The source line at the top, and the share of it that is above.
  luciole::LinePlace topLine() const;
  // The user scrolled it away from where it started.
  bool moved() const noexcept { return m_moved; }
  InputArea& inputArea() const noexcept { return *m_area; }
  // What is in view is what the engine has, and all of it is drawn.
  bool settled() const;
  // The address of the link at a place in the view.
  std::optional<std::string> linkAt(float x, float y);
  // The nodes that show something, and the items known of the text.
  std::size_t shownNodes() const;
  std::size_t itemCount() const noexcept { return m_parts.items.size(); }
  // Bytes of the texts and the code laid out for what is in view, and those measured so far, which is what layout
  // costs.
  std::size_t laidOutBytes() const;
  std::size_t measuredBytes() const noexcept { return m_measured; }
  // The columns shown of the table that starts at a source line, as [first, second); none when it is not in view.
  std::optional<std::pair<std::uint32_t, std::uint32_t>> shownColumns(std::uint32_t line) const;
  // The sentence shown when there is nothing else to show.
  const Label& message() const noexcept { return *m_message; }
  // Where the first part of a source line is, in logical pixels; none when it is not in view.
  std::optional<LayoutRect> lineRect(std::uint32_t line) const;

protected:
  void doLayout(Renderer& renderer) override;
  void doInvalidateGpuResources(Renderer& renderer) override;
  void doRebindRenderer(Renderer& renderer) override { m_renderer = &renderer; }

private:
  static constexpr double kCodeScale = 0.95; // code is a little smaller than prose, as in the editor

  // An address to open, or a way to other columns of a table.
  struct Link {
    std::string address;
    int columns = 0; // 1 for those after the ones shown, -1 for those before
    std::uint32_t block = 0;
    LayoutRect at; // of its part in one line

    bool leadsAs(const Link& other) const {
      return address == other.address && columns == other.columns && block == other.block;
    }
  };
  struct Text {
    TextNode* node = nullptr;
    std::vector<luciole::MarkdownLabel::Link> links;
    LayoutRect at; // in the row
    float baseline = 0;
    std::uint32_t block = 0;
  };
  // A line of code, or a part of one that is wider than the view.
  struct CodeRow {
    std::string text;
    luciole::editing::RowCells cells;
    std::vector<luciole::incant::Token> tokens;
  };
  // An item as it is laid out.
  struct Row {
    std::vector<Text> texts;
    std::vector<Node*> signs; // of a list item
    std::vector<LayoutRect> signsAt;
    std::vector<CodeRow> code;
    std::size_t bytes = 0; // of all of them
    float gap = 0;         // above it
    float above = 0;       // the words over a table, which are between the gap and its first row
    float high = 0;        // what it shows, without the room around it
    float left = 0;        // of what it shows, after the quotes and lists around it
    float height = 0;      // with the gap
    float y = 0;
  };
  // In logical pixels, with the room beside the text.
  struct ColumnWidth {
    float least = 0; // no word is broken
    float most = 0;  // nor any line
  };
  struct Table {
    std::uint32_t count = 0;   // of its columns
    std::uint32_t first = 0;   // the first one shown
    std::vector<float> widths; // of those shown
    bool partly = false;       // not all fit

    std::uint32_t last() const { return first + static_cast<std::uint32_t>(widths.size()); }
  };
  // Which columns to show next: from this one on, or as many as fit before it.
  struct ColumnGoal {
    std::uint32_t column = 0;
    bool before = false;
  };

  // markdown_view.cpp
  void needFrame();
  void relayout();
  void readPalette();
  float fontSize(float size) const noexcept { return size / m_textScale; }
  void ask(std::uint32_t top, std::uint32_t bottom);
  // Asks for lines around these, more of them each time as those known do not fill the view.
  void askFurther(std::uint32_t top, std::uint32_t bottom);
  void take(luciole::incant::Reply reply, std::uint64_t revision, std::uint32_t first, std::uint32_t last);
  void place(Renderer& renderer);
  void placeBar(Renderer& renderer);
  bool atStart() const noexcept { return m_first == 0; }
  bool atEnd() const;
  // The line a part of an item stands for, the one after an item, and the one where what it shows ends.
  double lineOf(std::size_t item, double part) const;
  double placeAfter(std::size_t item) const;
  double endOf(std::size_t item) const;
  void wirePointer();
  void hover(std::optional<std::pair<float, float>> at);
  const Text* textAt(float x, float y) const;
  std::optional<Link> findLink(float x, float y);
  // Whether a table at this height has columns that are not shown, and which one it is.
  std::optional<std::uint32_t> partlyShownAt(float y) const;
  void followLink(const Link& link);

  // markdown_view_rows.cpp
  Row& row(Renderer& renderer, std::size_t item);
  void dropRow(Row& row);
  void dropRows();
  void keepPart();
  void buildRow(Renderer& renderer, std::size_t item, Row& row);
  struct Look {
    float size = 0;
    bool strong = false;
    TextAlign align = TextAlign::Start;
  };
  float
  addText(Renderer& renderer, Row& row, std::uint32_t block, luciole::MarkdownLabel label, Look look, LayoutRect at);
  void addSigns(Renderer& renderer, std::size_t item, Row& row, float line);
  void buildCode(const luciole::incant::Block& block, const luciole::MarkdownItem& part, Row& row);
  float buildTableRow(Renderer& renderer, const luciole::MarkdownItem& part, float width, Row& row);
  float addCaption(Renderer& renderer, std::uint32_t block, const Table& table, LayoutRect at, Row& row);
  const Table& table(Renderer& renderer, std::uint32_t block, float width);
  ColumnWidth columnWidth(Renderer& renderer, const luciole::incant::Block& table, std::uint32_t column);
  // Shows other columns of a table that is partly shown: the next ones on that side, or one more.
  void moveColumns(std::uint32_t block, int side, bool all);
  float gapAbove(std::size_t item) const;
  // Logical pixels a quote or list item moves what it holds to the right.
  float indentOf(const luciole::incant::Block& block) const;
  float leftOf(std::uint32_t block) const;
  void drawShapes();
  void drawRow(std::size_t item, const Row& row);

  luciole::incant::EditedText& m_text;
  Box* m_background = nullptr;
  Node* m_layer = nullptr;
  GlyphBatchNode* m_batch = nullptr;
  Label* m_message = nullptr;
  InputArea* m_area = nullptr;
  Scrollbar* m_bar = nullptr;

  // Lines [m_first, m_last) of the source are in m_parts, as the text was at m_revision.
  std::vector<luciole::incant::Block> m_blocks;
  luciole::MarkdownTargets m_targets;
  luciole::MarkdownItems m_parts;
  std::uint32_t m_first = 0;
  std::uint32_t m_last = 0;
  std::optional<std::uint64_t> m_revision;
  std::optional<std::uint64_t> m_refused; // the revision the engine gives no blocks of
  bool m_waiting = false;                 // for the one answer on its way
  bool m_dirty = true;                    // what is shown is not what is to be shown
  std::uint32_t m_beside = kLinesBeside;  // more where many lines take little room

  // What stands at the top: an item, and how far its upper edge is above the view's.
  std::size_t m_top = 0;
  double m_into = 0;
  double m_intoPart = 0;        // the same as a part of the item's height, until that is known
  std::optional<double> m_goal; // a line to go to once its blocks are there
  bool m_seeksShare = false;    // of the goal's line, which is asked for
  bool m_moved = false;
  std::optional<float> m_barOffset; // where a drag of the bar left it
  double m_topLine = 0;             // as last laid out
  double m_bottomLine = 0;

  std::map<std::size_t, Row> m_rows;                 // the items in view
  std::map<std::uint32_t, Table> m_tables;           // those in view, by their block
  std::map<std::uint32_t, ColumnGoal> m_columnGoals; // of those whose columns were moved, by their first line
  float m_sideways = 0;                              // of the wheel, not yet a whole column
  std::size_t m_measured = 0;
  luciole::RowPainter m_painter; // holds glyphs only while the view is shown
  luciole::MarkdownInks m_inks;
  float m_textSize = kDefaultTextSize;
  float m_textScale = 1;
  float m_scale = 1;
  float m_viewWidth = 0;
  float m_viewHeight = 0;
  std::uint64_t m_metrics = 0;
  Signal<>::ScopedConnection m_paletteConn;

  std::optional<std::pair<float, float>> m_pointer;
  const Text* m_hitText = nullptr; // m_hit is its layout
  std::unique_ptr<TextSelectionLayout> m_hit;
  Renderer* m_renderer = nullptr;
  std::optional<Link> m_pressed; // the button went down on it

  std::shared_ptr<int> m_alive = std::make_shared<int>(0); // answers that arrive later check it is still there
};
