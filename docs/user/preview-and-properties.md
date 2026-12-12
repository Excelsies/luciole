# Preview and Properties

See what a file contains and inspect its details without opening it.

## Use the side preview

The side preview is on by default. `F8` toggles it, and **Settings → Appearance → Show Preview** controls it too. Drag its divider to change the saved width. Small windows collapse it temporarily when there is no room.

Workbench has no side preview: `F8` does nothing there, and a file's preview shows in the view itself. It shows text (UTF-8, UTF-16, UTF-32 and legacy encodings, with a dropdown to change the encoding), tables, pictures, animations and 3D models, plays video and sound, shows every page of a PDF, and says in a sentence why a file it cannot show is not shown; see [Preview a file](workbench.md#preview-a-file).

![The side preview of an image with its details](assets/preview-side.webp)

It shows essential facts such as size, dimensions, format and duration when available. Selecting a folder shows its calculated size and how many files and folders it holds. Large folders may take a moment or report a partial result.

## Open a quick preview

Select one item and press `Space`. Press `Space` or `Escape` to close it.

In the quick preview, `Left` and `Right` step one item. `Up` and `Down` step one list item or one grid row.

For text files, use **Expand text preview** in the header to give the text more room. Use the same button to collapse it.

Images, video stills or embedded video covers, the first PDF page and embedded audio artwork depend on available decoders and helpers. Video previews are still images, not playback. See [optional features](installation.md#optional-features).

## Use custom thumbnailers

Luciole reads the same `.thumbnailer` entries as GNOME Files. Put a user entry in `$XDG_DATA_HOME/thumbnailers` (normally `~/.local/share/thumbnailers`) or install a system entry in a `thumbnailers` directory on `$XDG_DATA_DIRS`. Register the file's MIME type with your system and restart Luciole after adding or changing an entry.

Luciole reuses valid shared thumbnails first, including ones another program left in the shared thumbnail cache, which can show in a preview until the file changes, then tries its built-in providers and, for a thumbnail in a list, grid or the side pane whose built-in provider failed, any matching installed helper. A preview keeps what the built-in provider says, with one exception: a format the Workbench preview cannot show and would answer with a sentence, such as a Blender file, shows the helper's picture in its place when one is registered for the file's type. With thumbnails set to Never no installed helper runs anywhere, the preview included, and the preview shows what it would without one (the sentence of a format it cannot show, or the file's details); a built-in decoder still reads a preview as before. Krita files are read by Luciole itself (the merged image stored in the archive): a Krita file without one shows the sentence for a damaged picture, and an installed Krita thumbnailer is not asked for its preview (a list or grid thumbnail asks it after Luciole's own reading fails). A font thumbnailer gives fonts a thumbnail in lists, kept in the shared cache; the Workbench preview of a font stays Luciole's own font sheet. Installed helpers need Bubblewrap and must write a PNG. Inside the sandbox they can read the source file and runtime files and write to a private output directory. If you change the command and want to regenerate a thumbnail Luciole already made, use **Settings → Thumbnails → Clear Cache**.

## Preview fonts

A TrueType, OpenType, collection, WOFF or WOFF2 font shows its family and style and a sample at several sizes drawn with its own glyphs, in a script the font covers; symbol and icon fonts show a grid of their glyphs. Its details list the version, format, glyph count, faces, variable axes, whether it is monospaced or has color glyphs, and the scripts it covers. WOFF2 fonts need a FreeType built with WOFF2 support. Font previews follow the Thumbnail Source Size Limit, up to 256 MiB. Previewing a font does not install it.

## Preview text and desktop entries

Readable local text files, including YAML and desktop-entry contents, have text previews: the side pane and the quick preview show the first 8 KiB (a tab counts as four spaces), 200 lines and 240 columns of a file as it is written, read by the same code as the Workbench's text page, so UTF-8, UTF-16, UTF-32 and legacy encodings all show as text. Languages the built-in highlighter knows, by the file name or its type, are colored in the active Luciole palette at once. With `bat` on `PATH`, a text file whose language neither its name nor its type tells is shown plain first and, once the same file has stayed selected for about 150 ms (moving quickly through files starts no `bat`), recolored with `bat`'s colors a moment later, in the same palette; without `bat`, or when it fails or colors nothing, the text stays plain. A file typed as text that no encoding reads says "Not UTF-8 text" in the status badge; a file of unknown type that is not text shows only its type icon. When the pane cannot show a file as text and has a sentence to say why (a private key, a key container, a read that failed, a file that changed while it was read), the sentence fills the text area, wrapping to the pane's width, and the badge names the problem in a few words. Desktop entries also show their localized application or link name and description in the preview and in Properties. When the part of a file that the preview reads contains private key material, such as an SSH, PEM, PGP, PuTTY, age or WireGuard key, the preview shows a notice instead of the file's text.

Drag over text to select it in either preview. Press `Ctrl+A` with the text focused to select the whole excerpt and `Ctrl+C` to copy the selection. The Workbench's text preview selects and copies the same way, and also takes `Shift` with a click or with the arrow keys, `Home` and `End` to extend the selection and `Escape` to clear it; `Ctrl+C` copies nothing when nothing is selected. With the preview text focused, the arrow keys, `Page Up`, `Page Down`, `Home` and `End` scroll it, and dragging past its top or bottom edge scrolls it too. `Escape` with nothing selected, or a click on the list, gives the keyboard back to the list. A click on the preview's size, Open or Enable Editing buttons leaves the keyboard with the text, so `Ctrl+C` after it still copies the selection. The Workbench's text preview copies the text as shown, so rendered Markdown and printed JSON copy without their source.

## Check file types

Luciole uses the system MIME database, and inspects content when the name is not enough. A text `.bash_history` can show as **Plain text document** with MIME `text/plain`; an unrecognized binary stays a generic file. The list, preview and Properties show the same type.

## Open Properties

Press `Alt+Return`, or hold `Alt` while clicking an item (single-click with single-click opening, double-click with double-click opening). `Alt`-click works in List, Grid and Columns; `Alt`-drag still offers the transfer action menu.

Properties shows the facts the system can read. Images can include pixel dimensions, videos codecs and duration, and PDFs page information. A mounted drive's Properties shows its file system type and live free space. The dialog stays open when you switch windows; close it with its buttons or `Escape`.

## Count a folder's contents

For a folder, Properties starts a separate recursive count and size calculation. Its **Stop** button cancels it, and detailed notes appear when parts could not be read.

Totals stay inside the starting filesystem: a folder mounted inside the tree counts as one folder and is not entered unless you selected it too. Totals are unavailable for network locations and Trash.

## Inspect a symbolic link

For a symbolic link, Properties and the side preview show **Link Target** as stored in the link and **Resolved Target** as the final absolute path. A missing, inaccessible or looping target shows **Target Status** instead.

The Workbench's column preview follows a link to a file and shows the target's content; see [Workbench](workbench.md#preview-a-file). The side preview and Quick Look keep showing the link itself.

The other facts and permission controls describe the link itself, and a folder link's target contents are not counted. Opening a valid link follows its target. An unavailable target reports an error and keeps the current folder open.

## Change permissions and ownership

Properties edits permissions and ownership on local files. With several items selected, changes apply to all of them. Recursive changes are explicit: selecting a folder never changes its contents by itself.

Enable **Include Folder Contents**, choose separate file and folder changes, then click **Apply** to start a recursive job. **Details…** shows the per-item results in the same-sized dialog, with a scrolling list above the summary and buttons. **Back** returns to the editor; **Copy Report** copies the results.

**Advanced Permissions** opens the POSIX ACL editor on supported local filesystems. Luciole reports changes the system refuses or does not support instead of claiming success.

> [!NOTE]
> Recursive permission changes skip mounted network shares inside the folder.

## Change a folder's icon

Local folders have a **Change Icon…** button in the Properties header. See [custom folder icons](views.md#show-custom-folder-icons).
