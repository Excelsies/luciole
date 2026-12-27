#pragma once

#include "app/page/project_uses.h"
#include "app/page/text_target.h"
#include "fs/location.h"
#include "incant/protocol.h"
#include "ui/controls/editor_line.h"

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
class Label;

namespace luciole {
  class PlaceList;

  // Of a line, as much as a row can show.
  std::string shortened(std::string text);

  // Why a search may not have seen all places, in sentences: that it failed, and that it stopped at a limit. Empty when
  // neither is so.
  std::string aboutTheEnd(const ProjectUses::End& end);

  // The uses of a name in the files of a project, listed as they are found, to choose one from; or the places that
  // declare it, of which a single one is chosen by itself once all files were searched; what is typed waits for that in
  // the editor's line. Destroying it ends the search; the widgets belong to whoever took the root and must go no
  // sooner.
  class UsesDialog {
  public:
    struct Hooks {
      std::function<void()> close;   // the close button
      std::function<void()> changed; // the list has something new to draw
      std::function<void(const TextTarget& target)> chosen;
      std::function<void()> listed = nullptr; // there is a first place to choose
    };

    // `own` are the uses in the text being edited, or no places of declarations to look for these. Without an engine
    // `program`, or for a file that is not local, they are all there is.
    // `turn` is that of a search for declarations, and ends with it.
    UsesDialog(
        const Location& file, incant::Places own, std::optional<std::filesystem::path> program, Hooks hooks,
        std::optional<EditorLine::Turn> turn = std::nullopt
    );
    ~UsesDialog();
    UsesDialog(const UsesDialog&) = delete;
    UsesDialog& operator=(const UsesDialog&) = delete;
    UsesDialog(UsesDialog&&) = delete;
    UsesDialog& operator=(UsesDialog&&) = delete;

    std::unique_ptr<Flex> takeRoot();
    InputArea& focusArea() const;
    PlaceList& list() const { return *m_list; }
    const Label& note() const { return *m_note; }
    bool searching() const { return m_search != nullptr; }

  private:
    void
    add(const Location& file, const std::string& name, const std::optional<UserFileIdentity>& identity,
        std::vector<incant::Place> places);
    // The count so far, and that the search goes on.
    void tellCount();
    void ended(const ProjectUses::End& end);
    // All that keeps the list from being whole, over it, or that there is nothing to find.
    void tellRemarks(const ProjectUses::End& end);

    Hooks m_hooks;
    std::unique_ptr<Flex> m_root;
    Label* m_note = nullptr; // all that the search has to say; hidden while that is nothing
    PlaceList* m_list = nullptr;
    std::string m_name;
    std::vector<TextTarget> m_targets; // one for each item of the list
    std::optional<EditorLine::Turn> m_turn;
    std::size_t m_uses = 0;
    std::size_t m_files = 0;
    bool m_declares = false; // looks for declarations
    bool m_ownCut = false;   // the edited text may have more than were given
    std::unique_ptr<ProjectUses> m_search;
  };
} // namespace luciole
