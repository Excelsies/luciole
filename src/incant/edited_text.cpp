#include "incant/edited_text.h"

#include <algorithm>
#include <iterator>
#include <utility>
#include <variant>

namespace luciole::incant {
  namespace {
    constexpr std::uint8_t kInsert = 5;
    constexpr std::uint8_t kErase = 7;
    constexpr std::uint8_t kUndo = 8;
    constexpr std::uint8_t kRedo = 9;
    constexpr std::uint8_t kType = 27;

    // Whether it edits the text where the selections are, and nowhere else.
    bool editsSelections(const Request& request) {
      return request.operation == kInsert || request.operation == kErase || request.operation == kType;
    }

    // Whether an edit puts in no line break, so that it moved lines only when their count is another one after it.
    bool addsNoLine(const Request& request) {
      return request.operation == kErase
          || (editsSelections(request) && !request.fields.contains('\n') && !request.fields.contains('\r'));
    }
  } // namespace

  void TouchedLines::add(const TouchedLines& next) {
    first = std::min(first, next.first);
    last = static_cast<std::uint32_t>(std::max<std::int64_t>(last, next.lastBefore()) + next.moved);
    moved += next.moved;
  }

  EditedText::EditedText(std::shared_ptr<Engine> engine) : m_document(std::move(engine)) {
    m_rows.selections.emplace_back();
    m_document.onRows = [this](Rows rows) {
      // Edits on the way make these positions old, and their own answers bring the colors as well.
      if (settled()) {
        take(std::move(rows), Cause::Look);
      } else {
        m_unasked = std::move(rows);
      }
    };
    m_document.onStopped = [this] { close(); };
  }

  void EditedText::open(
      std::string_view fileName, std::string content,
      std::move_only_function<void(std::optional<std::string> refusal)> done
  ) {
    m_fileName = fileName;
    m_document.engine().greet(); // first, so that an engine that fails on this file is told from a bad program
    m_document.send(request::open(fileName, std::move(content)), [this, done = std::move(done)](Reply reply) mutable {
      const auto* failure = std::get_if<Failure>(&reply);
      if (auto* opened = std::get_if<Opened>(&reply)) {
        m_opened = true;
        m_language = std::move(opened->language);
      }
      done(
          m_opened ? std::nullopt
                   : std::optional(failure != nullptr ? failure->message : std::string("an answer of another kind"))
      );
    });
  }

  void EditedText::look(std::uint32_t firstLine, std::uint32_t lineCount) {
    if (m_closed) {
      return;
    }
    m_first = firstLine;
    m_count = lineCount;
    sendLook(request::view(firstLine, lineCount));
  }

  void EditedText::look(request::LookFrom from, std::uint32_t which, std::uint32_t above, std::uint32_t count) {
    if (!m_closed) {
      sendLook(request::look(from, which, above, count));
    }
  }

  void EditedText::sendLook(Request request) {
    ++m_looks;
    m_document.send(std::move(request), [this](Reply reply) {
      --m_looks;
      if (auto* rows = std::get_if<Rows>(&reply)) {
        take(std::move(*rows), Cause::Look);
      } else {
        heed(reply);
      }
    });
  }

  void
  EditedText::layOut(const request::Layout& layout, std::uint32_t position, std::uint32_t above, std::uint32_t count) {
    if (m_closed) {
      return;
    }
    m_layout = layout.number;
    m_laidOut = false;
    ++m_unanswered;
    m_document.send(request::layOut(layout, position, above, count), [this, number = layout.number](Reply reply) {
      --m_unanswered;
      if (auto* rows = std::get_if<Rows>(&reply)) {
        take(std::move(*rows), Cause::Look);
        return;
      }
      const std::weak_ptr<int> alive = m_alive;
      heed(reply);
      if (!alive.expired() && !m_closed && m_layout == number) {
        loseLayout();
      }
    });
  }

  void EditedText::endLayout(std::uint32_t firstLine, std::uint32_t lineCount) {
    if (m_closed) {
      return;
    }
    m_layout = 0;
    m_laidOut = false;
    m_document.send(request::layOut({.number = 1, .hidden = {}, .listed = {}}, 0, 0, 0), nullptr);
    look(firstLine, lineCount);
  }

  void EditedText::loseLayout() {
    m_layout = 0;
    m_laidOut = false;
    if (onLayoutLost) {
      onLayoutLost();
    }
  }

  void EditedText::move(Request request) { send(std::move(request), Cause::Motion); }

  void EditedText::edit(Request request) {
    if (m_closed) {
      return;
    }
    ++m_revision;
    ++m_owedEdits;
    const std::weak_ptr<int> alive = m_alive;
    send(std::move(request), Cause::Edit);
    if (!alive.expired() && onModified) {
      onModified();
    }
  }

  void EditedText::send(Request request, Cause cause) {
    if (m_closed) {
      return;
    }
    ++m_owed;
    ++m_sent;
    const bool keepsLines = cause == Cause::Motion || addsNoLine(request);
    const bool atSelections = editsSelections(request);
    const bool erases = request.operation == kErase;
    const bool goesBack = request.operation == kUndo || request.operation == kRedo;
    const EditSent edit(request);
    m_document.send(std::move(request), [this, cause, keepsLines, atSelections, erases, goesBack, edit](Reply reply) {
      --m_owed;
      if (cause == Cause::Edit) {
        --m_owedEdits;
      }
      const std::weak_ptr<int> alive = m_alive;
      if (auto* rows = std::get_if<Rows>(&reply)) {
        if (cause != Cause::Motion) {
          ++m_answeredEdits;
          const bool atOnePlace = goesBack ? !m_editedApart : atSelections && m_rows.selections.size() == 1;
          m_editedApart = m_editedApart || !atOnePlace;
          m_touched = atSelections ? touchedAtSelections(rows->lineCount, erases) : std::nullopt;
          if (!keepsLines || rows->lineCount != m_rows.lineCount) {
            m_lineMoves += atOnePlace ? 1 : 2;
          }
          if (onMoved) {
            const bool indents = edit.indents && std::ranges::all_of(m_rows.selections, &Selection::empty);
            onMoved(movedBy(m_rows, *rows, edit, indents ? touchedAtSelections(rows->lineCount, false) : m_touched));
          }
        }
        take(std::move(*rows), cause);
      } else if (m_document.stopped()) {
        m_rows.modified = m_rows.modified || cause == Cause::Edit; // the edit is lost, which is a difference as well
      } else if (const auto* failure = std::get_if<Failure>(&reply)) {
        // The copy may miss what a failed edit was to do, so it is no longer what the file holds.
        const bool failed = failure->reason == FailureReason::Document;
        m_rows.modified = m_rows.modified || (failed && cause == Cause::Edit);
        heed(reply);
        if (failure->reason == FailureReason::Refused && onRefused) {
          onRefused(failure->message);
        }
      }
      if (cause == Cause::Edit && !alive.expired() && onModified) {
        onModified();
      }
      if (!alive.expired() && settled() && !m_closed && m_unasked) {
        take(std::move(*m_unasked), Cause::Look); // what was owed changed nothing
      }
      if (!alive.expired()) {
        settle();
      }
    });
  }

  std::optional<TouchedLines> EditedText::touchedAtSelections(std::uint32_t lineCount, bool erases) const {
    std::uint32_t first = UINT32_MAX;
    std::uint32_t last = 0;
    for (const auto& selection : m_rows.selections) {
      for (const auto position : {selection.anchor, selection.head}) {
        const bool caret = m_rows.selections.size() == 1 && position == selection.head;
        const auto line = caret ? std::optional(m_rows.caretLine) : lineHolding(position);
        if (!line) {
          return std::nullopt;
        }
        first = std::min(first, *line);
        last = std::max(last, *line);
      }
    }
    const auto moved = static_cast<std::int64_t>(lineCount) - m_rows.lineCount;
    const auto beside = 1 + (erases ? std::max<std::int64_t>(0, -moved) : 0);
    const auto before = std::min<std::int64_t>(last + beside, m_rows.lineCount - 1);
    const TouchedLines touched{
        .first = static_cast<std::uint32_t>(std::max<std::int64_t>(0, first - beside)),
        .last = static_cast<std::uint32_t>(std::max<std::int64_t>(0, before + moved)),
        .moved = moved,
    };
    return first <= last && touched.first <= touched.last && before + moved >= 0 ? std::optional(touched)
                                                                                 : std::nullopt;
  }

  std::optional<std::uint32_t> EditedText::lineHolding(std::uint32_t position) const {
    const auto after = std::ranges::upper_bound(m_rows.rows, position, {}, &Row::position);
    if (after == m_rows.rows.begin()) {
      return std::nullopt;
    }
    const auto& row = *std::prev(after);
    if (after == m_rows.rows.end() && position > row.position + row.text.size()) {
      return std::nullopt; // below the rows, or in what was cut off
    }
    if (after != m_rows.rows.end() && after->line > row.line + 1 && position > row.position + row.text.size()) {
      return std::nullopt; // in lines a layout hides
    }
    return row.line;
  }

  void EditedText::take(Rows rows, Cause cause) {
    m_rows = std::move(rows);
    m_unasked.reset();
    ++m_heard;
    const bool lost = m_laidOut && m_rows.layout == 0; // an engine with a limit ends it for a large text
    m_laidOut = m_layout != 0 && m_rows.layout == m_layout;
    const std::weak_ptr<int> alive = m_alive;
    if (onRows) {
      onRows(cause);
    }
    if (lost && !alive.expired()) {
      loseLayout();
    }
    if (!alive.expired()) {
      for (auto& action : std::exchange(m_uponRows, {})) {
        whenSettled(std::move(action));
        if (alive.expired()) {
          return;
        }
      }
    }
  }

  void EditedText::heed(const Reply& reply) {
    const auto* const failure = std::get_if<Failure>(&reply);
    if (failure != nullptr && failure->reason == FailureReason::Document) {
      close();
    }
  }

  void EditedText::ask(Request request, Engine::Handler handler) {
    m_document.send(std::move(request), [this, handler = std::move(handler)](Reply reply) mutable {
      const std::weak_ptr<int> alive = m_alive;
      heed(reply);
      if (!alive.expired()) {
        handler(std::move(reply));
      }
    });
  }

  void EditedText::mark(std::uint32_t layer, const std::vector<Mark>& marks) {
    ask(request::mark(layer, marks), [this](Reply reply) {
      if (auto* rows = std::get_if<Rows>(&reply); rows != nullptr && settled()) {
        take(std::move(*rows), Cause::Look); // else the answer to what is on its way brings them
      }
    });
  }

  void EditedText::whenSettled(std::move_only_function<void()> action) {
    if (settled()) {
      action();
      return;
    }
    m_afterwards.push_back(std::move(action));
  }

  void EditedText::whenRows(std::move_only_function<void()> action) {
    if (m_heard > 0) {
      whenSettled(std::move(action));
      return;
    }
    m_uponRows.push_back(std::move(action));
  }

  void EditedText::settle() {
    if (!settled() || m_afterwards.empty()) {
      return;
    }
    const std::weak_ptr<int> alive = m_alive;
    auto actions = std::exchange(m_afterwards, {});
    // An action that sends an edit makes the ones after it wait again.
    for (auto at = actions.begin(); at != actions.end(); ++at) {
      if (!settled()) {
        m_afterwards.insert(m_afterwards.begin(), std::make_move_iterator(at), std::make_move_iterator(actions.end()));
        return;
      }
      (*at)();
      if (alive.expired()) {
        return;
      }
    }
  }

  void EditedText::content(ContentHandler handler) { fetch(true, std::move(handler)); }

  void EditedText::scan(std::string name, Engine::Handler handler) {
    copy([this, name = std::move(name), handler = std::move(handler)](auto content) mutable {
      if (content) {
        ask(request::scan(name, m_fileName, std::move(*content)), std::move(handler));
      } else {
        handler(Failure{.message = m_document.engine().reason(), .reason = FailureReason::Stopped});
      }
    });
  }

  void EditedText::copy(ContentHandler handler) { fetch(false, std::move(handler)); }

  void EditedText::fetch(bool forFile, ContentHandler handler) {
    m_document.send(
        forFile ? request::save() : request::rescue(),
        [this, forFile, handler = std::move(handler)](Reply reply) mutable {
          if (auto* content = std::get_if<Content>(&reply)) {
            if (forFile) {
              m_save = content->save;
            }
            handler(std::move(content->bytes));
          } else {
            const std::weak_ptr<int> alive = m_alive;
            heed(reply);
            if (alive.expired()) {
              return;
            }
            handler(std::unexpected(m_document.stopped() ? ContentError::Lost : ContentError::Refused));
          }
        }
    );
  }

  void EditedText::reload(std::string content) {
    if (m_closed || modified()) {
      return;
    }
    ++m_revision;
    send(request::reload(std::move(content)), Cause::Look);
  }

  void EditedText::saved(std::uint64_t revision) {
    m_rows.modified = m_revision != revision;
    if (!m_closed && m_save) {
      m_document.send(request::saved(*m_save), nullptr);
      // An undo may have led back to the saved text, which only the engine knows.
      const auto count = static_cast<std::uint32_t>(m_rows.rows.size());
      auto same = m_rows.layout == 0 ? request::view(m_first, m_count)
                                     : request::look(request::LookFrom::Row, m_rows.firstRow, 0, count);
      m_document.send(std::move(same), [this](Reply reply) {
        const std::weak_ptr<int> alive = m_alive;
        if (auto* rows = std::get_if<Rows>(&reply)) {
          take(std::move(*rows), Cause::Look);
        }
        if (!alive.expired() && onModified) {
          onModified();
        }
      });
    }
    if (onSaved) {
      onSaved();
    }
  }

  void EditedText::close() {
    if (std::exchange(m_closed, true)) {
      return;
    }
    m_afterwards.clear();
    m_uponRows.clear();
    if (m_opened && onClosed) {
      onClosed();
    }
  }
} // namespace luciole::incant
