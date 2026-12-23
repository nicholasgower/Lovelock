# Moving and sharing planets (issue #39)

A bundle is one `.zip` file with planets and, if you like, backups.  Use it to move
your planets to another computer or to give one to somebody.

## In the game

Press F9 and choose **Import and export**.

**To export,** unmark the planets you do not want, set **Backups** to yes if you want
them too, and choose **Export...**.  The page lists the planets in your save folder as
they were last saved, so save the running planet first.

**To import,** choose **Import...** and pick the bundle.  Lovelock checks it and shows
what is in it.  Nothing is copied until you choose **Import**.

| Shown | Meaning |
|---|---|
| new | will be copied |
| already there | you have exactly this file; nothing to do |
| taken | you have another file with this name; the **Name taken** button decides |

| Name taken | Effect |
|---|---|
| keep both (default) | the new file is called `Earth (2).pla` |
| skip | the new file is not copied |
| replace | your file goes to the backups first; if that fails, it is not replaced |

Planets go to your save folder and backups to the backups folder.  Backups are never
replaced.  Your original SimEarth folder is never written to.

Enter marks a planet or presses a button, Tab goes to the next one, and Esc goes back.

## From the command line

These commands end without starting the game.  They use the same game folder, save folder
and data folder as the game.

```text
Lovelock --export-saves planets.zip                    all planets
Lovelock --export-saves planets.zip --with-backups     and the backups
Lovelock --export-saves one.zip --planet Earth         one planet; can be repeated
Lovelock --import-saves planets.zip --dry-run          only list what is in it
Lovelock --import-saves planets.zip                    copy, unless a name is taken
Lovelock --import-saves planets.zip --if-exists keep-both     or skip, or replace
```

| Exit code | Meaning |
|---|---|
| 0 | done |
| 1 | refused or failed; the message says why |
| 2 | wrong options or settings |
| 3 | nothing was copied, because names are taken and `--if-exists` is missing |

An export never replaces an existing file.  Files that the game could not load are left
out, and the message names the first one.

## What is not in a bundle

Quick saves, settings, screenshots and logs.  To move a quick save, load it and save it
as a planet.

## Safety

A bundle can come from anyone, so all of it is checked before anything is written.  One
problem refuses the whole file.

- **Names:** only `planets/NAME.pla` and `backups/NAME.pla`.  Folders, `..`, full paths,
  drive letters, Windows device names, control characters and doubled names (upper and
  lower case count as the same) are refused.
- **Links** and other special files are refused.
- **Size:** at most 1,000 files, each exactly as long as a planet, 40,987 bytes.
  Compressed files are refused, so a small bundle cannot unpack to a huge one.
- **Damage:** every file has a checksum, and any other changed, missing or added byte is
  noticed too.  The checksum finds accidents.  It does not prove who made a bundle.
- **Contents:** each planet must pass the checks of
  [Load Planet](SAVE_FORMAT.md#atomic-host-writes).

## Format, version 1

An ordinary ZIP file that any ZIP program can open.  Lovelock only accepts the exact form
below, so a bundle that was unpacked and packed again is refused.

1. The first entry is `lovelock-bundle.txt`, in UTF-8 with LF line ends:

   ```text
   Lovelock planet bundle
   version 1
   files 2
   1766400000 planets/Earth.pla
   1766300000 backups/Earth_20261221-101010-001-001.pla
   ```

   The number before each name is the date of the file, in seconds since 1970 (UTC).
2. The listed files follow in the same order, with the unchanged bytes of the game.
3. All entries are stored without compression.  Version needed is 2.0, the only flag is
   UTF-8 (bit 11), times are in UTC (1980-01-01 for the list), and there are no extra
   fields, comments, attributes or bytes between entries.
4. The central directory and the end record follow, and then the file ends.

A name has at most 100 bytes with `.pla`, and must be one that `save_name_clean()` does
not change.  Any other change to the format needs a new version number.  Lovelock then
tells players of an older version to update.

## Code

| File in `src/recomp/host/` | Job |
|---|---|
| `save_bundle.c` | the format, the checks, copying and the command line output |
| `page_bundle.c` | the page |

`save_bundle_read()` gives the checked contents, `save_bundle_state()` says what is
there already, and `save_bundle_import()` copies one file.  A page with its own list of
saves can fill a bundle with `save_bundle_add()` and write it with `save_bundle_write()`.
Replacing goes through `save_txn.c` and `save_backup.c`, like a save by the game.

Tests: `tools/host_tests/save_bundle_test.c` (no game needed),
`tools/save_bundle_test.py` (the commands, with hostile bundles made by Python) and the
`save_bundle` playtest, which loads an imported planet in the game.
