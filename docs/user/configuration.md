# Configuration reference

Every Luciole preference is a key in `config.toml`; use this page to write the file by hand or to look up a default.

## Files and precedence

Settings load in this order, later steps overriding earlier ones:

1. Built-in defaults.
2. `$XDG_CONFIG_HOME/luciole/config.toml`, your optional base configuration.
3. `$XDG_CONFIG_HOME/luciole/settings.toml`, the overrides written by [Settings](settings.md).

When `XDG_CONFIG_HOME` is unset, `~/.config` is used. Luciole never writes to `config.toml`, so Nix or another declarative tool can own it. A base edit hidden by an override takes effect after you reset that setting. Luciole does not read `/etc/xdg` or a packaged default.

Valid external changes apply automatically. Unknown keys log a warning and are ignored; Settings keeps them when it saves. Wrong types, unsupported values, an incompatible `schema_version` and invalid TOML are errors, and an invalid reload keeps the last working settings.

`schema_version` is optional; when present it must be the integer `1`. This is a valid starting file, not a required one:

```toml
schema_version = 1

[browser]
view_mode = "list"
show_hidden = false
show_preview = true
preview_width = 320
activation_mode = "double_click"
typing_mode = "search"
drop_action = "menu"
browse_archives = true
launch_check_contents = true
launch_show_in_folder = true
switch_to_new_tab = true
tabs_per_pane = true
confirm_permanent_deletion = true
confirm_drive_removal = true
restore_last_window = false
single_window = false
compact_menus = true
context_menu_icons = true
show_close_buttons = true
show_folder_in_title = true
background_opacity = 1.0
corner_radius_scale = 1.0
sort_by = "name"
group_by = "none"
directories_first = true
hidden_last = false
```

Check a file with `luciole config validate /path/to/config.toml`; it also reports unknown keys. See [Validate a file](settings.md#validate-a-file).

## Icon theme

File and folder icons follow the desktop icon theme. Switching themes or editing the active theme's SVG or PNG files refreshes icons automatically. Without desktop settings support, Luciole uses the theme named in GTK `settings.ini`.

Luciole picks the theme's drawing for the displayed size, including display scaling, so zooming can change an icon's detail as well as its size.

Themes that declare `FollowsColorScheme=true` in their `index.theme` (Breeze, Tela, Colloid and others) draw recolorable parts with the `colors.toml` palette: folders take the primary color and monochrome icons the text color. Other themes keep their own colors.

## Browser preferences

All keys belong in `[browser]`. Dimensions are logical pixels. View, zoom, sorting and grouping keys set the defaults for new pages; existing pages keep their state. Other keys apply to the whole application.

| Key | Default | Accepted values / meaning |
| --- | --- | --- |
| `view_mode` | `"list"` | `"list"`, `"grid"`, `"miller"`, `"workbench"`. File picker windows read `chooser_view_mode` instead |
| `remember_folder_views` | `false` | Sort and Grid/List changes apply to the current folder only and are remembered for it; file picker windows keep their own. See [per-folder view and sort](views.md#remember-a-view-per-folder) |
| `grid_icon_size` | `96` | `32`, `48`, `64`, `80`, `96`, `128`, `160`, `192`, `256` |
| `list_icon_size` | `0` | `0` uses the default size, `32`; or `16`, `20`, `24`, `28`, `32`, `40`, `48`, `64`. Rows grow with the icon |
| `miller_icon_size` | `0` | Columns view icon size: `0` uses the density's size (`20` compact, `28` comfortable); otherwise the values of `list_icon_size` |
| `density` | `"compact"` | `"compact"`, `"comfortable"` |
| `filename_truncation` | `"middle"` | `"middle"` keeps both ends of long names; `"end"` keeps the beginning. Grid keeps two-line wrapping |
| `date_format` | `"iso"` | `"iso"` (`2026-12-03 19:34`), `"friendly"` (`Today, 05:05`, `Yesterday, 19:34`, `Nov 10, 07:15`, `Aug 9, 2025`), or `"relative"` (`5 minutes ago`, `Yesterday`, `3 weeks ago`) in file lists, Grid captions and archives. Tooltips, Properties, Preview and transfer conflict dialogs keep exact dates |
| `time_format` | `"24h"` | `"24h"` (`19:34`) or `"12h"` (`7:34 PM`) clock for file timestamps across views, tooltips, Properties, Preview and conflict dialogs |
| `show_size_caption` | `false` | Size caption in Grid view |
| `show_type_caption` | `false` | Type caption in Grid view |
| `show_modified_caption` | `false` | Modified-time caption in Grid view |
| `show_emblems` | `true` | File emblems |
| `selection_gutters` | `true` | Keep visible gaps between adjacent selected tiles; disable for one connected selection block |
| `thumbnail_checkerboard` | `true` | Checkerboard behind transparent areas of image and SVG thumbnails |
| `show_file_tooltips` | `true` | Name, type, size and modified date when hovering files in the views; in Workbench also the names in the columns ahead. Applies live |
| `show_hidden` | `false` | Hidden entries |
| `show_backups` | `true` | Non-directory backup names ending in `~` |
| `always_show_tab_bar` | `true` | Keep the tab bar visible in panes with a single tab |
| `center_tabs` | `false` | Group tabs in the middle of each tab bar |
| `always_show_status_bar` | `false` | Keep the status bar visible when idle, showing item count and free space |
| `compact_menus` | `true` | Use shorter context menu rows with caption-size text; disabling adds padding and uses body-size text |
| `context_menu_icons` | `true` | Show action icons at the start of context menu rows; disabling removes the icon column only |
| `show_close_buttons` | `true` | Show close buttons on tabs, dialogs, panes, the preview and archives. Window controls, `Escape` and Close/Cancel still work when hidden |
| `show_sidebar_button` | `true` | Show the sidebar button in the toolbar; the main menu and its shortcut still toggle the sidebar |
| `show_parent_button` | `true` | Show the parent folder button in the toolbar; `Alt+Up` and the breadcrumbs still go up |
| `show_search_field` | `true` | Keep the search/filter field visible in the toolbar; when hidden, `Ctrl+F`, Search Files and direct typing still reveal it while active |
| `show_new_folder_button` | `true` | Show the New Folder button in the toolbar; file pickers always show it, and `Ctrl+Shift+N` and the folder background menu still create folders |
| `show_sort_button` | `true` | Show the sort button in the toolbar; the main menu and the folder background menu still sort |
| `show_view_switch` | `true` | Show the Grid/List/Columns/Workbench switch in the toolbar; the main menu and `Ctrl+1` to `Ctrl+4` still switch views |
| `operations_button` | `"always"` | Show the File Operations button `"always"`, `"busy"` (while a job runs or a failed one is listed) or `"never"`; the main menu still opens File Operations |
| `toolbar_order` | default order | Toolbar items left to right, from `"sidebar"`, `"back"`, `"forward"`, `"parent"`, `"location"`, `"search"`, `"new_folder"`, `"empty_trash"`, `"sort"`, `"view"`, `"operations"` and `"menu"`; omitted ones follow in that order. `empty_trash` shows only in Trash |
| `reduce_animations` | `false` | Skip animated transitions (entries fading in, smooth scrolling, the sidebar drawer). Applies live |
| `use_ssd` | `true` | Let the compositor draw the title bar and borders when it supports them; disable to always draw Luciole's own. Open windows switch live |
| `show_folder_in_title` | `true` | Title each browser window after the folder its active pane shows (`Downloads - Luciole`); disable to title every window `Luciole`. File picker windows keep their own title. Open windows switch live |
| `color_scheme` | `"auto"` | `"auto"` uses Noctalia's current palette from `colors.toml`; without that file it follows the desktop's GTK 4 colors when they are usable (see below), and otherwise uses the built-in dark palette; `"dark"` and `"light"` use that variant, or the built-in dark or light palette when the file has none. Applies live |
| `background_opacity` | `1.0` | `0` (clear) to `1` (opaque) for the window background; menus and dialogs stay opaque |
| `corner_radius_scale` | `1.0` | `0` (square) to `2` (extra rounded), scaling every corner radius. Applies live |
| `activation_mode` | `"double_click"` | `"single_click"`, `"double_click"` |
| `typing_mode` | `"search"` | `"search"` searches filenames recursively; `"filter"` filters the current folder only; `"typeahead"` selects names |
| `drop_action` | `"menu"` | Drop without a modifier: `"menu"` opens a menu at the pointer, `"copy"` copies, `"move"` moves. `Ctrl`, `Shift` and `Alt` take priority; Trash, items from Trash and non-native folders keep fixed behavior |
| `always_show_full_path` | `false` | Show the current folder's absolute path or location URI in an editable field. Applies live |
| `single_click_location_edit` | `false` | When breadcrumbs are shown, edit the path with a single click on the current breadcrumb or unused space |
| `browse_archives` | `true` | Open browses supported archives in Luciole; `false` opens them in the default application, archive-like files included, whatever `open_as_archive` lists. **Browse Archive** stays in the context menu |
| `archive_format` | `"zip"` | `"zip"`, `"tar"`, `"tar_gzip"`, `"tar_bzip2"`, `"tar_zstd"`, `"tar_xz"` or `"seven_zip"`; the Compress dialog's starting format |
| `archive_compression_level` | `"balanced"` | `"fast"`, `"balanced"` or `"maximum"`; the Compress dialog's starting preset |
| `launch_check_contents` | `true` | A file handed to Luciole at start, such as from another application or the command line, is typed by its contents, so a ZIP named `package.xdc` opens in the archive browser. `false` goes by the file name alone and opens a folder without any wait |
| `launch_show_in_folder` | `true` | A file handed to Luciole at start opens its folder with the file selected. Archives open in the archive browser only as `browse_archives` and `open_as_archive` allow. `false` browses every archive found and opens any other file as given. With `launch_check_contents = false`, a file whose name is not an archive's opens as given in either case |
| `confirm_permanent_deletion` | `true` | Ask before permanently deleting, including `Shift+Delete` and selections in Trash; Empty Trash and unavailable-Trash selections always ask |
| `confirm_drive_removal` | `true` | Ask before Safely Remove, Eject or Unmount from the sidebar or its context menu |
| `show_permanent_deletion` | `false` | Also show Delete Permanently where Move to Trash is available; unavailable-Trash selections always offer Delete Permanently |
| `open_as_archive` | the types the system reports as plain archives: `ear`, `aar`, `apks`, `xapk`, `vsix`, `nupkg`, `whl`, `egg`, `ipa`, `crate`, `gem`, `usdz`, `mcpack`, `mcworld`, `mcaddon`, `mctemplate`, `pk3`, `pk4`, `love`, `sb3` | Archive-like file types that open in the archive browser instead of their default application: an array of type names, each a file suffix without the dot, such as `["jar", "apk", "epub"]`. A list replaces the default entirely, so `[]` opens none of them in the archive browser. It has no effect while `browse_archives` is `false`. An unknown name, or one in another letter case, invalidates the setting. Browse Archive, Extract Here and Extract To are in the context menu of these files whatever the list says. The names are listed under [archive-like files](archives.md#open-archive-like-files); Settings → Archive-Like Files has a switch for each |
| `switch_to_new_tab` | `true` | Switch to a folder opened in a new tab; disable to keep browsing the current tab |
| `tabs_per_pane` | `true` | Give each split pane its own tabs. Set to `false` to [split individual tabs](tabs-and-windows.md#choose-how-tabs-and-split-view-work-together) |
| `restore_last_window` | `false` | [Restore tabs and split panes](tabs-and-windows.md#restore-tabs) from the last closed window or the latest recovery save |
| `single_window` | `false` | Keep one window. Running `luciole` alone raises it. Launches with a path, FileManager1 show-items requests, New Window and `--new-window` open tabs. Tab-moving entries leave the menus. |
| `terminal_command` | `""` | Terminal command with optional arguments, for example `"foot"`; empty uses `$TERMINAL`, then automatic discovery. See [Opening files](opening-files.md) |
| `record_visits` | `true` | Count how often and how recently folders are entered and files are opened, for the Workbench visits measure. Off, nothing is recorded or written and every visit count reads as zero; counts already saved stay on disk. Off, the editor also neither keeps where you left a file nor goes back there. File picker windows never record |
| `sort_by` | `"name"` | `"name"` or any [list column](#list-columns) name from `column_order`, including media columns |
| `group_by` | `"none"` | `"none"`, `"type"`, `"modified"`; List/Grid headings, with sorting inside each group. Follows optional per-folder saving; Columns and file pickers stay ungrouped |
| `sort_descending` | `false` | Reverse sort direction |
| `directories_first` | `true` | Group folders, and links to local folders, before files |
| `hidden_last` | `false` | Sort shown hidden items after visible ones; `directories_first` applies within each group |
| `show_sidebar` | `true` | Show the docked sidebar in wide windows; narrow windows use a temporary drawer |
| `sidebar_width` | `206` | Integer `160` through `400` |
| `sidebar_tree` | `false` | Sidebar folder tree |
| `show_drives` | `true` | Show drives, removable devices and network shares in the sidebar |
| `show_network` | `true` | Show Network in the sidebar |
| `show_recent` | `true` | Show Recent in the sidebar when the system can list recent files. See [Recent](recent.md) |
| `remember_recent` | `true` | Add files opened or picked in Luciole to the shared recent files list |
| `expandable_folders` | `false` | Expand folders within List view |
| `calculate_folder_sizes` | `true` | Calculate folder sizes in the background for the List view Size column, sorting by Size and the preview's Contents row, and when Properties opens; `false` leaves them empty and Properties shows **Calculate** |
| `folder_size_limit` | `1000000` | Items counted per folder for the Size column and preview while `calculate_folder_sizes` is on: `10000`, `100000`, `1000000`, `10000000`, or `0` for no limit. Larger folders show a partial size marked `≥`. Workbench lists every entry directly in the open folder and applies the limit to what lies below those entries, so a folder with a very large number of direct subfolders takes memory and time in proportion, whatever the limit |
| `disk_usage_limit` | `2000000` | Items one [Disk Usage](disk-usage.md) scan covers: `10000`, `100000`, `1000000`, `2000000`, `10000000`, or `0` for no limit. A larger folder shows a partial result, and every scanned item stays in memory while the view is open |
| `show_preview` | `true` | Show the side preview when space permits |
| `chooser_show_preview` | `false` | Show the side preview in file picker windows; toggling it there changes only this key |
| `chooser_start_folder` | `"home"` | `"home"`, `"last"`: where a file picker opens when the application suggests no folder. `"last"` reopens the folder of the last accepted pick; a suggested folder always wins |
| `chooser_view_mode` | `"list"` | `"list"`, `"grid"`, `"miller"` (`"workbench"` is refused); kept apart from `view_mode`. In Columns, a selected folder is what a folder picker returns and where a save goes |
| `chooser_sort_by`, `chooser_sort_descending`, `chooser_directories_first`, `chooser_hidden_last` | as `sort_by` and its companions | Sorting of file picker windows, kept apart from the browser's |
| `chooser_show_hidden` | `false` | Show hidden items in file picker windows |
| `chooser_grid_icon_size`, `chooser_list_icon_size` | as `grid_icon_size`, `list_icon_size` | Zoom of file picker windows, kept apart from the browser's |
| `preview_width` | `320` | Integer `208` through `800` |
| `miller_column_width` | `260` | Preferred column width, integer `180` through `800`; individual columns can keep their own width |
| `miller_show_parents` | `true` | Include parent folders when entering Column view |

### List columns

Name is always present. Type, Size and Modified are visible by default. Accessed, Created, Owner, Group, Permissions, Location, Items and the media columns are optional and hidden by default.

Visibility keys are `show_type_column`, `show_size_column`, `show_modified_column`, `show_accessed_column`, `show_created_column`, `show_owner_column`, `show_group_column`, `show_permissions_column`, `show_location_column`, `show_items_column`, `show_dimensions_column`, `show_duration_column`, `show_bit_rate_column`, `show_audio_codec_column`, `show_video_codec_column`, `show_date_photographed_column`, `show_width_column`, `show_height_column`, `show_orientation_column`, `show_album_column`, `show_artist_column`, `show_genre_column`, `show_release_year_column`, `show_track_column`, `show_aspect_ratio_column`, `show_color_space_column`, `show_frame_rate_column` and `show_pixel_format_column`.

`column_order` lists unique column names. It must include `"type"`, `"size"` and `"modified"`; the optional names are `"accessed"`, `"created"`, `"owner"`, `"group"`, `"permissions"`, `"location"`, `"items"`, `"dimensions"`, `"duration"`, `"bit_rate"`, `"audio_codec"`, `"video_codec"`, `"date_photographed"`, `"width"`, `"height"`, `"orientation"`, `"album"`, `"artist"`, `"genre"`, `"release_year"`, `"track"`, `"aspect_ratio"`, `"color_space"`, `"frame_rate"` and `"pixel_format"`, and omitted ones are appended in that order. Name is not an entry.

| Key | Default |
| --- | --- |
| `name_column_width` | `0` (automatic) |
| `type_column_width` | `152` |
| `size_column_width` | `118` |
| `modified_column_width` | `156` |
| `accessed_column_width` | `156` |
| `created_column_width` | `156` |
| `owner_column_width` | `128` |
| `group_column_width` | `128` |
| `permissions_column_width` | `112` |
| `location_column_width` | `260` |
| `items_column_width` | `96` |
| `dimensions_column_width` | `128` |
| `duration_column_width` | `112` |
| `bit_rate_column_width` | `112` |
| `audio_codec_column_width` | `120` |
| `video_codec_column_width` | `120` |
| `date_photographed_column_width` | `156` |
| `width_column_width` | `96` |
| `height_column_width` | `96` |
| `orientation_column_width` | `152` |
| `album_column_width` | `148` |
| `artist_column_width` | `132` |
| `genre_column_width` | `120` |
| `release_year_column_width` | `96` |
| `track_column_width` | `80` |
| `aspect_ratio_column_width` | `104` |
| `color_space_column_width` | `112` |
| `frame_rate_column_width` | `104` |
| `pixel_format_column_width` | `120` |

Name accepts `0` for automatic sizing or an integer from `160` through `16384`. Other widths accept integers from `64` through `2048`.

### Workbench

| Key | Default | Accepted values / meaning |
| --- | --- | --- |
| `workbench_instrument` | `"nest"` | `"nest"`, `"iris"`, `"atlas"`: the part above Jump Ahead in the left column |
| `workbench_ribbon` | `"flame"` | `"flame"`, `"flow"`, `"ladder"`: the part above the list |
| `workbench_strips` | `true` | Ancestor Strips beside the list |
| `workbench_size_by` | `"size"` | What sizes shapes and orders entries: `"size"` (bytes), `"files"` (files below), `"items"` (direct entries), `"modified"` (recent changes weigh more), `"visits"`, `"equal"` |
| `workbench_color_by` | `"type"` | `"type"`, `"size"`, `"visits"`, `"modified"` (the newest change is at the top of the ramp) |
| `workbench_emphasis` | `0.5` | Number from `0` to `1`; every weight is raised to this power, so `0` makes all entries equal and `1` keeps true proportion; it shapes the pictures only, not the percentages in the tooltips |
| `workbench_audio_visualizer` | `true` | A sound file in the preview shows a visual while it plays |
| `workbench_preview_place` | `"jump_ahead_when_narrow"` | Where a file's preview is shown. `"jump_ahead_when_narrow"`: in its column, and in the place of Jump Ahead when no column has room for it, as in a small window or at a high output scale. `"jump_ahead_always"`: in the place of Jump Ahead at every window size, with no preview column. `"hidden_when_narrow"`: in its column, and not shown when no column has room |
| `workbench_media_loop` | `false` | A video or sound file in the preview plays again from the start when it ends |
| `workbench_audio_visual` | `"cosmic-peanut"` | `"cosmic-peanut"`, `"pulsar"`, `"bars"`, `"orbit"`, `"halo"`, `"radar"`, `"eclipse"`, `"dark-sun"`, `"stargate"`: the visual it shows |
| `workbench_incant_editor` | `false` | Text files are edited in the Incant editor, whose engine is the separate program `incant-engine`, built and installed with Luciole when cargo is there ([Building from source](building.md#the-incant-engine)). Luciole looks for it at the path in the environment variable `INCANT_ENGINE`, then beside its own executable, then in its `libexec/luciole` folder. Without it, or when it does not start, text files open in the built-in editor and the log says why; when it is not found, Settings says so as well. The engine runs only while a file is edited, with about 2 to 4 MB of memory for a normal file. Off, every file opens in the built-in editor and Luciole does not start the engine for editing; opening Settings only looks whether it is there |
| `workbench_complete_while_typing` | `false` | The Incant editor offers names after a pause in typing one, without Ctrl+Space. Off, nothing is asked of the engine for it and no timer runs |
| `workbench_formatters` | `[]` | Programs of yours that format texts in the Incant editor; see [Formatters](#formatters) |
| `workbench_wrap_text` | `true` | The Incant editor wraps lines that are longer than its pane in Markdown and plain text files. The file keeps its lines as they are. With an `incant-engine` that cannot do it, lines stay whole |
| `workbench_wrap_code` | `false` | The same in every other file it opens |
| `workbench_show_changes` | `true` | The preview offers what changed in a file of a git repository since the last commit, and the Incant editor marks the changed lines. For each text file it shows, it asks `git` once; the engine runs only while changes are shown or a file is edited, with about 2 to 4 MB of memory for a normal file. Off, there is no button and no mark, and neither program is looked for or started for it |
| `workbench_diff_view` | `"inline"` | `"inline"`, `"side-by-side"`: how the preview shows what changed in a file since the last commit |

Settings → Views → Workbench sets these keys as Instrument, Ribbon, Ancestor Strips, Size by, Color by, Emphasis, Preview Placement (Jump Ahead if narrow, Always Jump Ahead, or Hide if narrow), Audio Visualizer, Incant Editor, Names While Typing, Wrap Text, Wrap Code, Show Changes, Changes View and Visual, and `record_visits` as Record Visits. Its Clear Visit History button forgets every saved and unsaved visit count and where edited files were left; a visit file that cannot be rewritten keeps its counts. When clearing ends, a problem the clear met, if there is one, is shown at the top of Settings; a clear that succeeds shows none. `workbench_formatters` is set in the file only.

#### Formatters

```toml
[[browser.workbench_formatters]]
files = ["*.py", "SConstruct"]
command = ["black", "-q", "--stdin-filename", "{file}", "-"]

[[browser.workbench_formatters]]
files = ["*.ts", "*.tsx"]
command = ["prettier", "--stdin-filepath", "{file}"]
on_save = true
```

The first entry with a fitting name in `files` counts; `*` stands for any text and `?` for one character, or for one byte where a name is not UTF-8. Names are compared without their folder, so a pattern with a `/` fits nothing, and `{` and `[` stand for themselves: write `["*.ts", "*.tsx"]` and not `["*.{ts,tsx}"]`. Luciole takes such patterns and warns of them on standard error as it reads the settings, and `luciole config validate` does too. `command` is the program and its arguments, in which `{file}` stands for the file's path. The program is a name that is looked for in `PATH`, or an absolute path. It reads the text on its standard input and writes the formatted text to its standard output, and must not write the file itself: Luciole does that, with its checks. Many formatters change the file unless an argument says otherwise. The program is started directly, without a shell, in the file's folder, only by the Format command and, with `on_save`, by a save.

It may take 10 seconds and write 32 MiB. When it ends or goes past a limit, or the editor closes, it and what it started are ended. A process that it put into a session or process group of its own (`setsid`, a daemon) runs on; the text counts without waiting for that one. When Luciole is killed or crashes, the program ends with it, but what the program started may run on.

What a program prints with success is taken for the formatted text. A save therefore leaves the formatter out, and the edit bar says so, when under 10% of the different words of the text are still in the output and the text has at least 20 of them, as with a program that prints only a message. In a shorter text that is not noticed, and neither is an output that holds words of the text without being it: a printed diff, a complaint that quotes some of the lines, the first third of the text, or a list of its words. Give the arguments that make the program print the whole text and nothing else. The Format command takes such an output, as Ctrl+Z brings the text back.

Luciole never takes a command from a file of a project. Many formatters read a configuration in the project, though, and some of them run code from there: use `on_save` for those only in projects you trust.

Pane sizes are logical pixels including the pane header. A size of `0` follows the window; a saved size that does not fit the window is reduced when the panes are laid out, and the saved value is kept.

Workbench writes these keys itself: a size when you let go of its divider, a collapsed flag when the pane collapses or opens, and all of them when you press Reset layout. Its header switches write `workbench_instrument` and `workbench_ribbon`, the size controls of its preview write `workbench_preview_size`, which Reset layout leaves as it is, the visualizer and visual buttons of a sound file write `workbench_audio_visualizer` and `workbench_audio_visual`, the loop button of a video or sound file writes `workbench_media_loop`, and Wrap Long Lines in the Incant editor's menu writes `workbench_wrap_text` or `workbench_wrap_code`. Whether the instrument covers the view is not saved.

| Key | Default | Accepted values / meaning |
| --- | --- | --- |
| `workbench_left_width` | `0` | `0` (automatic) or an integer from `1` through `100000` |
| `workbench_instrument_height` | `0` | `0` (automatic) or an integer from `1` through `100000` |
| `workbench_flame_height` | `0` | `0` (the ribbon's preferred height) or an integer from `1` through `100000` |
| `workbench_flow_height` | `0` | Same as `workbench_flame_height`; each ribbon keeps its own height |
| `workbench_ladder_height` | `0` | Same as `workbench_flame_height` |
| `workbench_instrument_collapsed` | `false` | Collapse the instrument |
| `workbench_jump_collapsed` | `false` | Collapse Jump Ahead |
| `workbench_ribbon_collapsed` | `false` | Collapse the ribbon |
| `workbench_first_column_width` | `260` | Integer `140` through `640` |
| `workbench_second_column_width` | `190` | Integer `140` through `640` |
| `workbench_third_column_width` | `140` | Integer `140` through `640` |
| `workbench_list_width` | `0` | `0` (none) or an integer `320` through `469`: the narrower list width a second column ahead may leave, below the default `470` |
| `workbench_strips_width` | `0` | `0` (the default, `153`) or an integer `70` through `321`: the width of the ancestor strips pane in pixels at the default font size; the pane draws it larger at a larger system font size |
| `workbench_preview_size` | `100` | `70`, `80`, `90`, `100`, `110`, `125`, `150`, `175`, `200`, `250` or `300`: the size in percent of every preview's content |

### Thumbnails

| Key | Default | Accepted values |
| --- | --- | --- |
| `thumbnail_policy` | `"local"` | `"never"`, `"local"`, `"all"` |
| `thumbnail_max_file_mib` | `64` | Thumbnail source limit, integer `1` through `1024`; does not limit video or audio files |
| `thumbnail_cache_mib` | `1024` | Integer `16` through `8192`; bounds the whole shared cache, oldest thumbnails pruned first |

`"local"` skips network shares and FUSE mounts without a local disk, such as rclone, sshfs and gocryptfs. To get thumbnails on mounted shares such as `/mnt/media`, choose **Settings → Thumbnails → Show Thumbnails → All Locations**. Locations without a filesystem path stay cache-only; Luciole never downloads whole remote files for thumbnails.

The size limit applies to image and PDF sources only. There is no pixel limit: the decoder's memory, CPU time and output limits decide, which admits phone photos up to about 200 megapixels. A video with an embedded cover image, such as one downloaded with `yt-dlp --embed-thumbnail`, shows that cover instead of a frame from the video. With `ffmpegthumbnailer` installed, new video thumbnails get its filmstrip edges; without it they stay plain. Transparent areas in file thumbnails show a checkerboard unless `thumbnail_checkerboard` is off. Settings can inspect and clear the cache, and existing shared thumbnails are reused.

## Language

Luciole shows its text in the language named by `LC_ALL`, `LC_MESSAGES` or `LANG`, the first one set. Text without a translation in that language shows in English.

## Other writable data

- **Pinned folders:** `$XDG_CONFIG_HOME/gtk-3.0/bookmarks`, default `~/.config/gtk-3.0/bookmarks`. Each line holds a URI and an optional label. See [Pin a folder](sidebar.md#pin-a-folder).
- **Sidebar layout and last window:** `$XDG_STATE_HOME/luciole/state.toml`, default `~/.local/state/luciole/state.toml`. It holds the built-in Places layout, separators and headings, custom pin icons, the tabs of the last window and the last file picker folder. Icons exist only here.
- **Per-folder view and sort:** `$XDG_STATE_HOME/luciole/folder_views.toml`. Luciole keeps the 4096 most recently changed folders.
- **Where edited files were left:** `$XDG_STATE_HOME/luciole/text_places.toml`, default `~/.local/state/luciole/text_places.toml`, readable only by you. The line and column of the 200 files edited last, written when a file is closed. Set `browser.record_visits = false` to stop it. Settings → Views → Workbench → Clear Visit History deletes the file.
- **Visit counts:** `$XDG_STATE_HOME/luciole/visits/`, default `~/.local/state/luciole/visits/`, as private files readable only by you. Each location keeps how many times it was entered or opened and when last. A folder counts once it has loaded; a folder that fails to open, a refresh, a duplicated tab or split pane, a new tab or window showing the current folder, and the tabs restored by `restore_last_window` do not count. Locations are spread over 32 files of at most 625 locations each, so at most 20,000 are kept; when a file is full, its least recently visited locations are forgotten. Locations with passwords, queries or fragments are never recorded. A damaged visit file is reported as a warning and its counts start again from zero. A visit file in a format this version of Luciole does not read is left for the version that wrote it, and its locations are not counted here. A visit file larger than 256 KiB or replaced by a link is reported as a warning on every write and left as it is until you remove it while Luciole is closed. Set `browser.record_visits = false` to stop recording; delete the folder while Luciole is closed to forget every count.
- **Thumbnails:** the shared `$XDG_CACHE_HOME/thumbnails/` cache, default `~/.cache/thumbnails/`.
- **Custom actions:** the [scripts directory](scripts.md).
- **Recent files:** the shared `$XDG_DATA_HOME/recently-used.xbel`, default `~/.local/share/recently-used.xbel`. Luciole adds opened files and edits it when you remove or clear items. See [Recent](recent.md).
- **Palette:** an optional `colors.toml` beside the settings files, written by Noctalia's template or by hand. See [Theming](theming.md) for setup and [Packaging](../../PACKAGING.md#configuration-and-writable-data) for ownership and installation. Without a `colors.toml`, Luciole follows the desktop's GTK 4 colors.

Pinned folders are shared with GTK applications and file dialogs, and Luciole refuses to edit a read-only or symlinked bookmarks file.

Text follows the system font: family and size come from GNOME's `font-name` setting, or `gtk-font-name` in `~/.config/gtk-3.0/settings.ini` (then `gtk-4.0`). Without either, Luciole uses `sans-serif` at 14 px. Large Text (`text-scaling-factor`) multiplies the size, and open windows update live. Icons keep their size.
