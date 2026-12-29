#include "app_rig.h"
#include "i18n/i18n.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/quiet_column_view.h"

#include <algorithm>
#include <print>

// The Workbench in the application: what the header's order and the File Tooltips switch reach there.
namespace {
  using namespace luciole;
  using namespace luciole::test;
  using namespace std::chrono_literals;

  // Media columns of which not all fit, in an order of their own.
  constexpr std::string_view kColumns =
      "column_order = [\"type\", \"size\", \"modified\", \"track\", \"release_year\", \"genre\", \"artist\", "
      "\"album\", \"duration\"]\nshow_track_column = true\nshow_release_year_column = true\n"
      "show_genre_column = true\nshow_artist_column = true\nshow_album_column = true\n"
      "show_duration_column = true\nshow_type_column = false\nshow_modified_column = false\n"
      "show_size_column = false\ntrack_column_width = 200\nrelease_year_column_width = 200\n"
      "genre_column_width = 200\nartist_column_width = 200\nalbum_column_width = 200\n"
      "duration_column_width = 200\n";

  struct Files : AppFiles {
    explicit Files(bool tooltips) {
      set("show_sidebar = false", std::format("show_sidebar = false\nshow_file_tooltips = {}\n{}", tooltips, kColumns));
      fs::create_directories(folder / "shed");
      write("shed/spade.txt", "one\n");
      write("tools.txt", "rake\n");
    }
  };

  // The media columns that fit are the first ones of the header's order.
  void theLastMediaColumnsInTheHeaderLeave(AppRig& rig) {
    std::string shown;
    bool gone = false;
    std::size_t kept = 0;
    for (const auto column :
         {DetailsColumn::Track, DetailsColumn::ReleaseYear, DetailsColumn::Genre, DetailsColumn::Artist,
          DetailsColumn::Album, DetailsColumn::Duration}) {
      const auto label = i18n::tr(detailsColumnLabelKey(column));
      const bool visible = AppRig::button(rig.page().root(), label) != nullptr;
      TEST_CHECK(!(visible && gone));
      gone = gone || !visible;
      kept += visible ? 1 : 0;
      shown += visible ? label + " " : "";
    }
    std::println("media columns kept: {}", shown);
    TEST_CHECK(gone && kept > 0);
  }

  Label* columnName(AppRig& rig, std::string_view name) {
    // The list shows the folder above, so only a column ahead has these names.
    return AppRig::find<Label>(rig.page().root(), [name](const Label& each) { return each.text() == name; });
  }

  // Puts the list's cursor on the folder, which the column ahead then lists.
  void showShed(AppRig& rig) {
    rig.choose("shed");
    rig.until([&] { return columnName(rig, "spade.txt") != nullptr; });
    rig.frames(300ms);
  }

  std::string columnBubble(AppRig& rig) {
    auto* const column = AppRig::find<QuietColumnView>(rig.page().root(), [](const QuietColumnView& each) {
      return AppRig::find<Label>(
                 const_cast<QuietColumnView*>(&each), [](const Label& name) { return name.text() == "spade.txt"; }
             )
          != nullptr;
    });
    TEST_CHECK(column != nullptr);
    auto* const pointer = AppRig::find<GridPointer>(column);
    TEST_CHECK(pointer != nullptr);
    const auto area = sceneRect(*pointer);
    PointerEvent event{
        .type = PointerEvent::Type::Enter,
        .serial = 1,
        .surface = rig.page().boundSurface()->wlSurface(),
        .sx = area.x + 40,
        .sy = area.y + 14
    };
    rig.app->pointer(event);
    event.type = PointerEvent::Type::Motion;
    rig.app->pointer(event);
    const auto content = pointer->tooltipContent();
    const auto* text = std::get_if<std::string>(&content);
    return text != nullptr ? *text : std::string();
  }

  void fileBubblesFollowTheSwitch(bool on) {
    const Files files(on);
    AppRig rig(files);
    showShed(rig);
    theLastMediaColumnsInTheHeaderLeave(rig);
    const auto row = rig.list()->itemRect(0);
    TEST_CHECK(row.has_value());
    TEST_CHECK(rig.page().fileTooltipAt(row->x + 60, row->y + row->height / 2).has_value() == on);
    TEST_CHECK(columnBubble(rig).empty() == !on);
  }

  // A drive that comes or goes has the columns ahead read where their links lead again.
  void driveChangesReachTheColumnsAhead() {
    const Files files(true);
    const auto target = files.home / "mounted";
    fs::create_directory_symlink(target, files.folder / "shed/zz-link");
    AppRig rig(files);
    // A link that leads to a folder sorts among the folders, in front of the files.
    const auto linkLeads = [&] {
      const auto* const link = columnName(rig, "zz-link");
      const auto* const file = columnName(rig, "spade.txt");
      return link != nullptr && file != nullptr && sceneRect(*link).y < sceneRect(*file).y;
    };
    showShed(rig);
    TEST_CHECK(columnName(rig, "zz-link") != nullptr);
    TEST_CHECK(!linkLeads());
    fs::create_directory(target);
    TEST_CHECK(!rig.runs(linkLeads, 500ms));
    rig.page().drivesChanged();
    rig.until(linkLeads);
  }
} // namespace

int main() {
  fileBubblesFollowTheSwitch(true);
  fileBubblesFollowTheSwitch(false);
  driveChangesReachTheColumnsAhead();
  std::println("media columns app checks passed");
  return 0;
}
