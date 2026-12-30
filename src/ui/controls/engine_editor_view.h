#pragma once

#include "core/timer_manager.h"
#include "editing/line_rows.h"
#include "editing/row_cells.h"
#include "incant/edited_text.h"
#include "incant/pattern_search.h"
#include "render/core/color.h"
#include "render/scene/input_area.h"
#include "render/scene/node.h"
#include "ui/controls/edge_scroll.h"
#include "ui/controls/editor_extension.h"
#include "ui/controls/editor_hooks.h"
#include "ui/controls/editor_line.h"
#include "ui/controls/editor_picture.h"
#include "ui/controls/line_place.h"
#include "ui/controls/row_painter.h"
#include "ui/signal.h"
#include "ui/text_input_client.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class Box;
class GlyphBatchNode;
class Scrollbar;
class TextClipboard;
class TextureManager;

namespace luciole {
  class FindBar;
  class NameList;
  class PlaceList;
} // namespace luciole

// Edits a text held by the text engine: its rows in cells of one width with line numbers beside them, in the colors
// the engine gives, with any number of selections. Long lines scroll sideways, or are broken at the view's width into
// rows, which the engine counts and numbers.
//
// Keys and presses become requests; what is drawn is always what the engine answered last. The view asks for the
// lines in view and kLinesBeside more on each side, and a scroll to lines it does not have waits for them for at most
// kPatience. Characters come from one texture that all these views share, and a frame is a few draw calls. A frame
// draws at most kDrawBudget of characters it has not drawn before, and the rest in the frames after it. A hidden view
// holds no texture and no mesh and runs no timer; an idle one runs only the caret's blink, while it has the
// keyboard and the caret is in view, for about ten seconds after the last key.
//
// Every key and command stands in one line, an EditorLine: whatever moves a caret, edits or opens a list or a field
// needs the Turn that only the line gives. A key that types goes to the engine at once, whose answers come in order.
// One whose meaning hangs on an answer still to come waits for it, and all after it wait as well.
//
// The owner calls update() once per frame before layout; onFrameNeeded asks for that frame.
class EngineEditorView final : public Node, public TextInputClient {
public:
  static constexpr std::chrono::microseconds kDrawBudget{2000};
  static constexpr std::chrono::milliseconds kPatience{50};
  static constexpr std::uint32_t kLinesBeside = 16;
  static constexpr std::uint32_t kMostBlinks = 10; // without a key; then the caret stays
  static constexpr float kDefaultTextSize = 12.0F;
  static constexpr float kMinTextSize = 6.0F;
  static constexpr float kMaxTextSize = 48.0F;

  // Both belong to the caller and outlive the view; the text is open. The view takes the text's onRows and onSaved. The
  // line is the caller's when keys are to wait longer than the view lives, and its keys then go where the caller says.
  EngineEditorView(
      luciole::incant::EditedText& text, TextClipboard& clipboard, std::shared_ptr<luciole::EditorLine> line = nullptr
  );
  ~EngineEditorView() override;
  EngineEditorView(const EngineEditorView&) = delete;
  EngineEditorView& operator=(const EngineEditorView&) = delete;

  // Handles a pressed key the editor knows; true when it was consumed. Other keys, releases and chords with Alt or
  // Super are left to the caller, and so is every key while the view is hidden. A key that has to wait counts as
  // handled; when its turn has come the line gives it to its onKey.
  bool key(const InputArea::KeyData& key);

  // Logical pixels of prose; code is a little smaller. Clamped to [kMinTextSize, kMaxTextSize].
  void setTextSize(float size);
  // Cells from one tab stop to the next, at most 16; 0 for as many as when nobody says.
  void setTabWidth(std::uint32_t cells);
  void setShown(bool shown);
  void update();
  // Puts the caret there and shows it in the middle, unless it is in view already. It belongs to what is being done now
  // and comes before all that waits in the line.
  void goTo(std::uint32_t position);
  // Keeps a place on its text through the edits to come, and gives the number that goToSpot() takes to go there, which
  // is after all that waits in the line. None before the text is there, and goToSpot() is false for a number of another
  // view, for one gone to, and for the place kept longest once more than kMostSpots are kept.
  static constexpr std::size_t kMostSpots = 50;
  std::optional<std::uint64_t> keepSpot(std::uint32_t position);
  bool goToSpot(std::uint64_t spot);
  void goToLine(const luciole::EditorLine::Turn& turn, std::uint32_t line);
  luciole::EditorLine& line() const noexcept { return *m_line; }
  // Does this after the keys before it and with their answers here, as every command; for what changes the text from
  // outside. A key after it waits until the last copy of the turn is gone.
  void inLine(std::move_only_function<void(luciole::EditorLine::Turn turn)> step);
  // The position of the caret that moved last; none while its line is not known.
  std::optional<std::uint32_t> caretPosition() const;
  // The last known line that starts at or before a position.
  std::optional<std::uint32_t> lineOf(std::uint32_t position) const {
    const auto row = indexHolding(position);
    return row ? std::optional(rowAt(*row).line) : std::nullopt;
  }
  // Logical pixels, clamped to the content.
  void scrollTo(double x, double y);
  // The line at the top, with where the top row starts in it, and putting a place there. Of a place inside a line, the
  // row that holds it goes to the top.
  luciole::LinePlace topLine() const;
  void scrollToLine(luciole::LinePlace to);

  double scrollX() const { return m_left / m_scale; }
  double scrollY() const { return m_top / m_scale; }
  double maxScrollX() const { return overflow().first / m_scale; }
  double maxScrollY() const { return overflow().second / m_scale; }
  // The caret that moved last, in logical pixels from the view's top left; none while its line is not known.
  std::optional<LayoutRect> caretRect() const;
  // The place of a byte of a known row, in the same measure; for a line that is not known, none.
  std::optional<LayoutRect> cellRect(std::uint32_t line, std::uint32_t byte) const;
  const std::string& composing() const noexcept { return m_composing; }
  // The rows in view are drawn as the engine has them, and nothing is on its way.
  bool settled() const;
  std::uint32_t lineCount() const noexcept { return rows().lineCount; }
  bool blinking() const noexcept { return m_blinkTimer.active(); }
  std::size_t textureBytes() const { return m_painter.textureBytes(); }
  // Rectangles and characters in the meshes.
  std::size_t quads() const;
  // Whether long lines are broken at the view's width. An engine that cannot do it leaves them whole, and so does one
  // that ends a layout, as one with a limit on the text does.
  bool mayWrap() const { return m_text.offers(luciole::incant::request::kLayOut); }
  void setWrapped(bool wrapped);
  bool wrapped() const;
  // The bracket at the caret, while it is shown.
  const std::optional<luciole::incant::Bracket>& bracket() const noexcept { return m_bracket; }
  // Lines a fold hides have no place in the view.
  bool lineHidden(std::uint32_t line) const;

  // Folds the innermost part of the text around the caret that is open, or every part there is, and unfolds the one
  // that starts at the caret's line, or all.
  void fold() { inLine(&EngineEditorView::foldAtCaret); }
  void unfold() { inLine(&EngineEditorView::unfoldAtCaret); }
  void foldAll() { inLine(&EngineEditorView::foldEvery); }
  void unfoldAll() { inLine(&EngineEditorView::unfoldEvery); }

  // The list of places to choose from, while it is open.
  const luciole::PlaceList* places() const noexcept { return m_places; }

  // Offers names after a pause in typing one. Off, nothing is asked for and no timer runs before the user does.
  void setCompletesWhileTyping(bool completes);
  // The names offered at the caret, while there are any.
  const luciole::NameList* names() const noexcept;

  InputArea& inputArea() const noexcept { return *m_area; }
  // The area the keyboard belongs to: a field of the find bar or of the outline while it has it, else the text.
  InputArea& keyArea() const;
  // The bar to find and replace with, while it is open.
  luciole::FindBar* findBar() const noexcept { return m_find ? m_find->bar : nullptr; }

  EditorHooks hooks;

  // Adds what a part of the application wants of the editor; the number stands for it in the calls below. Taking it
  // away removes its marks and elements too, and so does the end of the view.
  std::uint32_t extend(EditorExtension extension);
  void retract(std::uint32_t extension);
  // Puts these in the place of all marks of this kind the extension has. Their places are those of the text at this
  // revision; false, and nothing is done, when it has another one by now. An edit that comes before the lines are found
  // leaves the line marks that were there: it is told as `changed`. Marks stay on their text through every edit.
  bool setMarks(std::uint32_t extension, std::uint64_t revision, std::vector<EditorMark> marks);
  bool setLineMarks(std::uint32_t extension, std::uint64_t revision, std::vector<EditorLineMark> marks);
  // Lines are those of the text heard last. The number stands for the element; 0, and nothing is done, for a line that
  // is not there. What removeElement() takes away leaves the text at once, and is destroyed when the call that led to
  // it is over, so it may come from the element itself.
  std::uint32_t addElement(std::uint32_t extension, EditorElement element);
  void removeElement(std::uint32_t element);

  TextInputState textInputState() const override;
  void textInputApplyEdit(const TextInputEdit& edit) override;
  void textInputResetPreedit() override;
  void textInputActivated(TextInputService& service) override;
  void textInputDeactivated(TextInputService& service) override;

protected:
  void doLayout(Renderer& renderer) override;
  void doInvalidateGpuResources(Renderer& renderer) override;

private:
  using Cause = luciole::incant::EditedText::Cause;
  using Turn = luciole::EditorLine::Turn;
  using Command = void (EngineEditorView::*)(const Turn& turn);
  enum class Reveal : std::uint8_t { None, Near, Center };
  enum class Granularity : std::uint8_t { None, Character, Word, Line };

  struct RowRange {
    std::uint32_t first = 0;
    std::uint32_t last = 0; // exclusive
  };
  struct Extras;     // engine_editor_extras.h
  struct Folds;      // engine_editor_folds.h
  struct Completion; // engine_editor_completion.h
  struct Wrap;       // engine_editor_wrap.h
  struct Markdown;   // engine_editor_markdown.h

  // engine_editor_view.cpp
  const luciole::incant::Rows& rows() const { return m_text.rows(); }
  void heard(Cause cause);
  // Brings everything that is drawn up to date, as far as it is known.
  void refresh();
  void ensureFont();
  void releaseGraphics();
  void measureRows();
  void reveal();
  // Goes to where the caret, a scroll or another layout wants the view, and stays within the text.
  void moveView();
  void askForRows();
  void follow();
  int margin() const;
  int gutter() const;
  int cellWidth() const noexcept { return m_painter.cellWidth(); }
  int cellHeight() const noexcept { return m_painter.cellHeight(); }
  std::uint32_t digits() const;
  // Device pixels the content scrolls each way, in a viewport whose bars lie over the content's edges.
  std::pair<double, double> overflow() const;
  RowRange rowsAt(double top) const;
  // Device pixels from the first row's top to that of a row, and the shown row at such a height.
  double textTop(std::uint32_t row) const;
  std::uint32_t rowUnder(double y) const;
  bool known(RowRange range) const;
  // The index of a row in those that are known, or none. Those of rows() come first, and those below hidden lines
  // after them.
  std::optional<std::size_t> indexOf(std::uint32_t row) const;
  // The same for the row of the caret that moved last, and the caret's byte in it.
  std::optional<std::size_t> caretIndex() const { return indexOf(rows().caretRow); }
  std::uint32_t caretByte() const;
  std::optional<LayoutRect> rectAt(std::size_t index, std::uint32_t byte) const;
  void scrollToDevice(double left, double top);
  // The view stays where the user has put it, whatever was asked of the engine so far; what is asked next shows the
  // caret again.
  void leaveCaret();
  // Changes what stands where, while the line at the top stays there.
  void rearrange(const std::function<void()>& change);
  // An edit may have moved lines, and where those with something under them or hidden after them are now is not known:
  // the picture stays, for kPatience at most.
  bool awaitsLines();
  // It is known which lines the elements and the folds are at.
  bool anchorsSettled() const;
  void restartBlink();
  void stopBlink();
  void showCaret(bool shown);
  void needFrame();
  // The pointer alone changed what is to be drawn, which moves nothing.
  void needRedraw();
  void layoutBars(Renderer& renderer);
  void placeList();
  // Runs `action` once the positions are the engine's, if the view is still there.
  void whenSettled(std::move_only_function<void()> action);

  // engine_editor_order.cpp
  // The only way of a key or a command to move the carets or to change the text. Nothing is done for a turn that was
  // given up, or for a text that is closed.
  void act(const Turn& turn, luciole::incant::Request request, bool edits);
  // The same for what follows from an answer, such as carets that leave hidden lines.
  void send(luciole::incant::Request request, bool edits);
  void inLine(Command command);
  // Nothing is owed that decides what a key does: where the carets are, what is hidden, found or listed, and that the
  // engine was asked for the rows the view wants.
  bool calm() const;
  bool findOwes() const;
  bool namesOwed() const;
  // Runs `step` once calm() holds and those before it are done, now or later, unless the turn was given up by then.
  void whenCalm(Turn turn, std::move_only_function<void(Turn turn)> step);
  // An answer came, and calm() may hold.
  void calmer();
  // Whether what this key does hangs on answers to come. All do but those named there, which the engine can take in
  // their order without them.
  bool hangsOnAnswers(const InputArea::KeyData& key) const;
  // Tells the user why a command came to nothing.
  void say(const std::string& sentence) const;
  // The same for a command that needs the engine, when it takes nothing more; true when so.
  bool sayClosed() const;

  // engine_editor_draw.cpp
  void readPalette();
  void buildMeshes();
  // Notes what is drawn for the pointer.
  void keepPicture(RowRange range);
  void buildText(RowRange range);
  void buildGutter(RowRange range);
  void addSelections(RowRange range);
  // What is selected of a known row, as it is drawn.
  std::vector<luciole::RowPainter::Columns> selectedColumns(std::size_t index) const;
  void addComposingLine(double origin, double y);
  void addCarets();
  // A row as it is drawn: the engine's, or with the composing text put in at the caret.
  luciole::RowPainter::Row shownRow(std::size_t index) const;
  void compose();
  // Where the text of a known row starts, from the text's left edge.
  double originOf(std::size_t index) const;
  // Markdown styles, in engine_editor_markdown.cpp. askMarkdown() asks where the code blocks are once the answer at
  // hand is of another text or other lines, and the styles show from its answer on.
  bool showsMarkdown() const;
  // Of the rows heard, the first line and the one after the last.
  std::optional<std::pair<std::uint32_t, std::uint32_t>> linesHeard() const;
  bool markdownCurrent() const;
  bool markdownSettled() const;
  void askMarkdown();
  void heardBlocks(const luciole::incant::Reply& reply);
  char opening(std::size_t index, const luciole::incant::Token& token) const;
  std::vector<luciole::RowPainter::Styled> styledStretches(std::size_t index) const;
  void addShades(RowRange range);
  double rowTop(std::uint32_t row) const;

  // engine_editor_keys.cpp
  bool take(const Turn& turn, const InputArea::KeyData& key);
  bool commandKey(const Turn& turn, const InputArea::KeyData& key, bool ctrl, bool shift);
  bool editKey(const Turn& turn, const InputArea::KeyData& key, bool ctrl, bool shift);
  bool moveKey(const Turn& turn, std::uint32_t sym, bool ctrl, bool shift);
  void escape(const Turn& turn);
  void copy(const Turn& turn);
  void cut(const Turn& turn);
  // Gives the clipboard what is selected. `done` is called once it has it, and not at all when it gets nothing.
  void copyThen(Turn turn, std::move_only_function<void()> done);
  void selectAll(const Turn& turn);
  void selectNext(const Turn& turn) { act(turn, luciole::incant::request::occurrence(), false); }
  bool selectsNext() const { return m_text.offers(luciole::incant::request::kOccurrence); }
  void paste(const Turn& turn);

  // engine_editor_pointer.cpp
  void wirePointer();
  // The row at a height and the column at a width, both in logical pixels.
  std::uint32_t rowAtHeight(float y) const;
  double columnAt(float x) const;
  using Place = luciole::EditorPicture::Held;
  struct Press {
    Place place;
    std::uint32_t held = 0; // modifiers
    int clicks = 1;
  };
  // What is drawn at a point now; none when nothing is. What a press or a drag means is taken when it comes, and only
  // looked up once its turn has come.
  Place placeAt(float x, float y);
  bool nearPress(float x, float y) const;
  // Where a place is in the text as it is now: the character itself, or the edge of it that was nearest. None when an
  // edit took it away or it is not known what became of it.
  std::optional<std::uint32_t> positionOf(const Place& place, bool under) const;
  // The index of the known row a position is in.
  std::optional<std::size_t> rowWith(std::uint32_t position) const;
  void press(const Turn& turn, const Press& press);
  void drag(float x, float y);
  void extendTo(const Turn& turn, const Place& place);
  void takePivot();
  // Selects from what the press selected to these places, whichever way they are.
  void dragTo(const Turn& turn, std::uint32_t from, std::uint32_t end);
  void dragToLine(const Turn& turn, std::uint32_t line); // whose ends are not among the rows known
  bool wheel(const InputArea::PointerData& pointer);
  // Goes on scrolling while a drag is past the edge.
  void dragPast(float x, float y);

  // engine_editor_wrap.cpp
  // The rows known are those of a layout, and the view wants them to be.
  bool laidOut() const { return rows().layout != 0; }
  bool wantsLayout() const;
  // Whether what is asked for by row or line now is understood that way.
  bool mayAskForRows() const;

  // Rows asked for at once.
  std::uint32_t rowsWanted() const;
  void askForLayout();
  // The engine does not know yet by which rows a key is to go: those wanted now were not asked for.
  bool layoutOwed() const;
  // Asks for them without waiting for a frame, as far as that can be done.
  void seekLayout();
  // Called with every answer, before anything else of the view looks at its rows.
  void rowsHeard();
  void takePlace();
  void standAtPlace();
  void seekInside(std::uint32_t line, double part);
  // The line a scroll goes to: that of the fold's header when it is hidden.
  std::uint32_t goalLine() const;
  void standAtGoal();
  void startWrap();
  // Called when the view was moved without a scroll: it still is at its place.
  void keepPlace(double before);
  // Device pixels of the shortest rows there are, with their margins.
  double leastWidth() const;
  // Lines are about to go or to come back, in a layout that is on its way.
  bool linesChange() const;
  // They are, or the rows in view are still to come: the picture stays, for kPatience at most.
  bool awaitsLayout();
  bool wrapSettled() const;
  // The room below the rows for the elements between lines.
  std::vector<luciole::editing::LineRows::Gap> gaps() const;
  // The row a line ends in, as far as it is known; none for a hidden one.
  std::optional<std::uint32_t> lastRowOf(std::uint32_t line) const;
  // The text around a row that belongs to its line, as far as its rows are known and to about kMostAround bytes: that
  // of the row alone while each line is one.
  struct Around {
    std::uint32_t position = 0;
    std::string text;
  };
  static constexpr std::size_t kMostAround = 4000;
  Around lineAround(std::size_t index) const;
  // From the first byte of a row's line to that of the next line; none while they are not known.
  std::optional<std::pair<std::uint32_t, std::uint32_t>> wholeLine(std::size_t index) const;

  // engine_editor_bracket.cpp
  // Asks for the bracket at the caret, unless it is known already.
  void seekBracket();
  void addBrackets(RowRange range);

  // engine_editor_folds.cpp
  Folds& folds();
  bool foldsKnown() const; // for the text as it is now
  void withFolds(Turn turn, std::move_only_function<void(Turn turn)> action);
  void askFolds();
  void closeFolds(std::vector<luciole::incant::Fold> wanted, bool movesCarets);
  template <typename Which> void openFolds(Which which);
  void foldsMoved();
  void hideLines();
  // No selection starts or ends in hidden lines: one that comes there opens their fold, and one that was there when
  // they were hidden goes to the end of the line that stays.
  void leaveHidden();
  // A motion to a place that has to come into view.
  void moveShown(const Turn& turn, luciole::incant::Request request);
  void selectShown(const Turn& turn, luciole::incant::Selection selection) {
    moveShown(turn, luciole::incant::request::select({selection}));
  }
  void foldsHeard(Cause cause);
  void foldAtCaret(const Turn& turn);
  void unfoldAtCaret(const Turn& turn);
  void foldEvery(const Turn& turn);
  void unfoldEvery(const Turn& turn);
  void toggleFold(const Turn& turn, std::uint32_t line);
  std::optional<std::uint32_t> foldSignAt(float x, float y) const;
  // Whether a column counted from the end of the line numbers is one of their signs.
  static bool overSigns(double column);
  // Whether the press is one on a sign, or may be; `otherwise` runs when it turns out not to be.
  bool pressFold(const Turn& turn, const Place& place, std::move_only_function<void(Turn turn)> otherwise);
  void hoverFolds();
  void addFoldSigns(RowRange range);
  void addHiddenSigns(RowRange range);
  // The next row that is not hidden.
  std::uint32_t nextShown(std::uint32_t row) const;
  // The line that starts in a row, and the one that ends in it.
  std::optional<std::uint32_t> lineFrom(std::uint32_t row) const;
  std::optional<std::uint32_t> lineTo(std::uint32_t row) const;
  // By the index indexOf() gives.
  const luciole::incant::Row& rowAt(std::size_t index) const;
  const luciole::editing::RowCells& cellsAt(std::size_t index) const;
  // False for a row that came after the last frame.
  bool hasCells(std::size_t index) const { return index < m_cells.size() || index >= rows().rows.size(); }
  std::uint32_t numberOf(std::size_t index) const;
  // The known row nearest to one, and the last one that starts at or before a position.
  std::size_t indexNear(std::uint32_t row) const;
  std::optional<std::size_t> indexHolding(std::uint32_t position) const;
  void dropFarRows();
  void measureFarRows();
  void askFarRows(std::vector<luciole::incant::request::LineRange> wanted);
  void askShownRows(RowRange range);
  bool awaitsFarRows();
  template <typename Call> void eachMark(Call call) const;

  // engine_editor_places.cpp
  void followName(Turn turn, std::uint32_t position);
  // Goes to what was found, or has the application look elsewhere when this text does not declare the name.
  void followed(const Turn& turn, luciole::incant::Places places, std::uint32_t position);
  void choose(const Turn& turn, luciole::incant::Places places);
  // Lists what the text declares, with a field to filter it.
  void openOutline(const Turn& turn);
  void askOutline();
  void fillOutline(luciole::incant::Places places);
  // Asks for a line, or a line and a column.
  void openGoToLine(const Turn& turn);
  // The text is another one than when the list was made, which shows it as it is now.
  void placesHeard();
  void askPlaces();
  // The places as the list shows them.
  void listPlaces(luciole::incant::Places places);
  bool goesToLines() const { return hooks.focusWanted && m_text.offers(luciole::incant::request::kGo); }
  // Puts a list over the text.
  void showList(const Turn& turn, std::unique_ptr<luciole::PlaceList> list);
  void closePlaces();

  // engine_editor_completion.cpp
  Completion& completion();
  bool completes() const;
  // Offers the names that may be meant at the caret.
  void completeName(const Turn& turn);
  // Asks for them; with nothing before the caret every name of the text is one, which only the user may ask for.
  void askNames(bool withoutPart);
  // Shows those of the known names that start with what is before the caret.
  void narrowNames();
  void takeName(const Turn& turn, std::size_t index);
  void dropNameList();
  void closeNames();
  // Whether the list of names took the key.
  bool namesKey(const InputArea::KeyData& key);
  // A request is about to be sent, and was.
  void completionSends(const luciole::incant::Request& request, bool edits);
  void completionSent();
  void completionHeard();
  void layoutNames(Renderer& renderer);

  // engine_editor_commands.cpp
  // The same as goTo(), as a jump the user may want to come back from.
  void goTo(const Turn& turn, std::uint32_t position);
  void jump(const Turn& turn, std::uint32_t position);
  // The position of the caret that moved last, also when its line is not known.
  std::uint32_t caretAnywhere() const;
  void goBack(const Turn& turn);
  void followCaret(const Turn& turn);
  void findUses(const Turn& turn);
  // The uses of the name at the caret. Says so when there is none.
  void askUses(Turn turn, std::move_only_function<void(const Turn& turn, luciole::incant::Places uses)> use);
  // engine_editor_rename.cpp
  bool renames() const;
  void renameName(const Turn& turn);
  void openMenu(const Turn& turn, const Place& place, float x, float y);
  void openMenuAtCaret(const Turn& turn);
  void offerMenu(std::uint32_t position, LayoutRect at);
  std::vector<std::vector<EditorCommand>> commands(std::uint32_t position);
  // Where the pointer is, and whether a name under it is to be shown as a link.
  void point(std::optional<std::pair<float, float>> at, bool ctrl);
  // Finds the name under the pointer again; true when it is another one.
  bool seekLink();
  void addLink();

  // engine_editor_extensions.cpp
  Extras& extras();
  // Calls all that were added and still are.
  template <typename Call> void tell(const Call& call) const;
  void tellHeard(Cause cause);
  void tellSaved();
  void tellClosed();
  bool extensionKey(const InputArea::KeyData& key);
  void addExtensionCommands(std::vector<std::vector<EditorCommand>>& groups, std::uint32_t position) const;
  void sendMarks(std::uint32_t layer, const std::vector<luciole::incant::Mark>& marks);
  void addMarks(RowRange range);
  void addLineMarks(RowRange range);
  // The first shown row a mark that starts there is on, as far as the rows are known.
  std::uint32_t rowShownHolding(std::uint32_t position) const;
  // Shows what the mark under the pointer says.
  void seekMark();
  void placeElements();
  // Leaves room for the elements between the lines.
  void makeRoom();
  void layoutElements(Renderer& renderer);

  // engine_editor_find.cpp
  // What a view shows of its text, also once the lines are broken in another way.
  struct Stand {
    double left = 0; // device pixels, as the next one
    double top = 0;
    std::uint32_t position = 0; // where the row at the top starts
    std::uint32_t line = 0;
    double into = 0; // device pixels of that row, or of what is under it, over the top
  };
  Stand stand() const;
  void standAgain(const Stand& at);

  struct Find {
    struct Match {
      std::uint32_t start = 0;
      std::uint32_t end = 0;
    };
    luciole::FindBar* bar = nullptr;
    std::vector<Match> matches;                             // by their place
    std::uint64_t revision = 0;                             // of the text they are in
    bool known = false;                                     // the matches are those of the query
    bool waiting = false;                                   // for the one answer on its way from the text's engine
    bool again = false;                                     // ask anew once it is here
    std::unique_ptr<luciole::incant::PatternSearch> search; // for a pattern, while it is looked for
    bool replaces = false;                                  // every match, once they are known
    std::optional<bool> step;                               // go on, forward or back, once the matches are known
    std::optional<Turn> turn;                               // of what is to be done then
    std::uint32_t origin = 0;                               // where the caret was when the query was begun
    Stand view;                                             // where the text stood then
    std::uint32_t caret = 0;                                // where it is now, after
    std::uint32_t caretLine = 0;
    std::uint64_t edits = 0;   // that many of the text
    bool towardOrigin = false; // show the first match from there once they are known
    struct Opened {
      std::uint32_t header = 0; // its first line
      std::uint32_t last = 0;
      Match hidden;
    };
    std::vector<Opened> opened; // folds a match was in that was shown while the query was typed
    bool opens = false;         // such a match is shown
    std::uint64_t wished = 0;   // the text's revision when one of these two was asked for
    std::shared_ptr<int> alive = std::make_shared<int>(0); // an answer checks it is still there
    Timer rest;
  };
  void openFind(const Turn& turn, bool replace);
  void find(const Turn& turn) { openFind(turn, false); }
  void findAndReplace(const Turn& turn) { openFind(turn, true); }
  void closeFind();
  // Logical pixels the bar takes under the text.
  float findHeight(Renderer& renderer);
  // Looks for the matches anew: a pattern once its field has rested, anything else at once.
  void seekMatches();
  void askMatches();
  void askPattern();
  bool askedAnew();
  void foundMatches(luciole::incant::Reply reply);
  void showMatch(const Turn& turn, std::size_t index);
  void showOrigin(const Turn& turn);
  void closePassed(const Find::Match& shown);
  std::optional<std::size_t> matchSelected() const;
  void countMatches();
  void stepMatch(const Turn& turn, bool forward);
  void wishStep(const Turn& turn, bool forward);
  void replaceMatch(const Turn& turn, bool everywhere);
  // The text or the selection changed.
  void findHeard(Cause cause);
  void addMatches(RowRange range);
  bool findKey(const Turn& turn, const InputArea::KeyData& key, bool ctrl, bool shift);

  // engine_editor_input_method.cpp
  void setComposing(std::string text, std::size_t cursor);
  void applyInputMethod(const Turn& turn, const TextInputEdit& edit);
  void notifyInputMethod();

  luciole::incant::EditedText& m_text;
  TextClipboard& m_clipboard;
  std::shared_ptr<luciole::EditorLine> m_line;
  struct Waiting {
    Turn turn;
    std::move_only_function<void(Turn turn)> step;
  };
  std::vector<Waiting> m_waiting; // for calm()
  bool m_looksForCalm = false;

  Box* m_background = nullptr;
  Node* m_layer = nullptr;
  GlyphBatchNode* m_textBatch = nullptr;
  GlyphBatchNode* m_caretBatch = nullptr;
  GlyphBatchNode* m_gutterBatch = nullptr;
  InputArea* m_area = nullptr;
  Scrollbar* m_verticalBar = nullptr;
  Scrollbar* m_horizontalBar = nullptr;
  luciole::PlaceList* m_places = nullptr;
  std::uint32_t m_listed = 0; // counts the lists, for an answer that comes when another one may be open
  std::vector<luciole::incant::Place> m_choices;
  enum class Listed : std::uint8_t { Declarations, Uses, Outline, Lines };
  Listed m_lists = Listed::Lines;
  std::string m_listName;                   // whose places they are; none for an outline
  bool m_listOwed = false;                  // what it lists is on its way
  std::uint64_t m_listFrom = 0;             // the answered edits of the text it lists places of
  std::unique_ptr<Find> m_find;             // while the bar is open
  std::unique_ptr<Extras> m_extras;         // from the first extension on
  std::unique_ptr<Folds> m_folds;           // from the first time they are asked for
  std::unique_ptr<Completion> m_completion; // from the first time names are
  std::unique_ptr<Wrap> m_wrap;             // from the first time lines are to be broken
  std::unique_ptr<Markdown> m_markdown;     // of a Markdown text, from its first rows on
  // By the rows known: hidden lines are none in a layout, and what is between two lines stands under a row.
  luciole::editing::LineRows m_lineRows;

  TextureManager* m_textures = nullptr;
  luciole::RowPainter m_painter; // holds glyphs only while the view is shown
  float m_textSize = kDefaultTextSize;
  double m_scale = 1;
  float m_viewportWidth = 0;
  float m_viewportHeight = 0;

  // Where the view is to stand and where it stands, in device pixels.
  double m_left = 0;
  double m_top = 0;
  double m_shownLeft = 0;
  double m_shownTop = 0;
  Timer m_patience; // runs while a scroll waits for its lines
  bool m_waitedEnough = false;
  Timer m_linesPatience; // of awaitsLines()
  bool m_linesWaited = false;
  RowRange m_asked;
  Reveal m_reveal = Reveal::None;
  std::uint64_t m_leftAfter = 0;      // motions and edits; where those lead is not shown
  std::optional<Reveal> m_nextReveal; // for the next answer to a motion; Near when unset
  std::optional<Stand> m_nextFrom;    // where to do that from
  std::optional<Stand> m_revealFrom;  // the same, once that answer is here

  std::uint64_t m_measured = 0; // the answer m_cells belongs to
  std::uint32_t m_cellsFirst = 0;
  std::uint32_t m_tab = luciole::editing::kTabCells;
  std::vector<std::string> m_cellTexts; // what m_cells was measured from
  std::vector<luciole::editing::RowCells> m_cells;
  std::uint32_t m_widest = 0; // cells of the widest row seen

  bool m_dirty = true;    // the meshes are not what is to be shown
  bool m_pointed = false; // the same, but only by what the pointer is over
  Signal<>::ScopedConnection m_paletteConn;
  Color m_lineColor;
  Color m_caretColor;

  std::string m_composing;
  std::size_t m_composingCursor = 0; // bytes into m_composing
  std::string m_composedText;        // the caret's row with m_composing in it
  luciole::editing::RowCells m_composedCells;
  std::vector<luciole::incant::Token> m_composedTokens;
  std::optional<std::size_t> m_composedRow;
  double m_composedShift = 0; // device pixels it is drawn further to the left
  TextInputService* m_textInput = nullptr;
  bool m_inputMethodEdit = false; // an input method's edit is being sent
  int m_inputMethodAnswers = 0;   // of an input method's edits, still to come
  std::uint64_t m_focusLosses = 0;

  Timer m_blinkTimer;
  std::uint32_t m_blinks = 0; // since the last key
  bool m_caretOn = false;

  // The name under the pointer while Ctrl is held, by its positions.
  struct Link {
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    bool operator==(const Link&) const = default;
  };
  std::optional<Link> m_link;
  std::optional<std::pair<float, float>> m_pointer;
  bool m_seeksLink = false;
  std::vector<std::uint64_t> m_spots; // by mark layer, from the first of those on; 0 for a free one
  bool m_seeksInside = false;         // a line, for the row in it that is to be at the top

  Granularity m_granularity = Granularity::None;
  luciole::EditorPicture m_picture; // what is drawn, while the view is shown
  Place m_pressed;                  // by the first of clicks that belong together
  luciole::EditorPicture::Frame m_pressedIn;
  struct Pivot {
    Place start;
    Place end;
  };
  std::optional<Pivot> m_pivot;     // what the press selected, which a drag extends
  bool m_pivotOwed = false;         // it comes with the next answer to a motion
  Place m_dragTo;                   // of a drag that waits for the engine
  std::pair<float, float> m_dragAt; // where the pointer dragged last
  EdgeScroll m_edge;
  std::optional<luciole::incant::Bracket> m_bracket;
  // The text and the caret it was asked for last.
  std::optional<std::pair<std::uint64_t, std::uint32_t>> m_bracketOf;
  bool m_seeksBracket = false; // an answer is on its way
  std::chrono::steady_clock::time_point m_lastPress;
  float m_lastPressX = 0;
  float m_lastPressY = 0;
  int m_clicks = 0;
  bool m_drags = false; // the button that is down selects when it is moved

  std::shared_ptr<int> m_alive = std::make_shared<int>(0); // answers that arrive later check it is still there
};
