#pragma once

#include "config/text_place_store.h"
#include "render/scene/input_area.h"
#include "ui/controls/editor_hooks.h"
#include "ui/controls/editor_line.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class Node;
class TextClipboard;

namespace luciole {
  // What a session's view tells the controller.
  struct PreviewEditEvents {
    std::function<void()> edited; // the content changed, undo and redo included
    std::function<void()> saveRequested;
    std::function<void()> escape;
    std::function<void(const std::string& sentence)> refused; // an edit the model refused; nothing changed
    std::function<void()> frameNeeded;
    std::function<void()> redrawNeeded = nullptr; // the pointer alone changed something, which needs no layout
    std::function<std::uint32_t()> modifiers;     // KeyMod bits held now
    std::function<void(InputArea& area)> focusWanted = nullptr; // an area inside the view wants the keyboard
    // The view's own commands, for a menu at a place in the scene.
    std::function<void(std::vector<std::vector<EditorCommand>> groups, LayoutRect at)> menuWanted = nullptr;
    std::function<void(incant::Places uses)> usesWanted = nullptr;     // of a name everywhere, with those in this text
    std::function<void(incant::Places uses)> renameWanted = nullptr;   // the same places, for another name
    std::function<void(std::string name)> declarationWanted = nullptr; // of a name this text does not declare
    std::function<void(std::uint32_t position)> jumping = nullptr;     // away from this position
    std::function<void()> goBack = nullptr;
    std::function<bool()> mayGoBack = nullptr;
    // The line the view's keys and commands stand in; one of its own when unset.
    std::shared_ptr<EditorLine> line = nullptr;
    // The file is being left, and what was typed for it goes into it though the keyboard is elsewhere.
    std::function<bool()> leaving = nullptr;
    // Long lines are to be wrapped or not, in every text that is prose, or in every one that is not.
    std::function<void(bool prose, bool on)> wrapWanted = nullptr;
    // More commands for the menu at this position; asked each time it opens.
    std::function<std::vector<EditorCommand>(std::uint32_t position)> actions = nullptr;
    std::function<void(bool formatted)> formattedWanted = nullptr;        // the view's key for the switch
    std::function<void(const std::string& address)> linkOpened = nullptr; // a click on a link of the formatted text
    // Something typed for this text is not in it yet.
    std::function<bool()> typedAhead = nullptr;
  };

  // What the facts line counts in a file: the lines of a text, or the rows and columns of a table.
  struct FileShape {
    std::optional<std::size_t> lines = std::nullopt;
    std::optional<std::pair<std::size_t, std::size_t>> cells = std::nullopt;
  };

  // One file edited in a column preview: its model, which holds the unsaved changes, and the view that edits it
  // while the slot shows it. Each kind of file has its own session and writes its own bytes; the controller holds
  // the rules of editing, the save and the question for all of them.
  class PreviewEditSession {
  public:
    PreviewEditSession() = default;
    virtual ~PreviewEditSession() = default;
    PreviewEditSession(const PreviewEditSession&) = delete;
    PreviewEditSession& operator=(const PreviewEditSession&) = delete;
    PreviewEditSession(PreviewEditSession&&) = delete;
    PreviewEditSession& operator=(PreviewEditSession&&) = delete;

    // The view over the model, owned by the slot; the session keeps a pointer to it until dropView(), which the
    // caller calls before the view goes. At most one view exists at a time.
    virtual std::unique_ptr<Node> makeView(TextClipboard& clipboard, PreviewEditEvents events) = 0;
    virtual void dropView() = 0;
    // The view's keyboard area; null without a view.
    virtual InputArea* focusArea() const = 0;
    // A pressed key offered to the view; true when consumed.
    virtual bool key(const InputArea::KeyData& key) = 0;
    // The caret's position in the file's bytes, and moving it; for a session whose texts are jumped to.
    virtual std::optional<std::uint32_t> caret() const { return std::nullopt; }
    virtual void goTo(std::uint32_t position) { (void)position; }
    // Goes to the name nearest to this line, or to the line when the text does not have the name any more.
    virtual void goToName(const std::string& name, std::uint32_t line) { (void)name, (void)line; }
    // The caret's line and column, for the next time the file is edited, and going there in a text just opened. What is
    // past the end of the line or of the text leads to that end.
    virtual std::optional<TextPlace> place() const { return std::nullopt; }
    virtual void restore(TextPlace place) { (void)place; }
    // Whether the text is shown as it reads instead of as it is edited; none for a text that has no such view.
    virtual std::optional<bool> formatted() const { return std::nullopt; }
    virtual void setFormatted(bool formatted) { (void)formatted; }
    // Whether a key may be done later than it is pressed, as by a model that is not in this process.
    virtual bool lags() const { return false; }
    // Hidden, the view holds no texture and runs no timer.
    virtual void setShown(bool shown) = 0;
    // Once per frame before layout, with the preview's text size.
    virtual void update(float textSize) = 0;

    virtual bool modified() const = 0;
    // Grows with every change, undo and redo included.
    virtual std::uint64_t revision() const = 0;
    // The file's new bytes, written as the file was read; or one plain sentence saying why the text cannot be written
    // so, with nothing changed.
    virtual std::expected<std::string, std::string> fileBytes() const = 0;
    // The same for a model that is not in this process: `done` gets the bytes of revision() as it is now, at once or
    // later from the main loop, and not at all once the session is gone.
    using FileBytes = std::move_only_function<void(std::expected<std::string, std::string> bytes)>;
    virtual void requestFileBytes(FileBytes done) { done(fileBytes()); }
    // The same for a save, for which the text may be made ready first, as an edit of its own.
    struct SaveBytes {
      std::expected<std::string, std::string> bytes;
      std::uint64_t revision = 0; // the text they are
      std::string remark = {};    // NOLINT(readability-redundant-member-init) for the user, once they are saved
    };
    virtual void requestSave(std::move_only_function<void(SaveBytes save)> done) {
      requestFileBytes([done = std::move(done),
                        at = revision()](std::expected<std::string, std::string> bytes) mutable {
        done({.bytes = std::move(bytes), .revision = at});
      });
    }
    // A program is at work on the text, in the file's folder.
    virtual bool working() const { return false; }
    // The model failed, and its bytes are a copy that may miss an edit: a save writes them to a new file beside this
    // one, which stays as it is.
    virtual bool savesCopy() const { return false; }
    // The model failed and kept nothing of the changes, so a save could write nothing.
    virtual bool losesChanges() const { return false; }
    // What the user is told of that failure and of what a save does then.
    virtual std::string closedSentence() const { return {}; }
    // What the bytes asked for last do not have of the text, as a sentence; empty when they have all of it.
    virtual std::string missingFromBytes() const { return {}; }
    // The shape of the file as it was read for this session.
    virtual FileShape openedShape() const = 0;
    // Whether the user may let a save replace a file that changed since it was read.
    virtual bool mayReplaceChanged() const { return false; }
    // Whether the text can become what the file holds now because it has no changes of its own, and making it so.
    virtual bool mayReload() const { return false; }
    virtual void reload(std::string&& /*bytes*/) {}
    // The converter's name of the encoding the bytes are written in; empty for UTF-8.
    virtual std::string_view charset() const { return {}; }
    // The bytes of `revision` were written to the file.
    virtual void saved(std::uint64_t revision) = 0;
    // The shape of the file `bytes` make, the bytes fileBytes() returned just now.
    virtual FileShape shape(std::string_view bytes) const = 0;
  };
} // namespace luciole
