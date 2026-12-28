#include "app/page/workbench_preview.h"

#include "app/page/preview_diff_controller.h"
#include "app/page/preview_edit_controller.h"
#include "config/settings.h"
#include "fs/location_within.h"
#include "ui/style.h"
#include "ui/workbench/column_preview_link.h"
#include "ui/workbench/column_preview_view.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/pane_shell.h"
#include "ui/workbench/workbench_preferences.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <wayland-client-protocol.h>

namespace luciole {
  namespace {
    // What a local listing shows of a file just saved: its size, identity and time.
    ColumnPreviewFileStamp savedStamp(const UserFileIdentity& identity) {
      return {
          .size = identity.size,
          .modified = identity.modifiedSeconds >= 0
              ? std::optional(static_cast<std::uint64_t>(identity.modifiedSeconds))
              : std::nullopt,
          .inode = identity.inode,
          .modifiedNanoseconds = static_cast<std::uint32_t>(identity.modifiedNanoseconds),
          .device = identity.device,
      };
    }

    constexpr int kSmallestPoster = 64;
    constexpr int kLargestPoster = 4096;

    // The same file with the same facts; names are compared before the locations, which cost more.
    bool sameFile(const DirectoryEntry& a, const DirectoryEntry& b) {
      return a.name == b.name
          && a.type == b.type
          && a.size == b.size
          && a.modifiedSeconds == b.modifiedSeconds
          && a.contentType == b.contentType
          && a.location() == b.location();
    }
  } // namespace

  bool restedTarget(const WorkbenchState& state) {
    return state.targetSource() == WorkbenchTargetSource::Pointer || state.pinned(0) || state.pinned(1);
  }

  int posterPixels(const LayoutRect& slot, float scale) {
    const float side = std::max(slot.width, slot.height) * scale;
    if (!std::isfinite(side)) {
      return kSmallestPoster;
    }
    return static_cast<int>(std::clamp(std::ceil(side), float{kSmallestPoster}, float{kLargestPoster}));
  }

  WorkbenchPreview::WorkbenchPreview(
      ColumnPreviewView& view, WorkbenchPreviewWorkers workers, bool playback, Hooks hooks
  )
      : m_view(view), m_workers(workers), m_playback(playback), m_hooks(std::move(hooks)),
        m_listTextSize(Style::fontSizeBody), m_previewSize(kDefaultPreviewSize) {
    if (!m_hooks.clock) {
      m_hooks.clock = Clock::now;
    }
    m_view.onPreviewSizeChosen = [this](int percent) {
      setPreviewSize(percent);
      if (m_hooks.previewSizeChosen) {
        m_hooks.previewSizeChosen(m_previewSize);
      }
    };
    m_view.onOpen = [this] {
      if (m_target && m_hooks.open) {
        m_hooks.open(m_target->previewed.entry);
      }
    };
    m_view.clear();
    applyTextSize();
    applySizeControls();
  }

  WorkbenchPreview::~WorkbenchPreview() {
    if (m_editor != nullptr) {
      m_editor->detach();
    }
    if (m_changes != nullptr) {
      m_changes->detach();
    }
    drop();
    m_view.onOpen = {};
    m_view.onPreviewSizeChosen = {};
    m_view.clear();
  }

  void WorkbenchPreview::place(
      WorkbenchSession& session, const DirectoryModel& list, std::optional<LayoutRect> slot, float scale
  ) {
    auto& column = session.columnPreview();
    auto& state = session.state();
    if (std::exchange(m_uncovers, false)) {
      auto& shell = session.view().shell();
      shell.setState(workbench::withExpanded(shell.state(), false));
    }
    const bool moved = column.update(session.lookahead(), list, slot);
    const auto& placement = column.placement();
    const auto& preview = session.lookahead().preview();
    std::optional<WorkbenchPreviewTarget> target;
    if (placement) {
      target = WorkbenchPreviewTarget{
          .previewed = placement->previewed,
          .slot = preview ? preview->slot : 0,
          .rested = restedTarget(state),
          .posterPixels = posterPixels(placement->bounds, scale),
      };
    } else if (!slot && m_target && preview && preview->file == m_target->previewed.entry.location()) {
      target = m_target; // the slot is hidden: the file stays, its content goes
    }
    const auto aimed = preview ? std::optional(preview->file) : std::nullopt;
    const auto* listed = placement ? &placement->previewed.entry : nullptr;
    const bool edits = m_editor != nullptr && !m_editor->follow(aimed, listed, slot.has_value(), state.expanded());
    const bool compares = m_changes != nullptr && !m_changes->follow(aimed, listed, slot.has_value());
    state.setFrozen((m_editor != nullptr && m_editor->gate().editing()) || compares);
    state.holdCursor(m_editor != nullptr && m_editor->holdsCursor());
    if (edits) {
      // The editor holds the slot. A slot that was parked while its file's folder was away names the file again.
      if (!m_target && target && m_editor->file() == target->previewed.entry.location()) {
        m_target = target;
        m_view.setFile(target->previewed.entry.displayName(), target->previewed.typeLabel);
        m_view.setFacts(columnPreviewFactsText(m_shownFacts = facts(), m_timeFormat));
      }
      followListedFacts(placement);
    }
    if (edits || compares) {
      return;
    }
    follow(target, placement.has_value());
    const bool overlay = placement && overlaid();
    const float top = overlay ? std::min(m_view.headerHeight(), placement->bounds.height) : 0;
    const float textSize = headerTextSize();
    const float zoom = static_cast<float>(m_previewSize) / 100;
    if (overlay != m_overlay
        || (overlay && (moved || top != m_overlayTop || textSize != m_overlayTextSize || zoom != m_overlayScale))) {
      m_overlay = overlay;
      m_overlayTop = top;
      m_overlayTextSize = textSize;
      m_overlayScale = zoom;
      if (m_hooks.overlay) {
        auto below = overlay ? placement : std::nullopt; // the slot's header with its size controls stays in sight
        if (below && m_cardEntry) {
          below->previewed.entry = *m_cardEntry; // a link shows its target's card
        }
        if (below) {
          below->bounds.y += top;
          below->bounds.height -= top;
        }
        m_hooks.overlay(below, textSize, zoom);
      }
    }
  }

  void WorkbenchPreview::follow(const std::optional<WorkbenchPreviewTarget>& target, bool shown) {
    if (!target) {
      if (m_target) {
        forget();
      }
      m_shown = shown;
      return;
    }
    if (m_target && sameFile(m_target->previewed.entry, target->previewed.entry)) {
      m_target->posterPixels = target->posterPixels;
      if (target->slot != m_target->slot) {
        m_target->slot = target->slot;
        applyTextSize();
      }
      if (shown != m_shown) {
        m_shown = shown;
        if (!shown) {
          drop(); // a hidden slot holds nothing; the file loads again once it shows
          needFrame();
        } else if (m_kind != ColumnPreviewKind::Still && !m_still) {
          schedule(true);
        }
      }
      return;
    }
    drop();
    m_target = target;
    m_shown = shown;
    m_still = false;
    m_cardEntry.reset();
    const auto& entry = target->previewed.entry;
    const bool link = previewsLinkTarget(entry);
    m_kind = link ? ColumnPreviewKind::Link
                  : columnPreviewKind(
                        entry.location(), entry.contentType.value_or(""), entry.type == FileType::Regular, m_playback,
                        m_openAsArchive
                    );
    m_fallback = link ? ColumnPreviewKind::Still
                      : columnPreviewKindWithoutNotice(
                            entry.location(), entry.contentType.value_or(""), entry.type == FileType::Regular,
                            m_playback, m_openAsArchive
                        );
    m_view.setFile(entry.displayName(), target->previewed.typeLabel);
    m_shownFacts = facts();
    m_view.setFacts(columnPreviewFactsText(m_shownFacts, m_timeFormat));
    m_view.showMessage({});
    applyTextSize();
    applySizeControls();
    if (*m_kind != ColumnPreviewKind::Still && shown) {
      schedule(target->rested);
    }
    needFrame();
  }

  void WorkbenchPreview::setEditor(PreviewEditController& editor) {
    m_editor = &editor;
    const auto release = [this] {
      if (m_changes != nullptr) {
        m_changes->letGo(); // a view of changes on its way would take the slot
      }
      drop();
    };
    editor.attach(
        m_view, {.release = release, .closed = [this] { forget(); }, .uncover = [this] { m_uncovers = true; }}
    );
  }

  void WorkbenchPreview::setChanges(PreviewDiffController& changes) {
    m_changes = &changes;
    changes.attach(m_view, {.release = [this] { drop(); }, .closed = [this] { forget(); }});
  }

  void WorkbenchPreview::followListedFacts(const std::optional<ColumnPreview::Placement>& placement) {
    if (!m_target) {
      return;
    }
    auto facts = m_shownFacts;
    if (placement) {
      const auto& entry = placement->previewed.entry;
      // The facts first: comparing locations costs more, and they match on most frames.
      if ((entry.size != facts.bytes || entry.modifiedSeconds != facts.modified)
          && entry.name == m_target->previewed.entry.name
          && entry.location() == m_target->previewed.entry.location()) {
        m_target->previewed.entry = entry;
        facts.bytes = entry.size;
        facts.modified = entry.modifiedSeconds;
      }
    }
    // The lines or cells of the file, not of the text being edited.
    if (const auto shape = m_editor->shapeOf(m_target->previewed.entry.location())) {
      facts.lines = shape->lines;
      facts.cells = shape->cells;
    }
    if (facts != m_shownFacts) {
      m_shownFacts = std::move(facts);
      m_view.setFacts(columnPreviewFactsText(m_shownFacts, m_timeFormat));
    }
  }

  void WorkbenchPreview::hide() {
    m_shown = false;
    drop();
    if (m_editor != nullptr) {
      m_editor->setShown(false);
    }
    if (m_changes != nullptr) {
      m_changes->setShown(false);
    }
  }

  void WorkbenchPreview::update() {
    const bool offered = m_load && m_shown && m_target && (m_load->showsText() || m_load->showsTable());
    if (m_changes != nullptr) {
      m_changes->offer(offered ? &m_target->previewed.entry : nullptr);
      m_changes->update(contentTextSize());
    }
    if (m_editor != nullptr) {
      // The encoding first: the offer reads the file as the encoding set.
      m_editor->setShownEncoding(offered ? std::string_view(m_load->facts().charset) : std::string_view());
      m_editor->offer(offered ? &m_target->previewed.entry : nullptr);
      if (const auto kept = m_editor->takeSavedEncoding()) {
        m_charsets.choose(kept->file.uri(), savedStamp(kept->identity), kept->charset);
      }
      m_editor->update(contentTextSize());
    }
    if (m_due && m_shown && m_hooks.clock() >= *m_due) {
      start();
    }
    if (!m_load) {
      return;
    }
    m_load->update();
    if (m_load->status() == ColumnPreviewStatus::Still) {
      m_still = true;
      m_cardEntry = m_load->stillEntry();
      drop();
      // The load gone, the facts are the entry's own, or a link's target's: set now, as no update follows with a load.
      m_shownFacts = facts();
      m_view.setFacts(columnPreviewFactsText(m_shownFacts, m_timeFormat));
      applySizeControls();
      needFrame();
      return;
    }
    if (const auto now = facts(); now != m_shownFacts) {
      m_shownFacts = now;
      m_view.setFacts(columnPreviewFactsText(now, m_timeFormat));
    }
  }

  void WorkbenchPreview::setTimeFormat(TimeFormat timeFormat) {
    if (timeFormat != m_timeFormat) {
      m_timeFormat = timeFormat;
      m_view.setFacts(columnPreviewFactsText(m_shownFacts, m_timeFormat));
    }
  }

  void WorkbenchPreview::setListTextSize(float size) {
    m_listTextSize = size;
    applyTextSize();
  }

  void WorkbenchPreview::setPreviewSize(int percent) {
    const int size = steppedPreviewSize(percent, 0);
    if (size == m_previewSize) {
      return;
    }
    m_previewSize = size;
    m_view.setPreviewSize(size);
    if (m_load) {
      m_load->setSize(headerTextSize(), static_cast<float>(size) / 100);
    }
    needFrame();
  }

  void WorkbenchPreview::setAudioVisual(const AudioVisualChoice& choice) {
    if (choice == m_audioVisual) {
      return;
    }
    m_audioVisual = choice;
    if (m_load) {
      m_load->setAudioVisual(choice);
    }
  }

  void WorkbenchPreview::setMediaLoop(bool loop) {
    if (loop == m_mediaLoop) {
      return;
    }
    m_mediaLoop = loop;
    if (m_load) {
      m_load->setMediaLoop(loop);
    }
  }

  bool WorkbenchPreview::wheelSize(
      float x, float y, std::uint32_t axis, std::int32_t value120, std::int32_t discrete, double value
  ) {
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) {
      return false;
    }
    const double notches = value120 != 0 ? value120 / 120.0
        : discrete != 0                  ? static_cast<double>(discrete)
                                         : value / 15.0;
    return m_view.wheelSize(x, y, notches);
  }

  float WorkbenchPreview::contentTextSize() const { return headerTextSize() * static_cast<float>(m_previewSize) / 100; }

  bool WorkbenchPreview::overlaid() const { return m_kind && (*m_kind == ColumnPreviewKind::Still || m_still); }

  namespace {
    ColumnPreviewFileStamp stampOf(const DirectoryEntry& entry) {
      return {
          .size = entry.size,
          .modified = entry.modifiedSeconds,
          .inode = entry.tags.identity ? std::optional(entry.tags.inode) : std::nullopt,
          .modifiedNanoseconds = entry.tags.etag ? std::optional(entry.tags.etagNanoseconds) : std::nullopt,
          .device = entry.tags.identity ? std::optional(entry.tags.device) : std::nullopt,
      };
    }
  } // namespace

  void WorkbenchPreview::start() {
    m_due.reset();
    m_dwellTimer.stop();
    if (!m_target || !m_kind) {
      return;
    }
    m_load = startColumnPreviewLoad(
        m_view,
        {.entry = m_target->previewed.entry,
         .kind = *m_kind,
         .fallback = m_fallback,
         .playback = m_playback,
         .openAsArchive = m_openAsArchive,
         .textSize = headerTextSize(),
         .scale = static_cast<float>(m_previewSize) / 100,
         .posterPixels = m_target->posterPixels,
         .audioVisual = m_audioVisual,
         .audioVisualChosen =
             [this](const AudioVisualChoice& choice) {
               m_audioVisual = choice;
               if (m_hooks.audioVisualChosen) {
                 m_hooks.audioVisualChosen(choice);
               }
             },
         .mediaLoop = m_mediaLoop,
         .mediaLoopChosen =
             [this](bool on) {
               m_mediaLoop = on;
               if (m_hooks.mediaLoopChosen) {
                 m_hooks.mediaLoopChosen(on);
               }
             },
         .modifiers = m_hooks.modifiers,
         .charset =
             std::string(m_charsets.of(m_target->previewed.entry.location().uri(), stampOf(m_target->previewed.entry))),
         .charsetChosen = [this, file = m_target->previewed.entry.location().uri(),
                           stamp = stampOf(m_target->previewed.entry)](
                              const std::string& charset
                          ) { m_charsets.choose(file, stamp, charset); }},
        m_workers, [this] { needFrame(); }
    );
    ++m_loadsStarted;
  }

  void WorkbenchPreview::releaseLocation(const Location& root) {
    if (reading(root)) {
      forget();
    }
  }

  bool WorkbenchPreview::reading(const Location& root) const {
    return m_target && locationWithin(m_target->previewed.entry.location(), root);
  }

  void WorkbenchPreview::drop() {
    m_due.reset();
    m_dwellTimer.stop();
    m_load.reset();
    if (m_editor != nullptr) {
      m_editor->offer(nullptr); // the edit bar goes with the text it was offered for
    }
    if (m_changes != nullptr) {
      m_changes->offer(nullptr);
    }
  }

  void WorkbenchPreview::forget() {
    if (m_changes != nullptr) {
      m_changes->letGo(); // what the view shows goes below
    }
    drop();
    m_target.reset();
    m_kind.reset();
    m_still = false;
    m_cardEntry.reset();
    m_shownFacts = {};
    m_view.clear();
    needFrame();
  }

  void WorkbenchPreview::schedule(bool now) {
    const auto at = m_hooks.clock();
    m_due = now ? at : at + kDwell;
    if (!now) {
      m_dwellTimer.start(kDwell, [this] { needFrame(); });
    }
    needFrame();
  }

  float WorkbenchPreview::headerTextSize() const {
    return quietTextSize(m_listTextSize, m_target ? m_target->slot : 0);
  }

  void WorkbenchPreview::applyTextSize() {
    const auto size = headerTextSize();
    m_view.setTextSize(size);
    if (m_load) {
      m_load->setSize(size, static_cast<float>(m_previewSize) / 100);
    }
  }

  void WorkbenchPreview::applySizeControls() {
    m_view.setPreviewSize(m_previewSize);
    m_view.setSizeAvailable(m_target && m_kind);
  }

  ColumnPreviewFacts WorkbenchPreview::facts() const {
    ColumnPreviewFacts out = m_load ? m_load->facts() : ColumnPreviewFacts{};
    // A link's load gives its target's size and date; the link's own are the length of its text, shown with its card.
    if (m_target && (m_kind != ColumnPreviewKind::Link || m_still)) {
      const auto& source = m_cardEntry ? *m_cardEntry : m_target->previewed.entry;
      out.bytes = source.size;
      out.modified = source.modifiedSeconds;
    }
    return out;
  }

  void WorkbenchPreview::needFrame() const {
    if (m_hooks.frameNeeded) {
      m_hooks.frameNeeded();
    }
  }
} // namespace luciole
