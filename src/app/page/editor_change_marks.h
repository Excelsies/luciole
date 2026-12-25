#pragma once

#include "core/timer_manager.h"
#include "fs/cancel_token.h"
#include "fs/location.h"
#include "git/committed_file.h"
#include "incant/engine.h"
#include "incant/protocol.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class EngineEditorView;
struct EditorCommand;

namespace luciole {
  namespace incant {
    class EditedText;
  }

  // The largest committed text whose changes are marked: the engine holds it as long as they are.
  inline constexpr std::size_t kMarkedChangesByteLimit = std::size_t{4} * 1024 * 1024;

  // Marks beside the line numbers of an editor what changed in its file since the last commit.
  //
  // Git is asked on a worker when this is made and after each save. A file that is as the last commit has it costs
  // nothing more until its first edit; then the committed text goes to the engine as well, which compares the two once
  // the typing pauses. A file that is new, in no repository, too large or not text has no marks.
  //
  // The context menu on a marked line offers to put back what the last commit has there, one change at a time, with an
  // engine that can do that.
  //
  // Everything goes with this object. It goes before the view and the text do. Main thread only.
  class EditorChangeMarks {
  public:
    static constexpr std::chrono::milliseconds kPause{400};

    EditorChangeMarks(
        EngineEditorView& view, incant::EditedText& text, std::shared_ptr<incant::Engine> engine, Location file,
        std::chrono::milliseconds pause = kPause
    );
    ~EditorChangeMarks();
    EditorChangeMarks(const EditorChangeMarks&) = delete;
    EditorChangeMarks& operator=(const EditorChangeMarks&) = delete;
    EditorChangeMarks(EditorChangeMarks&&) = delete;
    EditorChangeMarks& operator=(EditorChangeMarks&&) = delete;

    // Nothing is being read or compared, and nothing is about to be.
    bool atRest() const noexcept { return !m_reading && !m_comparing && !m_pause.active(); }
    // The engine holds the committed text.
    bool holdsCommitted() const noexcept { return m_older != nullptr; }

  private:
    struct Found {
      git::FileStatus status;
      std::optional<std::string> committed; // none when it was not read
    };
    static Found look(const Location& file, const std::string& known, bool wanted, const CancelToken& token);

    void changed();
    void read(bool wanted);
    void found(Found found);
    void compare();
    std::vector<EditorCommand> actions(std::uint32_t position);
    void revert(const incant::Change& change, std::uint64_t revision);

    EngineEditorView& m_view;
    incant::EditedText& m_text;
    std::shared_ptr<incant::Engine> m_engine;
    Location m_file;
    std::chrono::milliseconds m_interval;
    std::uint32_t m_extension = 0;

    git::FileStatus m_status;
    std::unique_ptr<incant::Document> m_older;
    std::string m_object;                  // git's name of the text in m_older
    std::vector<incant::Change> m_changes; // those that are marked, in the text of m_compared
    std::uint64_t m_compared = 0;
    CancelToken m_token;
    Timer m_pause; // since the last edit
    bool m_reading = false;
    bool m_comparing = false;                                // or the engine takes the committed text
    bool m_reverted = false;                                 // so the next edit is compared without a pause
    bool m_edited = false;                                   // since the committed text was wished for or compared
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // answers check it is still there
  };
} // namespace luciole
