# Recent

See the files you used last, in any application, and get back to them.

## Open Recent

Choose **Recent** under **Home** in Places, or enter `recent:///`. Files appear newest first, each with the folder it lives in. Sort it like any folder. A sort you pick there lasts while the tab is open, or is remembered with [per-folder views](views.md#remember-a-view-per-folder), and never changes the sort of other folders.

The list is the one GTK applications and file dialogs share, so files opened elsewhere appear too. It needs the system's GVfs service; without it, Recent is not shown.

Displaying the Recent row in Places does not load its contents. Recent is loaded when you open it.

## Use a recent file

Open, Open With, Quick Preview, Copy, Copy Location and Properties work on the file itself. **Show in Containing Folder** (`Ctrl+Alt+O`) opens the folder the file is in, where you can rename, move or delete it. Dragging a file out of Recent always copies it, so the original stays where it is.

The menu also offers what fits the file:

- An archive opens like a folder and offers **Browse Archive**, **Extract Here** and **Extract To…**. Extract Here puts the contents next to the archive, not in Recent.
- **Compress…** creates the archive next to the file.
- A program, script or application launcher you may run offers **Run as a Program**, and **Run in Terminal** for programs and scripts. It runs from the folder the file is in.

In the [Workbench view](workbench.md), each item stands for its file there too: the preview, the column ahead of a folder item, Open and editing in the preview work on that file, and a saved edit goes to the file where it lives. Recent is then listed again, so the item shows the file's new size and date; it keeps its selection, and the file may move in the list with its new date. The list scrolls to the saved item, so it stays in view. Workbench measures nothing in Recent.

Recent does not watch the files it lists. After another program changes a file, press **F5** to list Recent again.

Recent only lists files, so actions that would change the folder, such as Rename, Cut, Paste, New Folder, Move to Trash or Scripts, are not offered there.

## Remove or clear

**Remove from Recent**, or `Delete`, takes the selected files off the list. **Clear Recent…** in the folder's context menu empties the whole list after asking. The files themselves are never touched. Clearing also empties the list for every other application that shares it.

## What Luciole records

Files you open from Luciole, by any way the Workbench has of opening one as well, and files you pick in its Open dialog, are added to the list, as GTK applications do. Only local files are recorded. To stop this, turn off **Settings → Appearance → Sidebar → Remember Opened Files**; what is already on the list stays.

## Show or hide Recent

**Settings → Appearance → Sidebar → Show Recent**, or **Hide Recent** in the row's context menu, hides or restores the row in both sidebar modes. `recent:///` still opens while it is hidden.
