#pragma once

#include "app/page/project_files.h"
#include "incant/engine.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace luciole {
  // Finds every use of a name in the files of a project, through an engine of its own, so that typing never waits for
  // it. The files are listed and read on a worker, a few at a time, and only those whose bytes hold the name go to the
  // engine; the next ones are read once it has answered. Destroying the search cancels it and ends its engine. Main
  // thread only.
  class ProjectUses {
  public:
    static constexpr std::size_t kMostPlaces = 20'000;
    static constexpr std::size_t kMostInFile = 10'000; // the engine stops there, so a file with as many may have more

    struct Found {
      std::filesystem::path file;
      std::string name; // below the project's root
      std::vector<incant::Place> places;
      UserFileIdentity identity; // the revision that was searched
    };
    struct End {
      std::size_t files = 0;            // looked at
      std::size_t leftOutCount = 0;     // files and folders that were not searched and have the name, or may have it
      std::vector<LeftOutFile> leftOut; // the first kMostNamed of them
      ListedBy by = ListedBy::Git;      // who told the files
      bool cut = false;                 // there are more places or files than are looked at
      std::string failure;              // why it ended early; empty when it did not
    };
    static constexpr std::size_t kMostNamed = 1000;

    // Searches the project of `edited`, a file whose own uses its editor knows, so it is left out. Both callbacks come
    // from the main loop, and `ended` once, last; the search may be destroyed in either.
    ProjectUses(
        std::filesystem::path program, std::string name, std::filesystem::path edited, std::function<void(Found)> found,
        std::function<void(const End&)> ended
    );
    ~ProjectUses();
    ProjectUses(const ProjectUses&) = delete;
    ProjectUses& operator=(const ProjectUses&) = delete;
    ProjectUses(ProjectUses&&) = delete;
    ProjectUses& operator=(ProjectUses&&) = delete;

    // The engine's process; 0 while there is none.
    int pid() const { return m_document ? m_document->engine().pid() : 0; }

    // The project's folder, once there is a result.
    const std::filesystem::path& root() const { return m_listing->root; }
    // Who told its files, once there is a result.
    ListedBy listedBy() const { return m_listing->files.by; }
    // How the results name the file the search is for, once there is one.
    std::string ownName() const { return m_edited.lexically_relative(m_listing->root).native(); }

  private:
    struct Listing {
      std::filesystem::path root;
      ProjectFiles files;
    };

    void readOn();
    void scan(Candidates read);
    void answered(const std::string& name, const UserFileIdentity& identity, incant::Reply reply);
    void leaveOut(LeftOutFile file);
    void end(std::string failure);

    std::filesystem::path m_program;
    std::string m_name;
    std::filesystem::path m_edited;
    std::function<void(Found)> m_found;
    std::function<void(const End&)> m_ended;
    CancelToken m_token;
    std::shared_ptr<const Listing> m_listing;
    std::size_t m_next = 0;
    std::size_t m_owed = 0; // files the engine has not answered for
    std::size_t m_places = 0;
    End m_end;
    std::unique_ptr<incant::Document> m_document;
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // callbacks check it is still there
  };
} // namespace luciole
