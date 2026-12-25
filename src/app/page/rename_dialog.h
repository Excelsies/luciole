#pragma once

#include "app/page/project_rename.h"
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
#include <string_view>
#include <vector>

class Button;
class Flex;
class Input;
class InputArea;
class Label;

namespace luciole {
  class PlaceList;

  // What is to be renamed: places in the text being edited, and in other files of its project.
  struct RenameChoice {
    std::string to;
    std::vector<std::uint32_t> own;
    std::filesystem::path root;
    std::vector<RenameFile> files;
  };

  // Whether a name can be put in the place of another one: not empty, not too long, and no blank and no control
  // character in it. Which names a language takes only its compiler knows.
  bool namesSomething(std::string_view name);

  // Asks for the new name of one that is used in the files of a project, always with the list of the places found, in
  // which each place and each file can be left out. All are chosen at first when git told the files; else only those in
  // the text being edited are, as nobody knows of the other files that they are the user's own. Files that could not be
  // searched come last, each with the reason. Then it shows what became of each file. Destroying it ends the search;
  // the widgets belong to whoever took the root and must go no sooner.
  class RenameDialog {
  public:
    struct Hooks {
      std::function<void()> close;   // the close button
      std::function<void()> changed; // there is something new to draw
      // Renames; tell() and ended() are for what becomes of it.
      std::function<void(RenameChoice choice)> start;
      std::function<void(InputArea& area)> focus; // gives it the keyboard
    };
    // The engine tells no more uses of a file than this, so a file with as many is left out.
    static constexpr std::size_t kMostInFile = 10'000;

    // `own` are the uses in the text being edited.
    RenameDialog(const Location& file, incant::Places own, std::optional<std::filesystem::path> program, Hooks hooks);
    ~RenameDialog();
    RenameDialog(const RenameDialog&) = delete;
    RenameDialog& operator=(const RenameDialog&) = delete;
    RenameDialog(RenameDialog&&) = delete;
    RenameDialog& operator=(RenameDialog&&) = delete;

    std::unique_ptr<Flex> takeRoot();
    Input& field() const { return *m_field; }
    PlaceList& list() const { return *m_list; }
    const Label& note() const { return *m_note; }
    Button& renameButton() const { return *m_rename; }
    bool searching() const { return m_search != nullptr; }

    void tell(const ProjectRename::Told& told);
    void ended();

  private:
    static constexpr std::size_t kHeading = static_cast<std::size_t>(-1);
    // One for each item of the list: a place, or the heading of a file.
    struct Line {
      std::size_t file = 0;
      std::uint32_t start = 0;
      bool heading = false;
    };
    struct File {
      std::string name;
      std::optional<UserFileIdentity> identity; // none for the text being edited
      std::size_t first = 0;                    // its heading in the list
      std::size_t places = 0;
      std::size_t chosen = 0;
    };

    void
    add(const std::string& name, std::optional<UserFileIdentity> identity, const std::vector<incant::Place>& places,
        bool chosen);
    void leaveOut(const std::string& name, const std::string& reason);
    void listLeftOut();
    void toggle(std::size_t index);
    void searched(const ProjectUses::End& end);
    // The count of what is chosen, what the search has to say, and whether Rename can be pressed.
    void refresh();
    void start();
    // Why Rename cannot be pressed; empty when it can.
    std::string refusal() const;

    Hooks m_hooks;
    std::string m_name;
    std::unique_ptr<Flex> m_root;
    Input* m_field = nullptr;
    Label* m_note = nullptr;
    PlaceList* m_list = nullptr;
    Button* m_cancel = nullptr;
    Button* m_rename = nullptr;
    std::filesystem::path m_folder; // of the project
    std::vector<Line> m_lines;
    std::vector<File> m_files;
    std::size_t m_places = 0;
    std::size_t m_chosen = 0;
    std::vector<std::string> m_leftOut; // files that cannot be renamed in, and why
    std::size_t m_leftOutCount = 0;     // more than are named there, maybe
    std::string m_remark;               // of the search
    bool m_refused = false;             // Enter was pressed before it could be
    bool m_started = false;
    std::size_t m_wanted = 0; // files that are renamed in
    std::vector<ProjectRename::Told> m_told;
    std::unique_ptr<ProjectUses> m_search;
  };
} // namespace luciole
