#pragma once

#include "app/page/project_rename.h"
#include "app/page/rename_dialog.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace luciole {
  class EngineEditSession;

  // Puts a new name in the place of another one, first in the text being edited, which refuses it when it is not the
  // text whose places were chosen; then nothing changes anywhere. After it come the other files, see ProjectRename.
  // It lives as long as it runs. Main thread only.
  class NameChange {
  public:
    struct Listener {
      std::function<void(const ProjectRename::Told&)> told; // once for each file
      std::function<void()> ended;                          // once, last
    };

    // `program` is the engine's. `finished` hears once nothing is left to do and may destroy this; `summary` is one
    // sentence for the user when the listener was gone by then, else empty.
    NameChange(
        std::filesystem::path program, std::string from, Listener listener,
        std::function<void(const std::string& summary)> finished
    );
    ~NameChange();
    NameChange(const NameChange&) = delete;
    NameChange& operator=(const NameChange&) = delete;
    NameChange(NameChange&&) = delete;
    NameChange& operator=(NameChange&&) = delete;

    // `revision` is the one of the text whose places were chosen; `name` is how its file is told.
    void start(EngineEditSession& session, std::uint64_t revision, std::string name, RenameChoice choice);
    // Nobody listens any more, and no other file is begun.
    void leave();
    const std::filesystem::path& root() const noexcept { return m_choice.root; }

  private:
    void changeOthers();
    void tell(const ProjectRename::Told& told);
    void end();

    std::filesystem::path m_program;
    std::string m_from;
    Listener m_listener;
    std::function<void(const std::string& summary)> m_finished;
    RenameChoice m_choice;
    bool m_left = false;
    std::size_t m_changed = 0;
    std::size_t m_unchanged = 0;
    std::string m_firstUnchanged; // and why
    std::unique_ptr<ProjectRename> m_others;
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // callbacks check it is still there
  };
} // namespace luciole
