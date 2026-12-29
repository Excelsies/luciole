#pragma once

#include "app/page/edit_recovery.h"
#include "app/page/editor_change_marks.h"
#include "app/page/editor_config.h"
#include "app/page/editor_formatting.h"
#include "app/page/preview_edit_session.h"
#include "core/timer_manager.h"
#include "fs/cancel_token.h"
#include "fs/location.h"
#include "fs/user_file_save.h"
#include "incant/edited_text.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class EngineEditorView;
class MarkdownView;

namespace luciole {
  // The largest file edited through the text engine.
  inline constexpr std::size_t kEngineByteLimit = std::size_t{32} * 1024 * 1024;
  inline constexpr std::string_view kTooLargeForEngineKey = "editing.engine.too-large";

  // A file read whole for the text engine, and the revision read.
  struct EngineFile {
    std::string bytes;
    UserFileIdentity identity;
    std::filesystem::path place; // the file its name led to
    std::uint32_t mode = 0;      // its permission bits
  };

  // Blocking; run on a worker. Refuses, without reading, a file a save may not replace. Then reads the whole file, at
  // most kEngineByteLimit bytes, and takes it when it is UTF-8 without a NUL byte and holds no private key material. A
  // byte order mark and any mix of line endings stay as they are. Otherwise one plain sentence says why not.
  std::expected<EngineFile, std::string> readEngineFile(const Location& location, const CancelToken& token);

  // The same refusals from the file's first kEngineProbeBytes only, for an answer before anyone asks to edit.
  inline constexpr std::size_t kEngineProbeBytes = std::size_t{64} * 1024;
  std::expected<EngineFile, std::string> probeEngineFile(const Location& location, const CancelToken& token);

  // Either of the two on a worker; done runs on the calling thread's main context, also after cancellation.
  void startEngineFileRead(
      Location location, const CancelToken& token, bool probe,
      std::move_only_function<void(std::expected<EngineFile, std::string>)> done
  );

  // Which files a list does not show.
  struct NamesLeftOut {
    bool hidden = false;
    bool backups = false;
  };

  // Why a file could not be edited, whatever the encoding it is shown in, or not be shown before that; nothing when
  // the read for editing is to decide. It reads the start of the file, on a worker; done runs as for
  // startEngineFileRead().
  void startEditLook(
      Location location, NamesLeftOut leftOut, const CancelToken& token,
      std::move_only_function<void(std::optional<std::string> refusal)> done
  );

  // A text file edited through the text engine, which holds the text.
  //
  // While there are unsaved changes, a copy of the text goes to a file without a name in the state directory, as often
  // as copyTiming() says for its size and only when the text changed since the copy before. When the engine stops, that
  // copy is what is left; when it fails on this text only, it still gives the text. Either way the editor takes no more
  // changes and says so, and a save writes a copy beside the file, never the file.
  class EngineEditSession final : public PreviewEditSession {
  public:
    // Why the engine did not take a file.
    struct Refusal {
      std::string reason;
      // The program works, so it is this file that it does not take; else it takes none.
      bool ofThisFile = false;
    };
    using Opened = std::move_only_function<void(std::expected<void, Refusal> result)>;

    // How long after a change a copy is taken, and how long lies at least between two copies.
    struct CopyTiming {
      std::chrono::milliseconds first;
      std::chrono::milliseconds apart;
    };
    // Small texts are copied often. From 1 MiB on the time between two copies grows with the size, up to a minute at
    // the largest size the engine takes, so that a large text is not written to the disk all the time.
    static CopyTiming copyTiming(std::size_t bytes);

    // `copyInterval` takes the place of the time between copies, and no first copy waits longer.
    explicit EngineEditSession(
        std::shared_ptr<incant::Engine> engine, std::optional<std::chrono::milliseconds> copyInterval = std::nullopt
    );
    ~EngineEditSession() override;
    EngineEditSession(const EngineEditSession&) = delete;
    EngineEditSession& operator=(const EngineEditSession&) = delete;
    EngineEditSession(EngineEditSession&&) = delete;
    EngineEditSession& operator=(EngineEditSession&&) = delete;

    // Hands the file to the engine, which colors it by its name. `done` hears from the main loop, unless the session
    // is gone by then.
    void open(std::string_view name, std::string bytes, Opened done);

    std::unique_ptr<Node> makeView(TextClipboard& clipboard, PreviewEditEvents events) override;
    void dropView() override;
    InputArea* focusArea() const override;
    bool key(const InputArea::KeyData& key) override;
    std::optional<std::uint32_t> caret() const override;
    EngineEditorView* view() const noexcept { return m_view; }
    void goTo(std::uint32_t position) override;
    void goToName(const std::string& name, std::uint32_t line) override;
    std::optional<TextPlace> place() const override;
    void restore(TextPlace place) override;
    std::optional<bool> formatted() const override;
    void setFormatted(bool formatted) override;
    bool lags() const override { return true; }
    void setShown(bool shown) override;
    void update(float textSize) override;
    bool modified() const override { return m_text.modified(); }
    std::uint64_t revision() const override { return m_text.revision(); }
    // The text is not here: requestFileBytes() asks for it.
    std::expected<std::string, std::string> fileBytes() const override;
    void requestFileBytes(FileBytes done) override;
    // Waits for what an .editorconfig says when that is not known yet, but not for long.
    void requestSave(std::move_only_function<void(SaveBytes save)> done) override;
    bool working() const override { return m_formatting && m_formatting->running(); }
    void saved(std::uint64_t revision) override;
    FileShape shape(std::string_view bytes) const override;
    // A stopped engine answers what was asked before it closes its texts, so either tells.
    bool savesCopy() const override { return m_text.closed() || m_text.stopped(); }
    bool losesChanges() const override { return m_text.stopped() && m_text.modified() && !m_copy; }
    std::string closedSentence() const override;
    std::string missingFromBytes() const override { return m_missing; }
    FileShape openedShape() const override { return m_openedShape; }
    bool mayReplaceChanged() const override { return true; }
    bool mayReload() const override { return !m_text.modified() && !m_text.closed(); }
    void reload(std::string&& bytes) override;

    // Goes by the .editorconfig files above this file, read now and after each save, where the engine can.
    void followStyle(std::filesystem::path file);
    const EditorStyle* style() const noexcept { return m_style.get(); }
    // Offers to format the text, with these programs of the user's for a file at this path, or as the engine does.
    void formatWith(std::filesystem::path file, const TextFormatters& formatters);
    void setFormatters(const TextFormatters& formatters);
    const EditorFormatting* formatting() const noexcept { return m_formatting.get(); }
    // Marks what changed in this file since the last commit while there is a view; none for nothing.
    void markChanges(std::optional<Location> file);
    // Puts a text in the place of another one at these starts, as one undo step, if this still is the text of that
    // revision. `done` hears whether it did, later and in any case.
    void changePlaces(
        std::uint64_t revision, const std::string& from, const std::string& to,
        const std::vector<std::uint32_t>& starts, std::move_only_function<void(bool changed)> done
    );
    // Offers names while one is typed.
    void completeWhileTyping(bool completes);
    // Whether long lines are wrapped, in prose and in code.
    void setWraps(bool prose, bool code);
    // Markdown and plain text.
    bool prose() const;
    const EditorChangeMarks* changeMarks() const noexcept { return m_changeMarks.get(); }

    const incant::EditedText& text() const noexcept { return m_text; }
    int enginePid() const { return m_engine->pid(); }
    // Bytes written to recovery copies.
    std::uint64_t copiedBytes() const noexcept { return m_copiedBytes; }

  private:
    // What is typed waits until the place is found.
    void seek(TextPlace place, std::optional<EditorLine::Turn> turn);
    void showEditor();
    // The view's command for it, which is there only while there is something to format with.
    void offerFormatting();
    void tidyThenSave(std::move_only_function<void(SaveBytes save)> done);
    void formatThenSave(std::move_only_function<void(SaveBytes save)> done);
    bool copyMisses() const; // of the text as it was typed
    void sayClosed();
    void planCopy();
    void forgetCopy();
    void followChanges();
    void followTabs();
    void takeCopy();

    std::shared_ptr<incant::Engine> m_engine;
    incant::EditedText m_text;
    PreviewEditEvents m_events;
    EngineEditorView* m_view = nullptr;
    Node* m_views = nullptr;                          // holds both views, for a text that can be shown formatted
    MarkdownView* m_formatted = nullptr;              // while the text is shown so, over the hidden editor
    std::unique_ptr<EditorStyle> m_style;             // none while nothing says how to write
    std::unique_ptr<EditorFormatting> m_formatting;   // none for a text without a file
    std::uint32_t m_formatCommand = 0;                // the number of the view's extension; 0 while there is none
    int m_saves = 0;                                  // that wait for their bytes; no command formats meanwhile
    std::optional<Location> m_marked;                 // whose changes are to be marked
    std::unique_ptr<EditorChangeMarks> m_changeMarks; // while there is a view, and gone before it
    std::optional<TextPlace> m_restoring;             // until the caret is there
    bool m_completes = false;                         // names while typing
    float m_textSize = 0;
    bool m_wrapsProse = false;
    bool m_wrapsCode = false;
    bool m_shown = true;

    std::optional<std::chrono::milliseconds> m_copyInterval;
    Timer m_copyTimer;
    bool m_copying = false;
    std::shared_ptr<const RecoveryCopy> m_copy;
    std::uint64_t m_copiedRevision = 0;
    std::uint64_t m_copyEpoch = 0; // grows when what was copied is forgotten
    std::uint64_t m_copiedBytes = 0;
    std::uint64_t m_copyRevision = 0;                                   // the text in m_copy
    std::string m_copyTime;                                             // when it was that text, as a clock shows it
    std::optional<std::chrono::steady_clock::time_point> m_copyStarted; // of the last copy since forgetCopy()
    std::size_t m_bytes = 0;                                            // the size of the text, as last seen
    std::string m_missing;                                              // what the bytes given last do not have
    bool m_neverSent = false; // something typed waited when the text closed, and the engine never had it
    FileShape m_openedShape;
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // callbacks check it is still there
  };
} // namespace luciole
