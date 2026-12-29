#pragma once

#include "config/preference_rules.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

// The browser.* schema: the BrowserSettings field of every preference. Only settings.cpp includes this header.
namespace luciole::preference_schema {
  template <class T> struct Descriptor {
    using Value = T;
    luciole::PreferenceKey<T> preference;
    std::string_view key; // Field name inside [browser].
    T& (*field)(BrowserSettings&);
    Rule<T> rule;
  };
  template <class T>
  constexpr Descriptor<T> describe(
      luciole::PreferenceKey<T> preference, std::string_view key, std::type_identity_t<T>& (*field)(BrowserSettings&),
      Rule<T> rule = {}
  ) {
    return {.preference = preference, .key = key, .field = field, .rule = rule};
  }
  // List and Columns icon sizes; 0 keeps the view's default size.
  inline bool rowIconSize(int value) { return value == 0 || std::ranges::contains(luciole::kRowIconSizes, value); }
  inline constexpr Rule<int> kRowIconSize{
      rowIconSize, "expected 0 or integer icon size 16, 20, 24, 28, 32, 40, 48, or 64"
  };
  inline constexpr Rule<int> kGridIconSize{
      [](int value) { return std::ranges::contains(luciole::kGridIconSizes, value); },
      "expected integer icon size 32, 48, 64, 80, 96, 128, 160, 192, or 256"
  };
  template <int Minimum, int Maximum> bool between(int value) { return value >= Minimum && value <= Maximum; }
  template <int Minimum, int Maximum> bool zeroOrBetween(int value) {
    return value == 0 || between<Minimum, Maximum>(value);
  }
  template <std::size_t Index> bool columnWidth(int value) { return luciole::validDetailsColumnWidth(Index, value); }

  using P = luciole::BrowserPreference;
  using S = BrowserSettings;
  // Every browser.* setting, in BrowserPreferenceId order. Defaults are BrowserSettings' initializers.
  inline constexpr std::tuple kPreferences{
      describe(
          P::ActivationMode, "activation_mode", [](S& s) -> auto& { return s.activationMode; }, {kActivationModes}
      ),
      describe(P::TypingMode, "typing_mode", [](S& s) -> auto& { return s.typingMode; }, {kTypingModes}),
      describe(P::DropAction, "drop_action", [](S& s) -> auto& { return s.dropAction; }, {kDropActions}),
      describe(P::AlwaysShowFullPath, "always_show_full_path", [](S& s) -> auto& { return s.alwaysShowFullPath; }),
      describe(
          P::SingleClickLocationEdit, "single_click_location_edit",
          [](S& s) -> auto& { return s.singleClickLocationEdit; }
      ),
      describe(P::BrowseArchives, "browse_archives", [](S& s) -> auto& { return s.browseArchives; }),
      describe(P::ArchiveFormat, "archive_format", [](S& s) -> auto& { return s.archiveFormat; }, {kArchiveFormats}),
      describe(
          P::ArchiveCompressionLevel, "archive_compression_level",
          [](S& s) -> auto& { return s.archiveCompressionLevel; }, {kArchiveCompressionLevels}
      ),
      describe(P::LaunchCheckContents, "launch_check_contents", [](S& s) -> auto& { return s.launchCheckContents; }),
      describe(P::LaunchShowInFolder, "launch_show_in_folder", [](S& s) -> auto& { return s.launchShowInFolder; }),
      describe(
          P::ConfirmPermanentDeletion, "confirm_permanent_deletion",
          [](S& s) -> auto& { return s.confirmPermanentDeletion; }
      ),
      describe(P::ConfirmDriveRemoval, "confirm_drive_removal", [](S& s) -> auto& { return s.confirmDriveRemoval; }),
      describe(
          P::ShowPermanentDeletion, "show_permanent_deletion", [](S& s) -> auto& { return s.showPermanentDeletion; }
      ),
      describe(P::SwitchToNewTab, "switch_to_new_tab", [](S& s) -> auto& { return s.switchToNewTab; }),
      describe(P::TabsPerPane, "tabs_per_pane", [](S& s) -> auto& { return s.tabsPerPane; }),
      describe(P::RestoreLastWindow, "restore_last_window", [](S& s) -> auto& { return s.restoreLastWindow; }),
      describe(P::SingleWindow, "single_window", [](S& s) -> auto& { return s.singleWindow; }),
      describe(P::ShowHidden, "show_hidden", [](S& s) -> auto& { return s.showHidden; }),
      describe(P::ShowBackups, "show_backups", [](S& s) -> auto& { return s.showBackups; }),
      describe(P::AlwaysShowTabBar, "always_show_tab_bar", [](S& s) -> auto& { return s.alwaysShowTabBar; }),
      describe(P::CenterTabs, "center_tabs", [](S& s) -> auto& { return s.centerTabs; }),
      describe(P::AlwaysShowStatusBar, "always_show_status_bar", [](S& s) -> auto& { return s.alwaysShowStatusBar; }),
      describe(P::CompactMenus, "compact_menus", [](S& s) -> auto& { return s.compactMenus; }),
      describe(P::ContextMenuIcons, "context_menu_icons", [](S& s) -> auto& { return s.contextMenuIcons; }),
      describe(P::ShowCloseButtons, "show_close_buttons", [](S& s) -> auto& { return s.showCloseButtons; }),
      describe(P::ShowSidebarButton, "show_sidebar_button", [](S& s) -> auto& { return s.showSidebarButton; }),
      describe(P::ShowParentButton, "show_parent_button", [](S& s) -> auto& { return s.showParentButton; }),
      describe(P::ShowSearchField, "show_search_field", [](S& s) -> auto& { return s.showSearchField; }),
      describe(P::ShowNewFolderButton, "show_new_folder_button", [](S& s) -> auto& { return s.showNewFolderButton; }),
      describe(P::ShowSortButton, "show_sort_button", [](S& s) -> auto& { return s.showSortButton; }),
      describe(P::ShowViewSwitch, "show_view_switch", [](S& s) -> auto& { return s.showViewSwitch; }),
      describe(
          P::OperationsButton, "operations_button", [](S& s) -> auto& { return s.operationsButton; },
          {kOperationsButtons}
      ),
      describe(P::ToolbarOrder, "toolbar_order", [](S& s) -> auto& { return s.toolbarOrder; }),
      describe(P::ReduceAnimations, "reduce_animations", [](S& s) -> auto& { return s.reduceAnimations; }),
      describe(P::UseSSD, "use_ssd", [](S& s) -> auto& { return s.useSSD; }),
      describe(P::ShowFolderInTitle, "show_folder_in_title", [](S& s) -> auto& { return s.showFolderInTitle; }),
      describe(P::ColorScheme, "color_scheme", [](S& s) -> auto& { return s.colorScheme; }, {kColorSchemes}),
      describe(
          P::BackgroundOpacity, "background_opacity", [](S& s) -> auto& { return s.backgroundOpacity; },
          {0.0, 1.0, "expected a number from 0 to 1"}
      ),
      describe(
          P::CornerRadiusScale, "corner_radius_scale", [](S& s) -> auto& { return s.cornerRadiusScale; },
          {0.0, 2.0, "expected a number from 0 to 2"}
      ),
      describe(P::SortBy, "sort_by", [](S& s) -> auto& { return s.sort.field; }, {kSortFields}),
      describe(P::SortDescending, "sort_descending", [](S& s) -> auto& { return s.sort.descending; }),
      describe(P::DirectoriesFirst, "directories_first", [](S& s) -> auto& { return s.sort.directoriesFirst; }),
      describe(P::HiddenLast, "hidden_last", [](S& s) -> auto& { return s.sort.hiddenLast; }),
      describe(P::GroupBy, "group_by", [](S& s) -> auto& { return s.sort.grouping; }, {kGroupings}),
      describe(P::ViewMode, "view_mode", [](S& s) -> auto& { return s.viewMode; }, {kViewModes}),
      describe(P::RememberFolderViews, "remember_folder_views", [](S& s) -> auto& { return s.rememberFolderViews; }),
      describe(
          P::GridIconSize, "grid_icon_size", [](S& s) -> auto& { return s.gridIconSize; }, kGridIconSize
      ),
      describe(
          P::ListIconSize, "list_icon_size", [](S& s) -> auto& { return s.listIconSize; }, kRowIconSize
      ),
      describe(
          P::MillerIconSize, "miller_icon_size", [](S& s) -> auto& { return s.millerIconSize; }, kRowIconSize
      ),
      describe(P::Density, "density", [](S& s) -> auto& { return s.presentation.density; }, {kDensities}),
      describe(
          P::FilenameTruncation, "filename_truncation", [](S& s) -> auto& { return s.presentation.filenameTruncation; },
          {kFilenameTruncations}
      ),
      describe(P::DateFormat, "date_format", [](S& s) -> auto& { return s.presentation.dateFormat; }, {kDateFormats}),
      describe(P::TimeFormat, "time_format", [](S& s) -> auto& { return s.presentation.timeFormat; }, {kTimeFormats}),
      describe(P::ShowSizeCaption, "show_size_caption", [](S& s) -> auto& { return s.presentation.captions.size; }),
      describe(P::ShowTypeCaption, "show_type_caption", [](S& s) -> auto& { return s.presentation.captions.type; }),
      describe(
          P::ShowModifiedCaption, "show_modified_caption",
          [](S& s) -> auto& { return s.presentation.captions.modified; }
      ),
      describe(P::ShowEmblems, "show_emblems", [](S& s) -> auto& { return s.presentation.showEmblems; }),
      describe(P::SelectionGutters, "selection_gutters", [](S& s) -> auto& { return s.presentation.selectionGutters; }),
      describe(P::ShowFileTooltips, "show_file_tooltips", [](S& s) -> auto& { return s.showFileTooltips; }),
      describe(
          P::ThumbnailCheckerboard, "thumbnail_checkerboard",
          [](S& s) -> auto& { return s.presentation.thumbnailCheckerboard; }
      ),
      describe(
          P::SidebarWidth, "sidebar_width", [](S& s) -> auto& { return s.sidebarWidth; },
          {between<luciole::kMinSidebarWidth, luciole::kMaxSidebarWidth>,
           "expected integer sidebar width from 160 to 400"}
      ),
      describe(P::ShowSidebar, "show_sidebar", [](S& s) -> auto& { return s.showSidebar; }),
      describe(P::SidebarTree, "sidebar_tree", [](S& s) -> auto& { return s.sidebarTree; }),
      describe(P::ShowDrives, "show_drives", [](S& s) -> auto& { return s.showDrives; }),
      describe(P::ShowNetwork, "show_network", [](S& s) -> auto& { return s.showNetwork; }),
      describe(P::ShowRecent, "show_recent", [](S& s) -> auto& { return s.showRecent; }),
      describe(P::RememberRecent, "remember_recent", [](S& s) -> auto& { return s.rememberRecent; }),
      describe(P::ExpandableFolders, "expandable_folders", [](S& s) -> auto& { return s.expandableFolders; }),
      describe(P::CalculateFolderSizes, "calculate_folder_sizes", [](S& s) -> auto& { return s.calculateFolderSizes; }),
      describe(
          P::FolderSizeLimit, "folder_size_limit", [](S& s) -> auto& { return s.folderSizeLimit; },
          {[](int value) { return std::ranges::contains(luciole::kFolderSizeLimits, value); },
           "expected 0 or 10000, 100000, 1000000, or 10000000"}
      ),
      describe(
          P::DiskUsageLimit, "disk_usage_limit", [](S& s) -> auto& { return s.diskUsageLimit; },
          {[](int value) { return std::ranges::contains(luciole::kDiskUsageLimits, value); },
           "expected 0 or 10000, 100000, 1000000, 2000000, or 10000000"}
      ),
      describe(P::ShowPreview, "show_preview", [](S& s) -> auto& { return s.showPreview; }),
      describe(P::ChooserShowPreview, "chooser_show_preview", [](S& s) -> auto& { return s.chooserShowPreview; }),
      describe(
          P::ChooserStartFolder, "chooser_start_folder", [](S& s) -> auto& { return s.chooserStartFolder; },
          {kChooserStartFolders}
      ),
      describe(P::ChooserSortBy, "chooser_sort_by", [](S& s) -> auto& { return s.chooserSort.field; }, {kSortFields}),
      describe(
          P::ChooserSortDescending, "chooser_sort_descending", [](S& s) -> auto& { return s.chooserSort.descending; }
      ),
      describe(
          P::ChooserDirectoriesFirst, "chooser_directories_first",
          [](S& s) -> auto& { return s.chooserSort.directoriesFirst; }
      ),
      describe(P::ChooserHiddenLast, "chooser_hidden_last", [](S& s) -> auto& { return s.chooserSort.hiddenLast; }),
      describe(
          P::ChooserViewMode, "chooser_view_mode", [](S& s) -> auto& { return s.chooserViewMode; }, {kChooserViewModes}
      ),
      describe(P::ChooserShowHidden, "chooser_show_hidden", [](S& s) -> auto& { return s.chooserShowHidden; }),
      describe(
          P::ChooserGridIconSize, "chooser_grid_icon_size", [](S& s) -> auto& { return s.chooserGridIconSize; },
          kGridIconSize
      ),
      describe(
          P::ChooserListIconSize, "chooser_list_icon_size", [](S& s) -> auto& { return s.chooserListIconSize; },
          kRowIconSize
      ),
      describe(
          P::PreviewWidth, "preview_width", [](S& s) -> auto& { return s.previewWidth; },
          {between<208, 800>, "expected integer preview width from 208 to 800"}
      ),
      describe(
          P::MillerColumnWidth, "miller_column_width", [](S& s) -> auto& { return s.millerColumnWidth; },
          {between<180, 800>, "expected integer column width from 180 to 800"}
      ),
      describe(P::MillerShowParents, "miller_show_parents", [](S& s) -> auto& { return s.millerShowParents; }),
      describe(P::ShowTypeColumn, "show_type_column", [](S& s) -> auto& { return s.columns.type; }),
      describe(P::ShowSizeColumn, "show_size_column", [](S& s) -> auto& { return s.columns.size; }),
      describe(P::ShowModifiedColumn, "show_modified_column", [](S& s) -> auto& { return s.columns.modified; }),
      describe(P::ShowAccessedColumn, "show_accessed_column", [](S& s) -> auto& { return s.columns.accessed; }),
      describe(P::ShowCreatedColumn, "show_created_column", [](S& s) -> auto& { return s.columns.created; }),
      describe(P::ShowOwnerColumn, "show_owner_column", [](S& s) -> auto& { return s.columns.owner; }),
      describe(P::ShowGroupColumn, "show_group_column", [](S& s) -> auto& { return s.columns.group; }),
      describe(
          P::ShowPermissionsColumn, "show_permissions_column", [](S& s) -> auto& { return s.columns.permissions; }
      ),
      describe(P::ShowLocationColumn, "show_location_column", [](S& s) -> auto& { return s.columns.location; }),
      describe(P::ShowItemsColumn, "show_items_column", [](S& s) -> auto& { return s.columns.items; }),
      describe(P::ShowDimensionsColumn, "show_dimensions_column", [](S& s) -> auto& { return s.columns.dimensions; }),
      describe(P::ShowDurationColumn, "show_duration_column", [](S& s) -> auto& { return s.columns.duration; }),
      describe(P::ShowBitRateColumn, "show_bit_rate_column", [](S& s) -> auto& { return s.columns.bitRate; }),
      describe(P::ShowAudioCodecColumn, "show_audio_codec_column", [](S& s) -> auto& { return s.columns.audioCodec; }),
      describe(P::ShowVideoCodecColumn, "show_video_codec_column", [](S& s) -> auto& { return s.columns.videoCodec; }),
      describe(
          P::ShowDatePhotographedColumn, "show_date_photographed_column",
          [](S& s) -> auto& { return s.columns.datePhotographed; }
      ),
      describe(P::ShowWidthColumn, "show_width_column", [](S& s) -> auto& { return s.columns.width; }),
      describe(P::ShowHeightColumn, "show_height_column", [](S& s) -> auto& { return s.columns.height; }),
      describe(
          P::ShowOrientationColumn, "show_orientation_column", [](S& s) -> auto& { return s.columns.orientation; }
      ),
      describe(P::ShowAlbumColumn, "show_album_column", [](S& s) -> auto& { return s.columns.album; }),
      describe(P::ShowArtistColumn, "show_artist_column", [](S& s) -> auto& { return s.columns.artist; }),
      describe(P::ShowGenreColumn, "show_genre_column", [](S& s) -> auto& { return s.columns.genre; }),
      describe(
          P::ShowReleaseYearColumn, "show_release_year_column", [](S& s) -> auto& { return s.columns.releaseYear; }
      ),
      describe(P::ShowTrackColumn, "show_track_column", [](S& s) -> auto& { return s.columns.track; }),
      describe(
          P::ShowAspectRatioColumn, "show_aspect_ratio_column", [](S& s) -> auto& { return s.columns.aspectRatio; }
      ),
      describe(P::ShowColorSpaceColumn, "show_color_space_column", [](S& s) -> auto& { return s.columns.colorSpace; }),
      describe(P::ShowFrameRateColumn, "show_frame_rate_column", [](S& s) -> auto& { return s.columns.frameRate; }),
      describe(
          P::ShowPixelFormatColumn, "show_pixel_format_column", [](S& s) -> auto& { return s.columns.pixelFormat; }
      ),
      describe(P::ColumnOrder, "column_order", [](S& s) -> auto& { return s.columnOrder; }),
      describe(
          P::NameColumnWidth, luciole::kDetailsColumnWidthKeys[0], [](S& s) -> auto& { return s.columnWidths[0]; },
          {columnWidth<0>, "expected 0 (automatic) or an integer width from 160 to 16384"}
      ),
      describe(
          P::TypeColumnWidth, luciole::kDetailsColumnWidthKeys[1], [](S& s) -> auto& { return s.columnWidths[1]; },
          {columnWidth<1>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::SizeColumnWidth, luciole::kDetailsColumnWidthKeys[2], [](S& s) -> auto& { return s.columnWidths[2]; },
          {columnWidth<2>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::ModifiedColumnWidth, luciole::kDetailsColumnWidthKeys[3], [](S& s) -> auto& { return s.columnWidths[3]; },
          {columnWidth<3>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::AccessedColumnWidth, luciole::kDetailsColumnWidthKeys[4], [](S& s) -> auto& { return s.columnWidths[4]; },
          {columnWidth<4>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::CreatedColumnWidth, luciole::kDetailsColumnWidthKeys[5], [](S& s) -> auto& { return s.columnWidths[5]; },
          {columnWidth<5>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::OwnerColumnWidth, luciole::kDetailsColumnWidthKeys[6], [](S& s) -> auto& { return s.columnWidths[6]; },
          {columnWidth<6>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::GroupColumnWidth, luciole::kDetailsColumnWidthKeys[7], [](S& s) -> auto& { return s.columnWidths[7]; },
          {columnWidth<7>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::PermissionsColumnWidth, luciole::kDetailsColumnWidthKeys[8],
          [](S& s) -> auto& { return s.columnWidths[8]; }, {columnWidth<8>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::LocationColumnWidth, luciole::kDetailsColumnWidthKeys[9], [](S& s) -> auto& { return s.columnWidths[9]; },
          {columnWidth<9>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::ItemsColumnWidth, luciole::kDetailsColumnWidthKeys[10], [](S& s) -> auto& { return s.columnWidths[10]; },
          {columnWidth<10>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::DimensionsColumnWidth, luciole::kDetailsColumnWidthKeys[11],
          [](S& s) -> auto& { return s.columnWidths[11]; },
          {columnWidth<11>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::DurationColumnWidth, luciole::kDetailsColumnWidthKeys[12],
          [](S& s) -> auto& { return s.columnWidths[12]; },
          {columnWidth<12>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::BitRateColumnWidth, luciole::kDetailsColumnWidthKeys[13], [](S& s) -> auto& { return s.columnWidths[13]; },
          {columnWidth<13>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::AudioCodecColumnWidth, luciole::kDetailsColumnWidthKeys[14],
          [](S& s) -> auto& { return s.columnWidths[14]; },
          {columnWidth<14>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::VideoCodecColumnWidth, luciole::kDetailsColumnWidthKeys[15],
          [](S& s) -> auto& { return s.columnWidths[15]; },
          {columnWidth<15>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::DatePhotographedColumnWidth, luciole::kDetailsColumnWidthKeys[16],
          [](S& s) -> auto& { return s.columnWidths[16]; },
          {columnWidth<16>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::WidthColumnWidth, luciole::kDetailsColumnWidthKeys[17], [](S& s) -> auto& { return s.columnWidths[17]; },
          {columnWidth<17>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::HeightColumnWidth, luciole::kDetailsColumnWidthKeys[18], [](S& s) -> auto& { return s.columnWidths[18]; },
          {columnWidth<18>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::OrientationColumnWidth, luciole::kDetailsColumnWidthKeys[19],
          [](S& s) -> auto& { return s.columnWidths[19]; },
          {columnWidth<19>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::AlbumColumnWidth, luciole::kDetailsColumnWidthKeys[20], [](S& s) -> auto& { return s.columnWidths[20]; },
          {columnWidth<20>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::ArtistColumnWidth, luciole::kDetailsColumnWidthKeys[21], [](S& s) -> auto& { return s.columnWidths[21]; },
          {columnWidth<21>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::GenreColumnWidth, luciole::kDetailsColumnWidthKeys[22], [](S& s) -> auto& { return s.columnWidths[22]; },
          {columnWidth<22>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::ReleaseYearColumnWidth, luciole::kDetailsColumnWidthKeys[23],
          [](S& s) -> auto& { return s.columnWidths[23]; },
          {columnWidth<23>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::TrackColumnWidth, luciole::kDetailsColumnWidthKeys[24], [](S& s) -> auto& { return s.columnWidths[24]; },
          {columnWidth<24>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::AspectRatioColumnWidth, luciole::kDetailsColumnWidthKeys[25],
          [](S& s) -> auto& { return s.columnWidths[25]; },
          {columnWidth<25>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::ColorSpaceColumnWidth, luciole::kDetailsColumnWidthKeys[26],
          [](S& s) -> auto& { return s.columnWidths[26]; },
          {columnWidth<26>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::FrameRateColumnWidth, luciole::kDetailsColumnWidthKeys[27],
          [](S& s) -> auto& { return s.columnWidths[27]; },
          {columnWidth<27>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::PixelFormatColumnWidth, luciole::kDetailsColumnWidthKeys[28],
          [](S& s) -> auto& { return s.columnWidths[28]; },
          {columnWidth<28>, "expected an integer width from 64 to 2048"}
      ),
      describe(
          P::ThumbnailPolicy, "thumbnail_policy", [](S& s) -> auto& { return s.thumbnails.policy; },
          {kThumbnailPolicies}
      ),
      describe(
          P::ThumbnailMaxFileMib, "thumbnail_max_file_mib", [](S& s) -> auto& { return s.thumbnails.maxFileMiB; },
          {between<1, 1024>, "expected an integer from 1 to 1024"}
      ),
      describe(
          P::ThumbnailCacheMib, "thumbnail_cache_mib", [](S& s) -> auto& { return s.thumbnails.cacheMiB; },
          {between<16, 8192>, "expected an integer from 16 to 8192"}
      ),
      describe(P::TerminalCommand, "terminal_command", [](S& s) -> auto& { return s.terminalCommand; }),
      describe(P::RecordVisits, "record_visits", [](S& s) -> auto& { return s.recordVisits; }),
      describe(
          P::WorkbenchInstrument, "workbench_instrument", [](S& s) -> auto& { return s.workbench.instrument; },
          {kWorkbenchInstruments}
      ),
      describe(
          P::WorkbenchRibbon, "workbench_ribbon", [](S& s) -> auto& { return s.workbench.ribbon; }, {kWorkbenchRibbons}
      ),
      describe(P::WorkbenchStrips, "workbench_strips", [](S& s) -> auto& { return s.workbench.strips; }),
      describe(
          P::WorkbenchSizeBy, "workbench_size_by", [](S& s) -> auto& { return s.workbench.sizeBy; },
          {kWorkbenchMeasures}
      ),
      describe(
          P::WorkbenchColorBy, "workbench_color_by", [](S& s) -> auto& { return s.workbench.colorBy; },
          {kWorkbenchColors}
      ),
      describe(
          P::WorkbenchEmphasis, "workbench_emphasis", [](S& s) -> auto& { return s.workbench.emphasis; },
          {0.0, 1.0, "expected a number from 0 to 1"}
      ),
      describe(
          P::WorkbenchLeftWidth, "workbench_left_width", [](S& s) -> auto& { return s.workbench.leftWidth; },
          {between<0, luciole::kMaxWorkbenchPaneSize>, "expected 0 (automatic) or an integer width from 1 to 100000"}
      ),
      describe(
          P::WorkbenchInstrumentHeight, "workbench_instrument_height",
          [](S& s) -> auto& { return s.workbench.instrumentHeight; },
          {between<0, luciole::kMaxWorkbenchPaneSize>, "expected 0 (automatic) or an integer height from 1 to 100000"}
      ),
      describe(
          P::WorkbenchFlameHeight, "workbench_flame_height", [](S& s) -> auto& { return s.workbench.ribbonHeights[0]; },
          {between<0, luciole::kMaxWorkbenchPaneSize>, "expected 0 (automatic) or an integer height from 1 to 100000"}
      ),
      describe(
          P::WorkbenchFlowHeight, "workbench_flow_height", [](S& s) -> auto& { return s.workbench.ribbonHeights[1]; },
          {between<0, luciole::kMaxWorkbenchPaneSize>, "expected 0 (automatic) or an integer height from 1 to 100000"}
      ),
      describe(
          P::WorkbenchLadderHeight, "workbench_ladder_height",
          [](S& s) -> auto& { return s.workbench.ribbonHeights[2]; },
          {between<0, luciole::kMaxWorkbenchPaneSize>, "expected 0 (automatic) or an integer height from 1 to 100000"}
      ),
      describe(
          P::WorkbenchInstrumentCollapsed, "workbench_instrument_collapsed",
          [](S& s) -> auto& { return s.workbench.instrumentCollapsed; }
      ),
      describe(
          P::WorkbenchJumpCollapsed, "workbench_jump_collapsed", [](S& s) -> auto& { return s.workbench.jumpCollapsed; }
      ),
      describe(
          P::WorkbenchRibbonCollapsed, "workbench_ribbon_collapsed",
          [](S& s) -> auto& { return s.workbench.ribbonCollapsed; }
      ),
      describe(
          P::WorkbenchFirstColumnWidth, "workbench_first_column_width",
          [](S& s) -> auto& { return s.workbench.columnWidths[0]; },
          {between<luciole::kMinWorkbenchColumnWidth, luciole::kMaxWorkbenchColumnWidth>,
           "expected an integer width from 140 to 640"}
      ),
      describe(
          P::WorkbenchSecondColumnWidth, "workbench_second_column_width",
          [](S& s) -> auto& { return s.workbench.columnWidths[1]; },
          {between<luciole::kMinWorkbenchColumnWidth, luciole::kMaxWorkbenchColumnWidth>,
           "expected an integer width from 140 to 640"}
      ),
      describe(
          P::WorkbenchThirdColumnWidth, "workbench_third_column_width",
          [](S& s) -> auto& { return s.workbench.columnWidths[2]; },
          {between<luciole::kMinWorkbenchColumnWidth, luciole::kMaxWorkbenchColumnWidth>,
           "expected an integer width from 140 to 640"}
      ),
      describe(
          P::WorkbenchListWidth, "workbench_list_width", [](S& s) -> auto& { return s.workbench.listWidth; },
          {zeroOrBetween<luciole::kMinWorkbenchListWidth, luciole::kMaxWorkbenchListWidth>,
           "expected 0 (none) or an integer width from 320 to 469"}
      ),
      describe(
          P::WorkbenchStripsWidth, "workbench_strips_width", [](S& s) -> auto& { return s.workbench.stripsWidth; },
          {zeroOrBetween<luciole::kMinWorkbenchStripsWidth, luciole::kMaxWorkbenchStripsWidth>,
           "expected 0 (the default) or an integer width from 70 to 321"}
      ),
      describe(
          P::WorkbenchPreviewSize, "workbench_preview_size", [](S& s) -> auto& { return s.workbench.previewSize; },
          {[](int value) { return std::ranges::contains(luciole::kPreviewSizes, value); },
           "expected integer percent 70, 80, 90, 100, 110, 125, 150, 175, 200, 250, or 300"}
      ),
      describe(
          P::WorkbenchAudioVisualizer, "workbench_audio_visualizer",
          [](S& s) -> auto& { return s.workbench.audioVisualizer; }
      ),
      describe(
          P::WorkbenchAudioVisual, "workbench_audio_visual", [](S& s) -> auto& { return s.workbench.audioVisual; },
          {kAudioVisuals}
      ),
      describe(P::WorkbenchMediaLoop, "workbench_media_loop", [](S& s) -> auto& { return s.workbench.mediaLoop; }),
      describe(
          P::WorkbenchIncantEditor, "workbench_incant_editor", [](S& s) -> auto& { return s.workbench.incantEditor; }
      ),
      describe(
          P::WorkbenchCompleteWhileTyping, "workbench_complete_while_typing",
          [](S& s) -> auto& { return s.workbench.completeWhileTyping; }
      ),
      describe(P::WorkbenchFormatters, "workbench_formatters", [](S& s) -> auto& { return s.workbench.formatters; }),
      describe(P::WorkbenchWrapText, "workbench_wrap_text", [](S& s) -> auto& { return s.workbench.wrapText; }),
      describe(P::WorkbenchWrapCode, "workbench_wrap_code", [](S& s) -> auto& { return s.workbench.wrapCode; }),
      describe(
          P::WorkbenchShowChanges, "workbench_show_changes", [](S& s) -> auto& { return s.workbench.showChanges; }
      ),
      describe(
          P::WorkbenchDiffView, "workbench_diff_view", [](S& s) -> auto& { return s.workbench.diffView; },
          {kWorkbenchDiffViews}
      ),
      describe(
          P::WorkbenchPreviewPlace, "workbench_preview_place", [](S& s) -> auto& { return s.workbench.previewPlace; },
          {kWorkbenchPreviewPlaces}
      ),
      describe(P::OpenAsArchive, "open_as_archive", [](S& s) -> auto& { return s.openAsArchive; }),
      describe(P::Keybinds, "keybinds", [](S& s) -> auto& { return s.keybinds; }),
  };
  inline constexpr std::size_t kPreferenceCount = std::tuple_size_v<decltype(kPreferences)>;
  static_assert(kPreferenceCount == std::to_underlying(luciole::BrowserPreferenceId::Count));
  static_assert(
      []<std::size_t... I>(std::index_sequence<I...>) {
        return ((std::get<I>(kPreferences).preference.id() == static_cast<luciole::BrowserPreferenceId>(I)) && ...);
      }(std::make_index_sequence<kPreferenceCount>{}),
      "kPreferences must follow BrowserPreferenceId order"
  );

  // Calls `visit` with each descriptor index as a std::integral_constant.
  template <class Visit> void forEachPreference(Visit&& visit) {
    [&]<std::size_t... I>(std::index_sequence<I...>) {
      (visit(std::integral_constant<std::size_t, I>{}), ...);
    }(std::make_index_sequence<kPreferenceCount>{});
  }
  template <class Visit> void visitPreference(luciole::BrowserPreferenceId id, Visit&& visit) {
    forEachPreference([&](auto index) {
      if (index == std::to_underlying(id)) {
        visit(index);
      }
    });
  }

  template <class T> std::string preferenceKey(const Descriptor<T>& descriptor) {
    return std::format("browser.{}", descriptor.key); // check-i18n:ignore-line
  }
} // namespace luciole::preference_schema
