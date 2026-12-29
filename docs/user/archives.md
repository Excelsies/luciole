# Archives

Create, browse and extract archives without leaving Luciole.

## Create an archive

Select native files or folders and choose **Compress**. Luciole creates ZIP, TAR and 7z archives in a private hidden staging folder beside the destination, so the destination filesystem needs room for the completed archive. The staging folder is excluded from the archive when the destination is inside a selected folder. Compressed TAR variants (gzip, bzip2, XZ, Zstandard) depend on the installed archive library. When creating compressed archives, you can choose between Fast, Balanced and Maximum compression presets; uncompressed TAR skips this choice. The dialog opens on the format and preset you last used.

Symbolic links are stored as links with their original target text, not their contents. Absolute, outside-folder, missing and cyclic targets can be archived this way.

## Browse an archive

Double-click, press `Enter` or choose **Open** on a supported local archive, or choose **Browse Archive**. To open archives in your default application instead, turn off **Settings → General → Browse Archives in Luciole**, or set `browser.browse_archives = false`; **Browse Archive** stays in the context menu. The read-only archive page shows:

A file handed to Luciole at start, for example from another application, opens its folder with the file selected, and an archive opens in the archive browser. Luciole checks the file's contents, so a ZIP named `package.xdc` browses too. **Settings → General → Check Contents of Files Opened With Luciole** (`launch_check_contents`) turns that check off, and **Show Folder of Files Opened With Luciole** (`launch_show_in_folder`) turns off the folder with the file selected and the use of **Browse Archives in Luciole** and **Open as Archive** here.

- the name, format, compression, size and a contents summary
- breadcrumbs for folders inside the archive
- members with sortable **Name**, **Type**, **Size** and **Modified** columns

You can browse an archive even if it contains symbolic links that point outside it or form a loop. The **Type** column marks these as **Link (review)**. You can open other files without restoring the links.

Open a supported archive member to browse its contents inside Luciole. The breadcrumbs show the archive chain. Up or `Backspace` at an archive's root returns to its parent archive with its folder, selection and scroll position restored. A TAR compressed with lz4, lzma, lzip or compress, an `ar` archive and a `cpio` archive inside an archive browse the same way. An archive-like file such as a `.jar` browses in place only when its type is switched on in [Archive-Like Files](#open-archive-like-files), as it does when opened from a folder; otherwise it opens in its application.

The mouse Back and Forward buttons, `Alt+Left` and `Alt+Right` move through the folders you visited in the archive. When there is no earlier folder, Back returns to the outer archive, and at the outermost archive it closes the archive page. Until you navigate elsewhere, Forward reopens it at the same folder.

Other members open in their associated application. Large members and nested archives stream into private temporary storage. Luciole checks available space when the output size is known and reports write failures if space runs out. There is no fixed member-size or member-count quota. Closing the archive view keeps externally opened files available. Temporary files can remain while the tab is available to reopen and are removed when Luciole exits. If another file operation is still finishing, Luciole says so instead of opening.

### Drag members out

Select files or folders in the archive, then drag the selection onto a folder or the file view in another Luciole window or a compatible Wayland file manager. You can open a second Luciole window with `Ctrl+N` before browsing the archive. The receiver copies only the selected entries, with their original names and directory contents. Dragging a file out of an archive subfolder copies the file itself, not the parent folders. The archive is never modified.

If a link would point outside the dragged selection or form a loop, Luciole refuses the drag. Use **Extract…** to review those links.

Luciole prepares the selection in private temporary storage when the receiver requests it. Large selections may take time and need free space in `TMPDIR`. The receiving file manager handles name conflicts and the final copy. Keep Luciole running until the receiving application has finished. Cancelled drags that never reach a destination discard their prepared files; successfully dropped temporary files remain until Luciole exits.

You can choose Luciole as the default application for archives or run `luciole path/to/archive.zip` from a terminal. Luciole opens the containing folder and browses the archive there. It also checks the detected file type, so a ZIP file with a name like `package.xdc` opens the same way.

## Extract

Select one or more supported native archives and choose **Extract Here** or **Extract To**. **Extract Here** creates a separate folder beside each archive. For one archive, **Extract To** chooses its new output-folder path. For multiple archives, it chooses an existing parent folder and creates a separate output folder for each archive inside it. The folder takes the archive's name without its suffix. If a file or another archive in the batch already uses that name, the folder is numbered, such as `photos (1)`.

A batch runs in selection order and appears as one job in **File Operations**, with progress and a result for each archive. Passwords are requested separately when needed. If one archive fails, the remaining archives are still attempted. Cancel stops the current archive and the remaining queue; completed extractions stay in place.

Using **Extract Here** from the file view selects the successfully extracted folders, including numbered output folders. Failed or skipped archives do not become selected outputs. Navigating away while extraction runs keeps the selection in your new location.

The **Extract…** and **Extract Here** buttons on an archive page act on its selected members, or on the whole archive when nothing is selected.

Luciole restores ordinary relative links automatically. If selected links use absolute paths, could lead outside the output folder or form a loop, **Review Symbolic Links** shows the stored paths and targets before extraction starts. Use **Next Link** to review each one. Your choice applies to all listed links in this archive.

- **Skip Links** (the default) extracts the other entries.
- **Restore Links** recreates the listed links exactly as stored. Only choose this for archives you trust. Luciole never follows the links during extraction, but opening them later may take you outside the extracted folder.
- **Cancel** stops extraction and cancels any remaining archives in the batch.

If the output folder already exists, **Keep Both** extracts to a numbered folder beside it. For example, if `photos` exists, Luciole creates `photos (1)` and leaves `photos` untouched. You can also **Skip** the archive or **Cancel** the job. Extraction never replaces or merges an existing folder.

You can also drop one archive or archive-like file on a folder and choose **Extract Here** from the menu.

For a nested archive, the default extraction destination is beside the original outer archive. **Extract Here** uses that folder too.

Extraction uses a private hidden staging folder beside its destination and checks available space there. A small `/tmp` does not limit the size of the extracted output. Capacity checks are estimates, so write errors are still reported. Archives that are unsafe or unsupported are refused with a message.

Opening or dragging archive members and provider scratch files use temporary storage following `TMPDIR`, including private per-user folders configured through pam_tmpdir. Libarchive's 7z encoder also spools compressed data in `TMPDIR`, so creating 7z archives needs temporary space in addition to destination space. Ancestors above the temporary and destination folders can allow search access while hiding directory listings.

## Supported inputs

| Input | Notes |
|---|---|
| ZIP, TAR, 7z, RAR | Depends on the archive capabilities available on your system |
| Encrypted 7z | Needs a system 7-Zip or compatible p7zip executable |
| Encrypted RAR | Needs a system 7-Zip executable with RAR decoding support |
| Split ZIP `name.zip.001`, `.002`, ... | Select `.001`, with all contiguous parts beside it |
| Spanned `.z01` sets | Not supported; split-archive creation is not supported either |
| `dump.sql.gz` (`.gz`, `.bz2`, `.xz`, `.zst` without `.tar`) | Browses and extracts as one file without the suffix; size is unknown until extracted |

Luciole refuses to open or extract a 7z archive if its start header is incomplete or fails its checksum.

Luciole asks for a password when one is needed and never stores it.

Member names beginning with `@` or containing wildcard characters are treated literally. Encrypted archives with control characters in member names can still be refused because the command-line archive provider cannot reliably address those names.

A gzip file, a `.tar.gz` or a single `.gz`, is read to its end before anything is listed or extracted, and is refused when its checksum or length does not match, when it is cut, or when anything but zero padding follows its last member.

Luciole also browses and extracts, but never creates, TARs compressed with lz4 (`.tar.lz4`, `.tlz4`), lzma (`.tar.lzma`, `.tlz`), lzip (`.tar.lz`) or compress (`.tar.Z`, `.taz`), and `ar` archives (`.a`, `.ar`, such as static libraries) and `cpio` archives (`.cpio`). The single-file row above covers only `.gz`, `.bz2`, `.xz` and `.zst`: a lone `notes.lz4`, `.lzma`, `.lz` or `.Z` file is not an archive. Extract Here drops these suffixes, so `logs.tar.lz4` extracts into `logs` and `libfoo.a` into `libfoo`. The symbol tables of `ar` libraries are not listed. A `cpio` file in the newc format that stores a hard link's data under another link is refused, because extracting it would produce an empty file. A `.tar.lz4` file needs the lz4 library in the libarchive build and is not recognized without it; Luciole never starts an external lz4 program.

## Open archive-like files

Many file types are real archives under another name and are normally opened by an application: a `.jar` is a ZIP file, an `.epub` is a ZIP file, a `.cbr` is a RAR file and a `.crate` is a gzip-compressed TAR file. Luciole calls them archive containers. Its context menu always offers Browse Archive, Extract Here and Extract To for them, exactly as for a `.zip`, and the same validation applies. A selection of several of them, with or without plain archives, extracts as a batch, each into the folder its own name gives. The drop menu recognizes these files by suffix. Extract Here and the default folder of Extract To drop a recognized suffix, so `app.jar` extracts into `app`; a file recognized only by its content type, with no such suffix, extracts into a folder with the file's own name and so meets the usual already-exists choice, as a real archive without a suffix does. Browsing a container never runs it or hands it to another program.

Open (double-click, Enter or Open) uses the file's default application when **Browse Archives in Luciole** is off in Settings → General, whatever the switches below say. With it on, Open uses the file's default application, except for the types the system has no content type of its own for and reports as a plain ZIP or TAR archive: `.ear`, `.aar`, `.apks`, `.xapk`, `.vsix`, `.nupkg`, `.whl`, `.egg`, `.ipa`, `.crate`, `.gem`, `.usdz`, `.mcpack`, `.mcworld`, `.mcaddon`, `.mctemplate`, `.pk3`, `.pk4`, `.love` and `.sb3`. These open in the archive browser, as a `.zip` does, until switched off, or while Browse Archives in Luciole is off. The default is fixed by these suffixes, not looked up per file, and a list of your own in `open_as_archive` replaces it, so the types above stop browsing unless the list includes them. Settings → Archive-Like Files has one switch per type, shown on for those types; a type that is switched on opens in the archive browser, and its entries are listed in the Workbench preview. While Browse Archives in Luciole is off, the page says so and its switches have no effect; they keep their values. The context menu and the drop menu offer Browse Archive and Extract Here for every type, switched on or not. The setting is the `open_as_archive` list in [configuration](configuration.md#browser-preferences). A type is recognized by its suffix, in any letter case, and, where the system names a type of its own for it, by that type. A file of a type whose reader this build lacks, such as a `.crate` without gzip support, is not an archive container.

The types, by the families the Settings page groups them in:

- Java: Java Archive (.jar), Web Application Archive (.war), Enterprise Archive (.ear), Android Library (.aar)
- Android: Android Package (.apk), Android App Bundle (.aab), Android Package Set (.apks), Extended Android Package (.xapk)
- Office Open XML: Word Document (.docx), Word Macro Document (.docm), Word Template (.dotx), Word Macro Template (.dotm), Excel Workbook (.xlsx), Excel Macro Workbook (.xlsm), Excel Template (.xltx), Excel Macro Template (.xltm), PowerPoint Presentation (.pptx), PowerPoint Macro Presentation (.pptm), PowerPoint Template (.potx), PowerPoint Macro Template (.potm), PowerPoint Slide Show (.ppsx)
- OpenDocument: OpenDocument Text (.odt), OpenDocument Text Template (.ott), OpenDocument Spreadsheet (.ods), OpenDocument Spreadsheet Template (.ots), OpenDocument Presentation (.odp), OpenDocument Presentation Template (.otp), OpenDocument Drawing (.odg), OpenDocument Drawing Template (.otg), OpenDocument Formula (.odf), OpenDocument Database (.odb)
- Books and Comics: EPUB Book (.epub), Comic Book, ZIP (.cbz), Comic Book, RAR (.cbr), Comic Book, 7z (.cb7), Comic Book, TAR (.cbt)
- Extensions and Packages: Firefox Extension (.xpi), Visual Studio Code Extension (.vsix), NuGet Package (.nupkg), Python Wheel (.whl), Python Egg (.egg), OpenOffice Extension (.oxt), iOS App (.ipa), Windows App Package (.appx), Windows MSIX Package (.msix), Rust Crate (.crate), Ruby Gem (.gem)
- Graphics, Maps, and 3D: Google Earth Placemarks (.kmz), 3D Manufacturing Model (.3mf), Universal Scene Description (.usdz), OpenRaster Image (.ora), Krita Document (.kra)
- Games and Projects: Minecraft Pack (.mcpack), Minecraft World (.mcworld), Minecraft Add-On (.mcaddon), Minecraft World Template (.mctemplate), Modrinth Modpack (.mrpack), Quake III Package (.pk3), Doom 3 Package (.pk4), LÖVE Game (.love), Scratch Project (.sb3)

A Workbench preview shows a spreadsheet as a table, and a Word or OpenDocument text document as its text, not as a listing, whatever the setting.

> [!TIP]
> Right-click an archive and choose **Open With** to open it in another installed application. Luciole has no preferred external archiver.
