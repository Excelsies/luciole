# Views and selection

Choose how a folder is shown, sorted and selected.

## Choose a view

Use the toolbar or main menu to pick a view.

![Grid view with thumbnails](assets/views-grid.webp)

| View | Shortcut | Shows |
| --- | --- | --- |
| Grid | `Ctrl+1` | Icons or thumbnails in tiles |
| List | `Ctrl+2` | One row per item with detail columns |
| Columns | `Ctrl+3` | Successive folder levels side by side |
| Workbench | `Ctrl+4` | The folder with what lies below it, see [Workbench](workbench.md) |

![List view with detail columns](assets/views-list.webp)

`Ctrl+1` to `Ctrl+3` also work while typing in the search field or location bar. `Ctrl+4` does nothing there, because the Workbench takes the focus and a path being typed would be lost; leave the field first. File picker windows offer Grid, List and Columns, not Workbench.

Your choices become defaults for new pages; existing tabs and panes keep their own state. **Settings → Appearance → Reduce Animations** turns off fade-ins and other transitions.

## Zoom

`Ctrl`+wheel, `Ctrl+Plus` and `Ctrl+Minus` change the icon size in every view. `Ctrl+0` resets it. Each view keeps its own size, except Workbench, which resizes its rows with List view's size: the wheel works over the list, a column ahead or Jump Ahead.

Grid filenames wrap to two lines. Tiles grow vertically with the system font so filenames and enabled captions stay inside their selection and hover highlights.

## Browse in columns

Selecting a folder reveals its child column; selecting another folder replaces that branch. Drag the dividers to resize columns.

![Columns view showing three folder levels](assets/views-columns.webp)

`Right` or `Enter` moves into the selected folder with its first item selected. `Left`, `Backspace` or `Alt+Up` moves back to the parent column; in the first column it adds the parent folder's column in front. Back and Forward retrace the folders you opened, including ones opened by selecting them in a column. **Settings → Views → Show Parent Folders** is on by default: columns then start at the nearest folder in Places, such as Home, or at the drive it is on. Turn it off to start at the current folder alone. Columns keep their width; a short chain leaves empty space after the last column.

The current folder is the deepest open column. The location bar and tab title show it, and New Folder, New File, Paste, Open Terminal Here, Copy Path and Pin go into it; the new item dialogs show its path under their title. Right-clicking the empty part of a column closes the columns after it, so its menu works on that column's folder.

## Sort items

List headers sort by their column. Grid uses the toolbar's **Sort** menu, and the background right-click menu also offers **Sort**. Changing the order shows its start, and selected items stay selected.

Shown hidden items sort among visible ones by default. **Hidden Last**, in the **Sort** menu and Settings, puts them after the visible ones; **Folders First** then applies within each group.

**Size** orders folders by the size of everything inside them, in every view. Luciole counts it in the background on local drives while **Calculate Folder Sizes** is on, and a folder still being counted sorts after the others until its size is known. The order settles a moment after sizes arrive (within about a quarter of a second). Network folders and links to folders are not counted. With the setting off, folders are ordered by name instead. **Items** orders folders by how many items they hold; files have no count and come after the folders in both directions.

## Group items

Choose **Group By → Type** or **Date Modified** from the main menu or the folder background menu. The toolbar's **Sort** menu offers the same choices. **None**, the default, turns grouping off. Grouping works in List, Grid and the Workbench list; each group has a Tertiary-colored label and a neutral separator. Groups cannot be collapsed or selected as a whole.

Sorting still orders the files inside each group. Type groups use the same descriptions as the **Type** column, such as **PNG image** and **PDF document**. With **Folders First**, the folder group comes first; other type groups follow their labels alphabetically. Files awaiting their type appear under **Loading Metadata** and move when details arrive.

Date groups run from **Future**, **Today** and **Yesterday** through earlier this week, last week, earlier this month, last month and older files. Weeks begin on Monday, and days follow your local timezone. Missing dates appear last under **Unknown Date**. Date headings update across midnight while the folder stays open. Empty groups disappear when you filter.

Expanded list folders keep their children in the parent's group. In Workbench the headings sit between the list's rows; the columns ahead and Jump Ahead list their rows without headings. Columns view keeps its ordinary layout. Grouping follows the same defaults and optional per-folder saving as sorting.

## Choose list columns

**Settings → List Columns** controls which columns show and their order. Extra columns include accessed and created time, owner, group, permissions, location and items. Missing metadata shows as unavailable.

Media columns add Dimensions, Width, Height, Orientation and Date Photographed for images; Duration, Bit Rate, codecs, Album, Artist, Genre, Release Year and Track for audio and video; and Aspect Ratio, Color Space, Frame Rate and Pixel Format for video, grouped in the header menu under Image, Audio and Video. Right-click a column header, or press the menu key while it is focused, to show or hide columns and to move or reset them.

Click a media column header to sort by it. In the toolbar and main menu, **Sort** groups media fields under **Image**, **Audio** and **Video**. Right-click the folder background and choose **Sort** to see them in one list. Under such a sort the folders Workbench shows ahead of the list stay in name order, and no file is read for them.

Media columns read each file itself. A file whose type does not say video or audio but whose name does, as for the preview, is read too, Bink 2 videos among them. Folders, links, images over 64 MiB, remote locations and network filesystems leave the cell blank. Search results carry the facts their folder's listing already probed and leave the cell blank otherwise.

Folders show their recursive size in the **Size** column, computed in the background. The cell stays blank until the calculation finishes, and `≥` marks a partial result. Network folders stay blank. **Calculate Folder Sizes** in Settings turns this off. **Folder Size Limit**, below it, sets how many items are counted per folder, here and in the preview; larger folders show a partial size. The limit counts the way Workbench counts it, below the open folder's own entries, as described further down. **No Limit** always gives the exact size but costs more CPU on very large folders.

The Size cells of List, sorting by Size, the preview, Properties and Workbench answer from one measure of the open folder, so a folder is read once and shows one number in every view. A folder the measure left unfinished, a mount point and a folder the measure does not record are read on their own, once each. When the open folder is measured again (Refresh with F5, in List too, or in Workbench), the cells ask again and keep the old number until the new one arrives; Refresh while the folder is being measured is followed by one more measure, since the first may have read the folder before the change. In a folder with more than 512 subfolders the rows of the subfolders the measure has finished show their sizes while it runs, and the others when it ends. Two windows or tabs on folders too large for the sizes the application keeps in memory do not measure each other's folders again and again: the rows of a folder whose measure was dropped are read one by one, as in a plain count.

In Workbench the folder rows' Size cell shows the size Workbench measures for that folder, with no second walk of the list's own: it stays blank until the first count, “≥” marks a folder still being measured or cut short after it was counted, and a folder on another filesystem or in a non-local location stays blank. List counts the same way, and so does the preview. Workbench lists every entry directly inside the open folder, however many there are, and applies the limit to what lies below those entries: a folder with more entries than the limit still gets a size for each of its unfinished subfolders, as described below. A folder with a very large number of direct subfolders takes memory and time in proportion to that number, whatever the limit. A subfolder is measured the same way, with its own entries all listed and the limit applied below them. A subfolder that is itself a mount point is not scanned in Workbench. Changing the limit in Settings drops the sizes Workbench has and measures the open folder again.

Workbench shows its own sizes whether or not **Calculate Folder Sizes** is on: turning the setting off stops the background walks of List, Grid, Columns, the preview and Properties, and leaves the Workbench cells and pictures as they are. With the setting on, sorting by **Size** orders folders by their recursive size in every view, Workbench included, using the measure of the open folder. With the setting off, and in the columns ahead of Workbench, no size is counted for sorting, so folders keep their order by name.

The numbers differ by tool, so the same folder can read three ways:

- **List, Grid, Columns, the preview, Properties and Workbench** add up the sizes of the files below the folder up to the Folder Size Limit, and count a hard-linked file once in each folder that holds a name of it, as `du` does. Properties of a folder the limit cut is the exception: it counts the folder in full, exact where the cells show `≥`, and counts every name of a hard-linked file.
- **[Disk Usage](disk-usage.md)** adds up the disk blocks the files occupy, counting a hard-linked file once, up to the Disk Usage Limit. A sparse file counts less than its length and a small file counts a whole block, so the number is usually larger.

None of the three enters another filesystem. In Workbench a folder with another filesystem somewhere inside it shows its size plain, since the size is exact for the folder's own filesystem, and its tooltip says that another filesystem inside it is not counted; the mount point itself is not measured and its tooltip says it is on another filesystem.

When the measure of the open folder runs out of its entry limit, which counts what lies below the folder's own entries, before it has finished some of its subfolders, whether it never reached them or was inside them, those are measured one by one afterwards, each with the Folder Size Limit as its own limit, and their rows fill in a little later, reading “≥” what the first measure counted in them until then; a subfolder that runs out of its own limit keeps “≥”. This second pass takes the unfinished subfolders by name, 1,000 at a time, and goes on with the next 1,000 by itself until none is left, so a folder with any number of subfolders ends with a size for each; it has no total of its own: each subfolder is measured alone under the same limit a folder row's own size gets, and one that changed while it was measured is measured a second time. It stops when you leave the folder or refresh; stepping into a subfolder and back continues it from the subfolders still unfinished. Only subfolders beyond the 100,000 the folder keeps by name are not measured: the pictures count them in their remainder piece, and the folder reads “≥”. A subfolder measured this way shows the folders inside it in the pictures, as if the first measure had entered it. In a very large folder the pictures stop showing the folders inside the later subfolders and draw each as one piece.

A file with several hard links counts once in each folder that holds a name of it: two folders that share a file each show its size, and the folder above them shows it once, as `du` does for each folder, whichever subfolder is measured first and also across the first measure and the second pass. List counts every name. The pictures, where the area of the pieces adds up to the folder, give the file to one folder, the one that comes first in the table, so the shared file takes room in that folder only; pieces are ordered by the area they are drawn with, so two folders that share a file can come in another order than the numbers on their labels. Of subfolders the second pass measures, the one whose name for it comes first in the table takes it, whichever is measured first, and a subfolder it passes the file to keeps the other names as pieces of zero size. A file whose owning name lies in a small folder that has no piece of its own, or deeper than the pictures go, is not passed on.

Every subfolder row is filled, however many there are, up to the 100,000 largest subfolders beyond the 512 the picture names; in a folder with more than that, the smallest rows stay blank.

Workbench measures a folder when it opens it and again when its own entries change. A change Luciole itself makes below the direct entries (a new file, a paste, a rename, a move to Trash, in a subfolder at any depth) and a change in a column ahead measure the subfolder that holds it again, in List too: the Items cell of the subfolder and its size follow, and the old numbers stay until the new ones arrive. A subfolder whose last measure took more than 10 seconds is not measured again by itself, and one that took less waits at least eight times as long as that measure (two seconds at least, doubling while it keeps changing, up to a minute) before the next; a change another program makes below the direct entries is read when the window gets focus back, for the first folder rows of the list in its order (32 at most, among the first 256 rows, once in 30 seconds); it finds a subfolder whose own entries changed, not a change deeper down. The same check runs once when List or Workbench is entered from another view, whatever the 30 seconds, which then start over. In Workbench, the folders above the open one and the Jump ahead folders follow in the same way, when their last measure took 2 seconds or less, and a change anywhere below the highest folder shown can start that. Column view does none of this. Nothing runs while the folder is quiet. Whatever these miss shows at the next Refresh (F5, the menu or the toolbar), which measures the open folder again (the Size cells of List ask again when it is done), and its second pass measures the subfolders the first walk did not finish again, while every size shown stays until its new one arrives, unless the new first measure already counted more in that subfolder, which then reads “≥” what it counted; the folder's total reads “≥” while a subfolder that held files with several names (hard links) has not yet been measured again and one of those files lies in no subfolder the new measure counted; a subfolder the second pass does not reach reads “≥” what the first measure counted in it once the pass ends, and is blank only when that counted nothing.

A folder that changes while Workbench measures it, so that a count may have missed an entry, is measured again once. The first result shows as still being measured; the second stands as it is, so a folder that keeps changing through both walks keeps “≥” until its next measure. When an entry cannot be read and the measure cannot tell which folder held it, every folder of that measure reads “≥”, also the folders it read in full: their sizes are right, and the mark says only that the measure cannot rule out a missing entry in them.

The **Items** column shows how many items each folder directly holds, counting what opening the folder would list: hidden and backup files count only while they are shown. A folder that the measure of the open folder already holds whole, and unchanged since, gives its count from that measure, so the folder is read once; for every other folder Luciole reads only the names inside it, so counts are quick and fill in apart from sizes, whether or not **Calculate Folder Sizes** is on. Both ways give the same number. Items never starts a measure and never waits for one, and a count already shown stays until the folder changes. Files, links to folders and network folders leave the cell blank.

Workbench's own Items measure (its tooltips, the “N items” text and **Size by → Items**) counts the same names: Show hidden and Hide backups change it as they change the column, while sizes still count every name. In a Workbench list too narrow for its columns, **Items** gives way after **Type** and before **Modified**.

> [!NOTE]
> In large folders, names can appear before details. **Reading…** means a value is still loading; **Unknown** means it could not be read.

Files show icons based on their names while details and thumbnails load, including video icons for recognized video filenames. Files without a recognized type show a generic file icon. The icon can change when Luciole reads the actual file type; theme artwork also loads asynchronously. In large folders, already displayed icons and thumbnails stay visible while unchanged entries' details reload.

## Select items

Click an entry to select it, `Ctrl`+click to toggle it and `Shift`+click to select a range. Drag an area to select several.

| Action | Shortcut |
| --- | --- |
| Select all | `Ctrl+A` |
| Invert selection | `Ctrl+Shift+I` |
| Select by pattern | `Ctrl+S` |
| Clear selection | `Escape` |

In List and Column views, an entry is its whole row except a narrow strip at each side of the list or column. In grids, an entry is its whole tile except the tile's padding. An area drag can always start from those strips, from tile padding or below the last item.

Opening uses double-click by default. **Settings → General** offers single-click opening. Supported local archives, and the archive-like files switched on in Settings, open in the archive browser; see [archives](archives.md). **Open With** and default applications are in [opening files](opening-files.md).

## Remember a view per folder

Turn on **Settings → Views → Remember View and Sort per Folder** so sorting, grouping and the Grid, List and Workbench choice change only the current folder. The folder keeps them in every tab and window and across restarts, so Downloads can group by **Date Modified** while everything else stays ungrouped.

Folders you never changed follow the defaults. A folder left in Workbench opens in Workbench; a folder left in Grid or List stays there even when Workbench is the default. Choose **Use Default View for This Folder**, at the end of the **Sort** menu, to remove its own settings.

A renamed or moved folder starts from the defaults. Columns is a mode for the whole window: choosing it, or leaving it for Grid, List or Workbench, changes the default view, and folders' own view choices do not apply while it is on. Once it is off, a folder with a view of its own shows that view, Workbench included. File picker windows ignore per-folder settings.

## Shorten long filenames

Overflowing names are shortened in the middle by default, keeping the beginning and ending visible. **Settings → Views → Long Filenames** also offers **Shorten at the End**, applied to open panes at once. Grid wraps names over two lines first.

## Format dates and times

File dates default to ISO 24-hour (`2026-12-03 19:34`). **Settings → Views → Date Format** also offers **Friendly** (`Today, 05:05`, `Yesterday, 19:34`, `Nov 10, 07:15`, `Aug 9, 2025`) and **Relative** (`5 minutes ago`, `Yesterday`, `3 weeks ago`) for List columns, Grid captions and archives, refreshing visible rows once a minute while open. **Settings → Views → Time Format** switches between **24-Hour** and **12-Hour** clocks everywhere timestamps appear; tooltips, Properties, Preview and transfer conflict dialogs keep exact dates so hovering or inspecting a file always shows the exact timestamp.

Hovering an item shows its name, type, size (files only), modified date and, for links, its target. File sizes read as a plain byte count below 1 KiB and as KiB, MiB, GiB and larger units above it, as in Properties and the list.

## Show custom folder icons

Luciole shows the icon set by a folder's `metadata::custom-icon-name` or `metadata::custom-icon` attribute (an image's `file://` URI), or by the `Icon=` key in its `.directory` file (a themed icon name or an absolute image path). Icons changed through Properties update open views immediately; external changes to `.directory` or attributes appear after the next listing, for example `F5`. Local NTFS volumes mounted with `ntfs-3g` support these custom icons too. Network filesystems keep plain icons.

Links show their target's icon with a link emblem.

Links at your configured XDG user-folder paths, such as Documents or Downloads, keep the corresponding special folder icon. Custom icons still take priority.

To choose an icon yourself, click **Change Icon…** in a local folder's Properties header. The choice is stored in the folder's `metadata::custom-icon-name` and its `.directory` file. Choose **Reset to Default** to restore the standard icon.

## Read the status bar

The status bar at the bottom of the file pane reports actions, search and selection. **Settings → Appearance → Always Show Status Bar** keeps it visible when idle, with the item count and free space when available.

For undo and redo of file changes, see [undo and redo](undo-redo.md).
