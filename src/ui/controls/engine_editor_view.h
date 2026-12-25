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
// the engine gives, with any number of selections. Nothing wraps; long lines scroll sideways.
//
// Keys and presses become requests; what is drawn is always what the engine answered last. The view asks for the
// lines in view and kLinesBeside more on each side, and a scroll to lines it does not have waits for them for at most
// kPatience. Characters come from one texture that all these views share, and a frame is a few draw calls. A frame
// draws at most kDrawBudget of characters it has not drawn before, and the rest in the frames after it. A hidden view
// holds no texture and no mesh and runs no timer; an idle one runs only the caret's blink, while it has the
// keyboard and the caret is in view, for about ten seconds after the last key.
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

  // Both belong to the caller and outlive the view; the text is open. The view takes the text's onRows and onSaved.
  EngineEditorView(luciole::incant::EditedText& text, TextClipboard& clipboard);
  ~EngineEditorView() override;
  EngineEditorView(const EngineEditorView&) = delete;
  EngineEditorView& operator=(const EngineEditorView&) = delete;

  // Handles a pressed key the editor knows; true when it was consumed. Other keys, releases and chords with Alt or
  // Super are left to the caller, and so is every key while the view is hidden.
  bool key(const InputArea::KeyData& key);

  // Logical pixels of prose; code is a little smaller. Clamped to [kMinTextSize, kMaxTextSize].
  void setTextSize(float size);
  void setShown(bool shown);
  void update();
  // Puts the caret there and shows it in the middle, unless it is in view already.
  void goTo(std::uint32_t position);
  // The position of the caret that moved last; none while its line is not known.
  std::optional<std::uint32_t> caretPosition() const;
  // The last known line that starts at or before a position.
  std::optional<std::uint32_t> lineOf(std::uint32_t position) const {
    const auto row = rowHolding(position);
    return row ? std::optional(lineOfRow(*row)) : std::nullopt;
  }
  // Logical pixels, clamped to the content.
  void scrollTo(double x, double y);
  // The line at the top, and putting one there.
  std::uint32_t topLine() const { return lineUnder(m_top - margin()); }
  void scrollToLine(std::uint32_t line) { scrollToDevice(m_left, line > 0 ? textTop(line) + margin() : 0); }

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
  // The bracket at the caret, while it is shown.
  const std::optional<luciole::incant::Bracket>& bracket() const noexcept { return m_bracket; }
  // Lines a fold hides have no place in the view.
  bool lineHidden(std::uint32_t line) const { return m_lineRows.hidden(line); }

  // Folds the innermost part of the text around the caret that is open, or every part there is, and unfolds the one
  // that starts at the caret's line, or all.
  void fold();
  void unfold();
  void foldAll();
  void unfoldAll();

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
  enum class Reveal : std::uint8_t { None, Near, Center };
  enum class Granularity : std::uint8_t { None, Character, Word, Line };

  struct LineRange {
    std::uint32_t first = 0;
    std::uint32_t last = 0; // exclusive
  };
  struct Extras;     // engine_editor_extras.h
  struct Folds;      // engine_editor_folds.h
  struct Completion; // engine_editor_completion.h

  // engine_editor_view.cpp
  const luciole::incant::Rows& rows() const { return m_text.rows(); }
  void heard(Cause cause);
  // Brings everything that is drawn up to date, as far as it is known.
  void refresh();
  void ensureFont();
  void releaseGraphics();
  void measureRows();
  void reveal();
  void askForRows();
  void follow();
  int margin() const;
  int gutter() const;
  int cellWidth() const noexcept { return m_painter.cellWidth(); }
  int cellHeight() const noexcept { return m_painter.cellHeight(); }
  std::uint32_t digits() const;
  // Device pixels the content scrolls each way, in a viewport whose bars lie over the content's edges.
  std::pair<double, double> overflow() const;
  LineRange linesAt(double top) const;
  // Device pixels from the first line's top to that of a line, and the shown line at such a height.
  double textTop(std::uint32_t line) const;
  std::uint32_t lineUnder(double y) const;
  bool known(LineRange lines) const;
  // The index of a line in the rows that are known, or none. Those of rows() come first, and those below hidden lines
  // after them.
  std::optional<std::size_t> rowOf(std::uint32_t line) const;
  void scrollToDevice(double left, double top);
  // Changes what stands where, while the line at the top stays there.
  void rearrange(const std::function<void()>& change);
  // An edit may have moved lines, and where those with something under them or hidden after them are now is not known:
  // the picture stays, for kPatience at most.
  bool awaitsLines();
  void restartBlink();
  void stopBlink();
  void needFrame();
  void layoutBars(Renderer& renderer);
  void placeList();
  void act(luciole::incant::Request request, bool edits);
  // Runs `action` once the positions are the engine's, if the view is still there.
  void whenSettled(std::move_only_function<void()> action);

  // engine_editor_draw.cpp
  void readPalette();
  void buildMeshes();
  void buildText(LineRange lines);
  void buildGutter(LineRange lines);
  void addSelections(LineRange lines);
  void addComposingLine(double y);
  void addCarets();
  // A row as it is drawn: the engine's, or with the composing text put in at the caret.
  luciole::RowPainter::Row shownRow(std::size_t index) const;
  void compose();
  double lineTop(std::uint32_t line) const;

  // engine_editor_keys.cpp
  bool heldKey(const InputArea::KeyData& key);
  // Keeps the key, and those after it, until every motion is answered.
  void hold(const InputArea::KeyData& key);
  bool editKey(const InputArea::KeyData& key, bool ctrl, bool shift);
  bool moveKey(std::uint32_t sym, bool ctrl, bool shift);
  bool escape();
  void copy(bool cut);
  void copySelected() { copy(false); }
  void cutSelected() { copy(true); }
  void selectAll();
  void selectNext() { act(luciole::incant::request::occurrence(), false); }
  bool selectsNext() const { return m_text.offers(luciole::incant::request::kOccurrence); }
  void paste();

  // engine_editor_pointer.cpp
  void wirePointer();
  // The line at a height and the column at a width, both in logical pixels.
  std::uint32_t lineAt(float y) const;
  double columnAt(float x) const;
  // The position nearest to a point, or of the character under it; none while its line is not known.
  std::optional<std::uint32_t> positionAt(float x, float y, bool under) const;
  void press(float x, float y, std::uint32_t held, int clicks);
  void drag(float x, float y);
  bool wheel(const InputArea::PointerData& pointer);
  // Goes on scrolling while a drag is past the edge.
  void dragPast(float x, float y);

  // engine_editor_bracket.cpp
  // Asks for the bracket at the caret, unless it is known already.
  void seekBracket();
  void addBrackets(LineRange lines);

  // engine_editor_folds.cpp
  Folds& folds();
  bool foldsKnown() const; // for the text as it is now
  void withFolds(std::move_only_function<void()> action);
  void askFolds();
  void closeFolds(std::vector<luciole::incant::Fold> wanted, bool movesCarets);
  template <typename Which> void openFolds(Which which);
  void foldsMoved();
  void hideLines();
  // No selection starts or ends in hidden lines: one that comes there opens their fold, and one that was there when
  // they were hidden goes to the end of the line that stays.
  void leaveHidden();
  // A motion to a place that has to come into view.
  void moveShown(luciole::incant::Request request);
  void selectShown(luciole::incant::Selection selection) { moveShown(luciole::incant::request::select({selection})); }
  void foldsHeard(Cause cause);
  void toggleFold(std::uint32_t line);
  std::optional<std::uint32_t> foldSignAt(float x, float y) const;
  bool overSigns(float x) const;
  // Whether the press is one on a sign, or may be; `otherwise` runs when it turns out not to be.
  bool pressFold(float x, float y, std::move_only_function<void()> otherwise);
  void hoverFolds();
  void addFoldSigns(LineRange lines);
  void addHiddenSigns(LineRange lines);
  // The next line that is not hidden.
  std::uint32_t nextShown(std::uint32_t line) const;
  // By the index rowOf() gives.
  const luciole::incant::Row& rowAt(std::size_t index) const;
  const luciole::editing::RowCells& cellsAt(std::size_t index) const;
  // False for a row that came after the last frame.
  bool hasCells(std::size_t index) const { return index < m_cells.size() || index >= rows().rows.size(); }
  std::uint32_t lineOfRow(std::size_t index) const;
  // The known row nearest to a line, and the last one that starts at or before a position.
  std::size_t rowNear(std::uint32_t line) const;
  std::optional<std::size_t> rowHolding(std::uint32_t position) const;
  void dropFarRows();
  void askFarRows(std::vector<luciole::incant::request::LineRange> wanted);
  void askShownRows(LineRange lines);
  bool awaitsFarRows();
  template <typename Call> void eachMark(Call call) const;

  // engine_editor_places.cpp
  void followName(std::uint32_t position);
  // Goes to what was found, or has the application look elsewhere when this text does not declare the name.
  void followed(luciole::incant::Places places, std::uint32_t position);
  void choose(luciole::incant::Places places);
  // Lists what the text declares, with a field to filter it.
  void openOutline();
  void fillOutline(luciole::incant::Places places);
  // Asks for a line, or a line and a column.
  void openGoToLine();
  bool goesToLines() const { return hooks.focusWanted && m_text.offers(luciole::incant::request::kGo); }
  // Puts a list over the text. The number stands for it, for an answer that comes when another one may be open.
  std::uint32_t showList(std::unique_ptr<luciole::PlaceList> list);
  void closePlaces();

  // engine_editor_completion.cpp
  Completion& completion();
  bool completes() const;
  // Offers the names that may be meant at the caret.
  void completeName();
  // Asks for them; with nothing before the caret every name of the text is one, which only the user may ask for.
  void askNames(bool withoutPart);
  // Shows those of the known names that start with what is before the caret.
  void narrowNames();
  void takeName(std::size_t index);
  void dropNameList();
  void closeNames();
  bool completionKey(const InputArea::KeyData& key);
  // A request is about to be sent, and was.
  void completionSends(const luciole::incant::Request& request, bool edits);
  void completionSent();
  void completionHeard();
  void layoutNames(Renderer& renderer);

  // engine_editor_commands.cpp
  // The same as goTo(), as a jump the user may want to come back from.
  void jump(std::uint32_t position);
  void goBack();
  void followCaret();
  void findUses();
  // The uses of the name at the caret, when there is one and the text stays as it is until they are known.
  void askUses(std::move_only_function<void(luciole::incant::Places uses)> use);
  // engine_editor_rename.cpp
  bool renames() const;
  void renameName();
  void openMenu(float x, float y);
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
  void addMarks(LineRange lines);
  void addLineMarks(LineRange lines);
  // The first shown line a mark that starts there is on, as far as the lines are known.
  std::uint32_t lineHolding(std::uint32_t position) const;
  // Shows what the mark under the pointer says.
  void seekMark();
  void placeElements();
  // Leaves room for the elements between the lines.
  void makeRoom();
  void layoutElements(Renderer& renderer);

  // engine_editor_find.cpp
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
    std::uint32_t origin = 0;                               // where the caret was when the query was begun
    bool towardOrigin = false;                              // show the first match from there once they are known
    std::uint64_t wished = 0;                               // the text's revision when one of these two was asked for
    std::shared_ptr<int> alive = std::make_shared<int>(0);  // an answer checks it is still there
    Timer rest;
  };
  void openFind(bool replace);
  void find() { openFind(false); }
  void findAndReplace() { openFind(true); }
  void closeFind();
  // Logical pixels the bar takes under the text.
  float findHeight(Renderer& renderer);
  // Looks for the matches anew: a pattern once its field has rested, anything else at once.
  void seekMatches();
  void askMatches();
  void askPattern();
  void foundMatches(luciole::incant::Reply reply);
  void showMatch(std::size_t index);
  std::optional<std::size_t> matchSelected() const;
  void countMatches();
  void stepMatch(bool forward);
  void wishStep(bool forward);
  void replaceMatch(bool everywhere);
  // The text or the selection changed.
  void findHeard(Cause cause);
  void addMatches(LineRange lines);
  bool findKey(const InputArea::KeyData& key, bool ctrl, bool shift);

  // engine_editor_input_method.cpp
  void setComposing(std::string text, std::size_t cursor);
  void applyInputMethod(const TextInputEdit& edit);
  void notifyInputMethod();

  luciole::incant::EditedText& m_text;
  TextClipboard& m_clipboard;

  Box* m_background = nullptr;
  Node* m_layer = nullptr;
  GlyphBatchNode* m_textBatch = nullptr;
  GlyphBatchNode* m_caretBatch = nullptr;
  GlyphBatchNode* m_gutterBatch = nullptr;
  InputArea* m_area = nullptr;
  Scrollbar* m_verticalBar = nullptr;
  Scrollbar* m_horizontalBar = nullptr;
  luciole::PlaceList* m_places = nullptr;
  std::uint32_t m_listed = 0; // counts the lists
  std::vector<luciole::incant::Place> m_choices;
  std::unique_ptr<Find> m_find;             // while the bar is open
  std::unique_ptr<Extras> m_extras;         // from the first extension on
  std::unique_ptr<Folds> m_folds;           // from the first time they are asked for
  std::unique_ptr<Completion> m_completion; // from the first time names are
  luciole::editing::LineRows m_lineRows;
  bool m_escaping = false;      // Escape waits for the motions before it, and the keys after it wait as well
  std::uint32_t m_heldKeys = 0; // that wait for the motions before them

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
  LineRange m_asked;
  Reveal m_reveal = Reveal::None;
  std::optional<Reveal> m_nextReveal; // for the next answer to a motion; Near when unset

  std::uint64_t m_measured = 0; // the answer m_cells belongs to
  std::uint32_t m_cellsFirst = 0;
  std::vector<std::string> m_cellTexts; // what m_cells was measured from
  std::vector<luciole::editing::RowCells> m_cells;
  std::uint32_t m_widest = 0; // cells of the widest row seen

  bool m_dirty = true; // the meshes are not what is to be shown
  Signal<>::ScopedConnection m_paletteConn;
  Color m_lineColor;
  Color m_caretColor;

  std::string m_composing;
  std::size_t m_composingCursor = 0; // bytes into m_composing
  std::string m_composedText;        // the caret's row with m_composing in it
  luciole::editing::RowCells m_composedCells;
  std::vector<luciole::incant::Token> m_composedTokens;
  std::optional<std::size_t> m_composedRow;
  TextInputService* m_textInput = nullptr;
  bool m_inputMethodEdit = false; // an input method's edit is being sent
  int m_inputMethodAnswers = 0;   // of an input method's edits, still to come
  std::uint64_t m_focusLosses = 0;

  Timer m_blinkTimer;
  std::uint32_t m_blinks = 0; // since the last key
  bool m_caretOn = false;

  // The name under the pointer while Ctrl is held: bytes [first, last) of a line.
  struct Link {
    std::uint32_t line = 0;
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    bool operator==(const Link&) const = default;
  };
  std::optional<Link> m_link;
  std::optional<std::pair<float, float>> m_pointer;
  bool m_seeksLink = false;

  Granularity m_granularity = Granularity::None;
  std::optional<luciole::incant::Selection> m_pivot; // what the press selected, which a drag extends
  std::optional<std::pair<float, float>> m_dragTo;   // a drag that waits for the engine
  std::pair<float, float> m_dragAt;                  // where the pointer dragged last
  EdgeScroll m_edge;
  std::optional<luciole::incant::Bracket> m_bracket;
  // The text and the caret it was asked for last.
  std::optional<std::pair<std::uint64_t, std::uint32_t>> m_bracketOf;
  bool m_seeksBracket = false; // an answer is on its way
  std::chrono::steady_clock::time_point m_lastPress;
  float m_lastPressX = 0;
  float m_lastPressY = 0;
  int m_clicks = 0;

  std::shared_ptr<int> m_alive = std::make_shared<int>(0); // answers that arrive later check it is still there
};
