#pragma once

#include "fs/cancel_token.h"
#include "fs/user_file_save.h"
#include "incant/engine.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace luciole {
  // The places of a name in one file of a project, as a search found them in this revision of it.
  struct RenameFile {
    std::string name; // below the project's root
    UserFileIdentity identity;
    std::vector<std::uint32_t> starts;
  };

  // Puts a new name in the place of another one in files that are not open, one after the other. Each file is read
  // anew and must be the one that was searched. An engine of its own makes the new content, which is written with the
  // checks and the atomic step of every save. No link below the project's folder is followed for either. So each file
  // is as it was or has the new name at every place given, whatever happens. Main thread only.
  class ProjectRename {
  public:
    struct Wanted {
      std::filesystem::path root;
      std::string from;
      std::string to;
      std::vector<RenameFile> files;
    };
    struct Told {
      std::string name;
      bool changed = false;
      std::string remark; // why it was not changed, or what is to be known about it; may be empty when it was
    };

    // `told` comes once for each file, from the main loop, and `ended` once after the last one. The renaming may be
    // destroyed in either.
    ProjectRename(
        std::filesystem::path program, Wanted wanted, std::function<void(const Told&)> told, std::function<void()> ended
    );
    // The file being written is finished or left as it was, and nobody hears which.
    ~ProjectRename();
    ProjectRename(const ProjectRename&) = delete;
    ProjectRename& operator=(const ProjectRename&) = delete;
    ProjectRename(ProjectRename&&) = delete;
    ProjectRename& operator=(ProjectRename&&) = delete;

    // Begins no other file, and waits for the engine no longer. Those left are told as not changed, later and once it
    // is known what became of the one being written.
    void stop();
    // The engine's process; 0 while there is none.
    int pid() const { return m_document ? m_document->engine().pid() : 0; }

  private:
    void next();
    void rewrite(std::string bytes);
    void write(std::string bytes);
    // Tells what became of the file at hand; false when that destroyed this. goOn() then begins the next one.
    bool tell(bool changed, std::string remark);
    void goOn(bool changed, std::string remark);

    std::filesystem::path m_program;
    Wanted m_wanted;
    std::function<void(const Told&)> m_told;
    std::function<void()> m_ended;
    std::size_t m_at = 0;
    CancelToken m_token;
    std::string m_stopped; // why the files left are not changed; empty while they may be
    std::unique_ptr<incant::Document> m_document;
    bool m_asked = false;                                    // the engine owes the new content of the file at hand
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // callbacks check it is still there
  };
} // namespace luciole
