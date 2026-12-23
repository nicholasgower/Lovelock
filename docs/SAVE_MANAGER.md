# Saved planets (issues #34, #36 and #38)

F9, **Saved planets** lists the planet files Lovelock knows about, shows what is in
them, and loads, copies, renames or removes them.  The game's own Save Planet and
Load Planet work as before.

## The page

| Tab | Files |
|---|---|
| Planets | `.pla` files in the save folder, and in the folder of the planet being played |
| Quick saves | `work/quick` |
| Autosaves | `work/autosaves`; see [AUTOSAVE.md](AUTOSAVE.md) |
| Backups | `work/backups`, or `SIMEARTH_BACKUP_DIR` |

| Input | Action |
|---|---|
| Up/Down, Home/End, PageUp/PageDown, wheel, or a click | choose a file |
| Left/Right, or a click on a tab | next kind; in the grid Left/Right choose a file |
| Enter, or **Load** | load it, after a question if progress is unsaved |
| typing | search names, planet names and planet types; Esc clears it |
| Delete, or **Move to trash** | ask, then remove the file |
| **Newest first** / **By file name** / **By planet** | change the order |
| **Grid** / **List** | change the view |
| **Duplicate** | copy it beside the original as `name (2)` |
| **Restore** | backups only: see [Backups](#backups) |
| **Copy to Planets** | copy a quick save or autosave to the save folder, named after its planet |
| **Rename** | planets only, and not the file being played |
| **Clean up** | in place of Rename on the Autosaves and Backups tabs: see [Clean up](#clean-up) |
| **Show in folder** | open the file manager |
| Tab, Enter | move to a button and use it |
| Esc | back to the menu; F9 returns to the game |

Arrows, Tab, Enter and Esc reach everything, so a controller needs no more than that.

The preview is a map drawn from the terrain in the file, with the classes and colors
of the [map viewer](MAP_VIEWER.md).  It is not a stored picture, so it works for every
save, old ones too.

A file the game could not load is marked **damaged** and the page says why.  It cannot
be loaded or copied, but it can be renamed, shown or removed.  Files that a sync
program keeps only online are listed but not read, because that would download them.

## Backups

Lovelock copies a planet file before a save replaces it, unless **Save backups** is off.
The Backups tab names each copy after the file it came from and shows when and why it
was made, its age, its size and the original folder.  The details of a planet say how
many backups it has.

**Load** opens a backup without changing any file.  **Restore** asks where to:

- **Put it back** replaces the file it came from and loads that.  The file there now is
  backed up first, even if Save backups is off.  If that fails, nothing is replaced.
- **New file** copies it to the save folder under its old name, or `name (2)` if that is
  taken, and loads the copy.

A damaged backup can only be shown or removed.  With Save backups off, the empty tab
explains that; backups made earlier are still listed.

Where a backup came from and why it was made is in `saves.index` in the same folder,
which the [clean-up](AUTOSAVE.md#the-index) uses too.  A failure to write it never fails
a save.  Backups without an entry, as those of 0.7.0 and earlier, are named and dated
from their file name, and Restore offers only **New file**.

## Clean up

**Clean up** (**Clean** in small windows) on the Autosaves and Backups tabs first shows
what would go now by [your limits](AUTOSAVE.md#cleaning-up): how many files of each kind
and how much space, and how many stay for which reason.  It covers both tabs, because the
space limit does.  Nothing is removed before you choose **Delete**; **Cancel** has the
focus.  The files are deleted, not moved to the trash.

| These stay | Why |
|---|---|
| within the limits | the limits allow them |
| newest good ones | the newest of each planet that the game can load |
| too new to remove | younger than **keep all for days** |
| their planet is damaged | the file they were copied from is damaged or online only |
| being played | the planet you are playing |
| not recorded, or changed | made by 0.7.0 or earlier, or changed since |

A file that changes while the question is open stays, and so does one that was not in the
count.  If there is no limit for backups, the Backups tab says so and where to set one, and
nothing is removed.  In a very low window the last reasons are left out.

Clean up has the place of Rename because the row of buttons is full at 320 pixels, and
those files cannot be renamed.

## What it does to files

- Name, planet type and date are decoded from the file by `pla_file.c`, with the rules
  of `tools/save_format.py` ([SAVE_FORMAT.md](SAVE_FORMAT.md)).
- **Load** goes through `save_ui_load()` and the game's own reader
  ([SAVE_SERVICE.md](SAVE_SERVICE.md)).
- **Only Put it back replaces a file**, after a backup of it.  A copy appears under its name only when it is
  complete, and renaming to a name that is taken is refused.
- **The game folder is never written to**, not through a link either.
- **Removing** uses the Recycle Bin of Windows, the Trash of macOS, or the trash of
  Linux desktops for files on the same volume as the home folder.  Where there is
  none, a second question asks whether to delete the file for good.  Cancel is the
  default in both.
- Headless runs never use the desktop's trash or file manager.

## Code

| File in `src/recomp/host/` | Job |
|---|---|
| `save_catalog.c` | finds the files and reads what is in them, two per UI poll |
| `save_files.c` | copy, rename, remove, with every safety check |
| `save_backup.c`, `save_index.c` | make backups and record where they came from |
| `save_restore.c` | puts a backup back through `save_txn.c` |
| `save_trash.c` | the trash of Windows and Linux; macOS is in `mac_app.m` |
| `page_saves.c` | the page |

**To list files from somewhere else**, replace the source of that kind with
`save_catalog_set_source()`; `save_catalog.h` has an example.

**Import and export (#39)** belong in the row of buttons, between Show in folder and
Close: add their ids to `SavesArea` and their cases to `button_name()`, `enabled()` and
`activate()`.  `save_file_copy()` already does a checked copy that replaces nothing.

Tests: `tools/host_tests/save_catalog_test.c`, `tools/host_tests/page_saves_test.c`
and the `save_manager`, `backup_restore` and `backup_cleanup` playtests.  The C tests use made-up planets and need
no game files.
