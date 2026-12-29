#include "app/page/preview_diff_controller.h"

#include "app/page/preview_edit_keys.h"
#include "core/input/key_modifiers.h"
#include "core/log.h"
#include "i18n/i18n.h"
#include "ui/controls/diff_view.h"
#include "ui/workbench/column_preview_link.h"
#include "ui/workbench/column_preview_view.h"

#include <stdexcept>
#include <string_view>
#include <variant>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace luciole {
  namespace {
    constexpr Logger kLog("changes");

    // The listing knows of no change between the two; names are compared before the locations, which cost more.
    bool sameRevision(const DirectoryEntry& a, const DirectoryEntry& b) {
      return a.name == b.name
          && a.size == b.size
          && a.modifiedSeconds == b.modifiedSeconds
          && a.tags.etagSeconds == b.tags.etagSeconds
          && a.tags.etagNanoseconds == b.tags.etagNanoseconds
          && a.tags.inode == b.tags.inode
          && a.tags.device == b.tags.device
          && a.location() == b.location();
    }

    void append(std::string& note, std::string_view sentence) {
      if (!note.empty()) {
        note += ' ';
      }
      note += sentence;
    }
  } // namespace

  PreviewDiffController::PreviewDiffController(Hooks hooks) : m_hooks(std::move(hooks)) {
    if (!m_hooks.frameNeeded
        || !m_hooks.modifiers
        || m_hooks.clipboard == nullptr
        || !m_hooks.focused
        || !m_hooks.focus
        || !m_hooks.focusList
        || !m_hooks.layoutChosen) {
      throw std::invalid_argument("A view of changes needs every hook.");
    }
  }

  PreviewDiffController::~PreviewDiffController() { detach(); }

  void PreviewDiffController::attach(ColumnPreviewView& view, Slot slot) {
    detach();
    m_view = &view;
    m_slot = std::move(slot);
    view.onShowChanges = [this] { press(); };
    auto& row = view.changesRow();
    row.onClose = [this] { close(); };
    row.onLayoutChosen = [this](bool sideBySide) {
      setSideBySide(sideBySide);
      m_hooks.layoutChosen(sideBySide);
    };
    row.onStep = [this](bool forward) {
      if (m_open) {
        (void)(forward ? m_open->view->nextChange() : m_open->view->previousChange());
      }
    };
    row.onIgnoreBlanks = [this](bool ignore) {
      m_ignoreBlanks = ignore;
      if (m_open) {
        m_open->view->setIgnoreBlanks(ignore);
      }
      refresh();
    };
    refresh();
  }

  void PreviewDiffController::detach() {
    if (m_view == nullptr) {
      return;
    }
    offer(nullptr);
    letGo();
    m_view->onShowChanges = {};
    auto& row = m_view->changesRow();
    row.onClose = {};
    row.onLayoutChosen = {};
    row.onStep = {};
    row.onIgnoreBlanks = {};
    m_view->setChanges({});
    m_view = nullptr;
    m_slot = {};
  }

  void PreviewDiffController::setOn(bool on) {
    if (on == m_on) {
      return;
    }
    m_on = on;
    if (!on) {
      offer(nullptr);
      stopReading();
      close();
      m_refusal.reset();
    }
  }

  void PreviewDiffController::offer(const DirectoryEntry* entry) {
    if (entry != nullptr && (!m_on || entry->type != FileType::Regular || previewsLinkTarget(*entry))) {
      entry = nullptr;
    }
    if (entry == nullptr ? !m_offer : m_offer && sameRevision(m_offer->entry, *entry)) {
      return;
    }
    m_asking.cancel();
    // Other facts about the same file, as when a program writes it, leave the button as it is until git has answered
    // again. What a press of it started goes on meanwhile, also while the preview loads the text anew and offers none:
    // follow() ends it when the preview aims at another file.
    const bool same = entry != nullptr && m_offer && m_offer->entry.location() == entry->location();
    if (!m_open && entry != nullptr && !starts(entry->location())) {
      stopReading();
    }
    auto known = same ? std::move(m_offer->found) : std::nullopt;
    m_offer.reset();
    if (entry != nullptr) {
      if (m_refusal && m_refusal->first.location() != entry->location()) {
        m_refusal.reset(); // looked at again later, the file gets another try
      }
      m_offer = Offer{.entry = *entry, .found = std::move(known)};
      m_asking = CancelToken();
      startComparisonOffer(
          entry->location(), m_asking,
          [this, alive = std::weak_ptr<int>(m_alive), token = m_asking](ComparisonOffer found) {
            if (alive.expired() || token.cancelled() || !m_offer) {
              return;
            }
            m_offer->found = std::move(found);
            refresh();
            m_hooks.frameNeeded();
          }
      );
    }
    refresh();
  }

  bool PreviewDiffController::starts(const Location& file) const {
    return (m_reading && m_reading->entry.location() == file) || (m_opening && m_opening->entry.location() == file);
  }

  void PreviewDiffController::press() {
    if (m_offer && !m_open && !m_reading && !m_opening && state().available) {
      read(m_offer->entry, m_offer->found->program, std::nullopt);
    }
  }

  void
  PreviewDiffController::read(const DirectoryEntry& entry, const std::filesystem::path& program, KnownVersion known) {
    stopReading();
    m_reading = Reading{.entry = entry, .program = program, .token = {}};
    startComparedFileRead(
        entry.location(), std::move(known), m_reading->token,
        [this, alive = std::weak_ptr<int>(m_alive),
         token = m_reading->token](std::expected<ComparedFile, ComparisonRefusal> found) {
          if (!alive.expired() && !token.cancelled()) {
            answered(std::move(found));
          }
        }
    );
  }

  void PreviewDiffController::answered(std::expected<ComparedFile, ComparisonRefusal> file) {
    const auto reading = std::exchange(m_reading, std::nullopt).value();
    if (!file) {
      if (!m_open || !file.error().passing) {
        refused(std::move(file.error().sentence), reading.entry);
      }
      return;
    }
    if (!m_open || file->older) { // a press, or there is another commit
      take(reading.entry, reading.program, std::move(*file));
    } else {
      m_open->status = std::move(file->status);
      m_open->view->replaceNewer(std::move(file->newer));
      refresh();
      m_hooks.frameNeeded();
    }
  }

  void
  PreviewDiffController::take(const DirectoryEntry& entry, const std::filesystem::path& program, ComparedFile file) {
    auto engine = incant::Engine::shared(program);
    if (!engine) {
      kLog.warn("the text engine did not start: {}", engine.error());
      refused(i18n::tr("diff-view.refused.engine"), entry);
      return;
    }
    m_opening = std::make_unique<Comparison>(Comparison{
        .entry = entry,
        .program = program,
        .status = std::move(file.status),
        .renamedFrom = std::move(file.renamedFrom),
        .older = std::make_unique<incant::Document>(*engine),
        .newer = std::make_unique<incant::Document>(*engine),
    });
    // The documents drop their answers when they go, so an answer finds what it was asked for.
    const auto taken = [this](const incant::Reply& reply) {
      if (!std::holds_alternative<incant::Opened>(reply)) {
        const auto* failure = std::get_if<incant::Failure>(&reply);
        kLog.warn(
            "the text engine did not take {}: {}", m_opening->entry.name,
            failure != nullptr ? failure->message : "an answer of another kind"
        );
        refused(i18n::tr("diff-view.refused.engine"), m_opening->entry);
      } else if (++m_opening->taken == 2) {
        show();
      }
    };
    m_opening->older->send(incant::request::open(entry.name, std::move(*file.older)), taken);
    m_opening->newer->send(incant::request::open(entry.name, std::move(file.newer)), taken);
  }

  void PreviewDiffController::show() {
    const bool again = m_open != nullptr;
    const bool keyboard = !again || focused();
    const auto before = std::exchange(m_open, std::move(m_opening)); // its view goes first, when the new one comes
    if (!again) {
      m_shown = true;
      m_slot.release();
    }
    auto made = std::make_unique<DiffView>(*m_open->older, *m_open->newer, *m_hooks.clipboard);
    m_open->view = made.get();
    made->hooks = {
        .frameNeeded = m_hooks.frameNeeded,
        .modifiers = m_hooks.modifiers,
        .escape =
            [this] {
              m_ends = true;
              m_hooks.frameNeeded();
            },
        .compared =
            [this] {
              if (const auto& failure = m_open->view->failure(); !failure.empty()) {
                kLog.warn("the changes of {} are gone: {}", m_open->entry.name, failure);
                m_ends = true;
                m_endReason = i18n::tr("diff-view.refused.engine");
                m_hooks.frameNeeded();
              }
              refresh();
            },
        .changeInView = [this](std::optional<std::size_t>) { refresh(); },
    };
    made->setIgnoreBlanks(m_ignoreBlanks);
    made->setSideBySide(m_sideBySide);
    made->setShown(m_shown);
    m_narrow = false;
    m_ends = false;
    auto& area = made->inputArea();
    m_view->setContent(std::move(made));
    m_view->setKeepsKeyboard(true);
    if (keyboard) {
      m_hooks.focus(area);
    }
    refresh();
    m_hooks.frameNeeded();
  }

  void PreviewDiffController::refused(std::string sentence, DirectoryEntry entry) {
    m_refusal.emplace(!m_open && m_offer ? m_offer->entry : std::move(entry), std::move(sentence));
    m_opening.reset();
    close();
    refresh();
    m_hooks.frameNeeded();
  }

  void PreviewDiffController::stopReading() {
    if (m_reading) {
      m_reading->token.cancel();
      m_reading.reset();
    }
    m_opening.reset();
  }

  void PreviewDiffController::letGo() {
    stopReading();
    m_ends = false;
    m_endReason.clear();
    m_changedOnDisk = false;
    if (!m_open) {
      return;
    }
    const auto gone = std::move(m_open);
    if (m_view->content() == gone->view) {
      m_view->setContent(nullptr);
    }
    m_view->setKeepsKeyboard(false);
    refresh();
  }

  void PreviewDiffController::close() {
    if (!m_open) {
      return;
    }
    const bool keyboard = focused();
    letGo();
    m_slot.closed();
    if (keyboard) {
      m_hooks.focusList(); // its input area went with the view
    }
  }

  bool PreviewDiffController::follow(const std::optional<Location>& aimed, const DirectoryEntry* entry, bool shown) {
    if (!m_open) {
      if (!shown || !aimed || !starts(*aimed)) {
        stopReading();
      }
      return true;
    }
    if (aimed != m_open->entry.location()) {
      close();
      return true;
    }
    if (!shown && focused()) {
      m_hooks.focusList(); // keys pressed now must not go to what is out of sight
    }
    setShown(shown);
    if (entry != nullptr && !sameRevision(m_open->entry, *entry)) {
      m_open->entry = *entry;
      m_changedOnDisk = true;
    }
    if (m_changedOnDisk && m_shown) {
      m_changedOnDisk = false;
      read(m_open->entry, m_open->program, m_open->status.object);
    }
    return false;
  }

  void PreviewDiffController::setShown(bool shown) {
    if (shown == m_shown) {
      return;
    }
    m_shown = shown;
    if (m_open) {
      m_open->view->setShown(shown);
    }
  }

  void PreviewDiffController::update(float textSize) {
    if (std::exchange(m_ends, false)) {
      if (m_endReason.empty()) {
        close();
      } else {
        refused(std::exchange(m_endReason, {}), m_open->entry);
      }
    }
    if (!m_open || !m_shown) {
      return;
    }
    auto& view = *m_open->view;
    view.setTextSize(textSize);
    view.update();
    if (const bool narrow = m_sideBySide && !view.sideBySideFits(); narrow != m_narrow) {
      m_narrow = narrow;
      refresh();
    }
  }

  void PreviewDiffController::setSideBySide(bool sideBySide) {
    if (sideBySide == m_sideBySide) {
      return;
    }
    m_sideBySide = sideBySide;
    if (m_open) {
      m_open->view->setSideBySide(sideBySide);
    }
    refresh();
  }

  bool PreviewDiffController::focused() const { return m_open && m_hooks.focused(m_open->view->inputArea()); }

  bool PreviewDiffController::key(const InputArea::KeyData& key, bool typing) {
    if (!m_open || !m_shown) {
      return false;
    }
    constexpr std::uint32_t kCommandKeys = KeyMod::Ctrl | KeyMod::Alt | KeyMod::Super;
    const bool steps = key.sym == XKB_KEY_F7 && (key.modifiers & kCommandKeys) == 0 && !typing;
    return (steps || focused()) && !leavesEditedFile(key.sym, key.modifiers) && m_open->view->key(key);
  }

  std::string PreviewDiffController::note() const {
    std::string out;
    if (!m_open->renamedFrom.empty()) {
      append(out, i18n::tr("diff-view.note.renamed", "path", m_open->renamedFrom.string()));
    } else if (m_open->status.state == git::FileState::New) {
      append(out, i18n::tr("diff-view.note.new-file"));
    }
    if (const auto& summary = m_open->view->summary()) {
      if (summary->startMark == DiffStartMark::Added) {
        append(out, i18n::tr("diff-view.note.start-mark-added"));
      } else if (summary->startMark == DiffStartMark::Removed) {
        append(out, i18n::tr("diff-view.note.start-mark-removed"));
      } else if (summary->changes == 0) {
        append(out, i18n::tr(m_ignoreBlanks ? "diff-view.note.only-blanks" : "diff-view.note.no-changes"));
      }
      if (summary->changes >= incant::kMostChanges) {
        append(out, i18n::tr("diff-view.note.most-changes", "count", incant::kMostChanges));
      }
      if (summary->onlyLineBreaks) {
        append(out, i18n::tr("diff-view.note.only-line-breaks"));
      }
    }
    if (m_narrow) {
      append(out, i18n::tr("diff-view.note.too-narrow"));
    }
    return out;
  }

  ColumnPreviewChanges PreviewDiffController::state() const {
    ColumnPreviewChanges out{.sideBySide = m_sideBySide, .ignoresBlanks = m_ignoreBlanks};
    if (m_open && m_open->view != nullptr) {
      out.offered = out.open = out.available = true;
      if (const auto& summary = m_open->view->summary()) {
        out.changes = summary->changes;
        out.added = summary->added;
        out.removed = summary->removed;
        out.inView = m_open->view->changeInView();
      }
      out.note = note();
      return out;
    }
    if (!m_offer || !m_offer->found || m_offer->found->state == git::FileState::Outside) {
      return out;
    }
    out.offered = true;
    out.unchanged = m_offer->found->state == git::FileState::Unchanged;
    out.reason = m_offer->found->reason;
    if (out.reason.empty() && m_refusal && sameRevision(m_refusal->first, m_offer->entry)) {
      out.reason = m_refusal->second;
      out.note = m_refusal->second;
    }
    out.available = out.reason.empty();
    return out;
  }

  void PreviewDiffController::refresh() {
    if (m_view != nullptr) {
      m_view->setChanges(state());
    }
  }
} // namespace luciole
