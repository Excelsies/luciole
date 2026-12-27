#pragma once

#include "app/page/preview_diff_read.h"
#include "browser/directory_model.h"
#include "fs/cancel_token.h"
#include "fs/location.h"
#include "incant/engine.h"
#include "render/scene/input_area.h"
#include "ui/workbench/column_preview_changes.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

class DiffView;
class TextClipboard;

namespace luciole {
  class ColumnPreviewView;

  // A column preview's view of what changed in a file since the last commit.
  //
  // For each text file the preview shows it asks, on a worker, whether the file is in a git repository and differs from
  // the last commit, and the preview's button says so. Pressed, it has both texts read on a worker, hands them to the
  // text engine and puts a DiffView in the slot in place of the text. While that is open it follows the file: a change
  // on disk is read and compared again, and what is read stays where it is. Another target of the preview closes it,
  // which closes both documents, and the engine ends unless an editor uses it.
  //
  // It does not depend on the setting that chooses the text editor. Main thread only.
  class PreviewDiffController {
  public:
    // All are required.
    struct Hooks {
      std::function<void()> frameNeeded;
      std::function<std::uint32_t()> modifiers; // KeyMod bits held now
      TextClipboard* clipboard = nullptr;
      // Whether `area` has the keyboard, and giving it the keyboard.
      std::function<bool(const InputArea& area)> focused;
      std::function<void(InputArea& area)> focus;
      // Giving the keyboard to the file list, when the view that had it closes or goes out of sight.
      std::function<void()> focusList;
      // The user chose one of the two layouts, already applied here; the owner saves it.
      std::function<void(bool sideBySide)> layoutChosen;
    };

    // What the column preview does for the view of changes.
    struct Slot {
      std::function<void()> release; // let its content go: the view takes its place
      std::function<void()> closed;  // the view closed: show the latest target, freshly loaded
    };

    // Throws std::invalid_argument when a hook is empty.
    explicit PreviewDiffController(Hooks hooks);
    ~PreviewDiffController();
    PreviewDiffController(const PreviewDiffController&) = delete;
    PreviewDiffController& operator=(const PreviewDiffController&) = delete;
    PreviewDiffController(PreviewDiffController&&) = delete;
    PreviewDiffController& operator=(PreviewDiffController&&) = delete;

    // `view` shows the controls and, while it is open, the view of changes; it stays until detach().
    void attach(ColumnPreviewView& view, Slot slot);
    void detach();

    // Off, no file is examined or read and no program runs; a view of changes that is open closes.
    void setOn(bool on);
    // The text file the slot shows now, or none. The same file with the same facts as in the call before costs nothing.
    void offer(const DirectoryEntry* entry);
    // After layout: `aimed` is what the preview aims at, `entry` its facts while the listing has it, `shown` whether
    // the slot is in sight. True when the slot is free for the preview's own content.
    bool follow(const std::optional<Location>& aimed, const DirectoryEntry* entry, bool shown);
    void setShown(bool shown);
    // Once per frame, before layout.
    void update(float textSize);
    void setSideBySide(bool sideBySide);
    // The slot lets go of all it shows: the view and its documents go, and the slot is not told.
    void letGo();
    void close();

    bool isOpen() const noexcept { return m_open != nullptr; }
    // The view has the keyboard.
    bool focused() const;
    // Handles a pressed key: every key the view knows while it has the keyboard, and those that go from change to
    // change also without it, unless `typing` says that a text field has it.
    bool key(const InputArea::KeyData& key, bool typing);
    DiffView* view() const noexcept { return m_open ? m_open->view : nullptr; }

  private:
    struct Offer {
      DirectoryEntry entry;
      std::optional<ComparisonOffer> found; // none while git is asked
    };
    // One file with both of its texts in the engine.
    struct Comparison {
      DirectoryEntry entry; // the facts of the file as the listing has them
      std::filesystem::path program;
      git::FileStatus status;
      std::filesystem::path renamedFrom;
      std::unique_ptr<incant::Document> older;
      std::unique_ptr<incant::Document> newer;
      int taken = 0;            // texts the engine has
      DiffView* view = nullptr; // the preview's view owns it, and it goes before the documents
    };

    void press();
    void read(const DirectoryEntry& entry, const std::filesystem::path& program, KnownVersion known);
    void answered(std::expected<ComparedFile, ComparisonRefusal> file);
    void take(const DirectoryEntry& entry, const std::filesystem::path& program, ComparedFile file);
    void show();
    // `entry` is what was read, unless the listing knows more by now.
    void refused(std::string sentence, DirectoryEntry entry);
    // A press has started to compare this file, and its view is not there yet.
    bool starts(const Location& file) const;
    void stopReading();
    ColumnPreviewChanges state() const;
    std::string note() const;
    void refresh();

    Hooks m_hooks;
    ColumnPreviewView* m_view = nullptr;
    Slot m_slot;
    std::optional<Offer> m_offer;
    CancelToken m_asking; // the question to git
    // Why the file with these facts cannot be compared, found after it was offered; kept until another file is.
    std::optional<std::pair<DirectoryEntry, std::string>> m_refusal;
    // The read of both texts, for a press or because the file that is open changed.
    struct Reading {
      DirectoryEntry entry; // the facts it was asked for with
      std::filesystem::path program;
      CancelToken token;
    };
    std::optional<Reading> m_reading;
    std::unique_ptr<Comparison> m_opening; // while the engine takes the texts
    std::unique_ptr<Comparison> m_open;
    bool m_changedOnDisk = false; // since it was read
    bool m_ends = false;          // the view asked to close, or failed: done in update(), outside the view's own calls
    std::string m_endReason;      // the sentence for a failure
    bool m_on = true;
    bool m_shown = false;
    bool m_sideBySide = false;
    bool m_narrow = false; // side by side is wanted and has no room
    bool m_ignoreBlanks = false;
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // replies of jobs check it is still there
  };
} // namespace luciole
