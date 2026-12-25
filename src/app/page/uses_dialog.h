#pragma once

#include "app/page/project_uses.h"
#include "fs/location.h"
#include "incant/protocol.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class Flex;
class InputArea;

namespace luciole {
  class PlaceList;

  // Of a line, as much as a row can show.
  std::string shortened(std::string text);

  // The uses of a name in the files of a project, listed as they are found, to choose one from; or the places that
  // declare it, of which a single one is chosen by itself once all files were searched. Destroying it ends the
  // search; the widgets belong to whoever took the root and must go no sooner.
  class UsesDialog {
  public:
    struct Hooks {
      std::function<void()> close;   // the close button
      std::function<void()> changed; // the list has something new to draw
      std::function<void(const Location& file, std::uint32_t position)> chosen;
    };

    // `own` are the uses in the text being edited, or no places of declarations to look for these. Without an engine
    // `program`, or for a file that is not local, they are all there is.
    UsesDialog(const Location& file, incant::Places own, std::optional<std::filesystem::path> program, Hooks hooks);
    ~UsesDialog();
    UsesDialog(const UsesDialog&) = delete;
    UsesDialog& operator=(const UsesDialog&) = delete;
    UsesDialog(UsesDialog&&) = delete;
    UsesDialog& operator=(UsesDialog&&) = delete;

    std::unique_ptr<Flex> takeRoot();
    InputArea& focusArea() const;
    PlaceList& list() const { return *m_list; }
    bool searching() const { return m_search != nullptr; }

  private:
    struct Target {
      Location file;
      std::uint32_t position = 0;
    };

    void add(const Location& file, const std::string& name, std::vector<incant::Place> places);
    // The count so far, and a remark when there is one.
    void say(const std::string& remark);
    void ended(const ProjectUses::End& end);

    Hooks m_hooks;
    std::unique_ptr<Flex> m_root;
    PlaceList* m_list = nullptr;
    std::vector<Target> m_targets; // one for each item of the list
    std::size_t m_uses = 0;
    std::size_t m_files = 0;
    bool m_declares = false; // looks for declarations
    std::unique_ptr<ProjectUses> m_search;
  };
} // namespace luciole
