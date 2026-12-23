# Saves in a synced folder

You can keep planets in a folder that OneDrive, Dropbox, Nextcloud, Syncthing or
a similar program copies between your computers.  Lovelock does not talk to any of
these services and needs no account.  It only writes files so that they sync well.

## Set it up

1. Install your sync program on each computer and let it finish its first sync.
2. In the synced folder, make a folder for planets, for example `SimEarth`.
3. In the settings (Ctrl+F9), on the **Saves** tab, enter it as **Save folder** and
   restart the game.  Do the same on the other computer.  Save and Load now start in
   that folder.  To put only some planets there, leave the setting alone and pick the
   folder in **File > Save As** instead.
4. If the sync program can keep files "online only" or "on demand", mark the folder
   as always available on this device.  Lovelock can then load without a connection.

Any folder works except your original game folder, which Lovelock never changes, also
not through a link to it.  Planets you already have are not moved; copy them yourself.

Before you change computers, save, close the game and wait until the sync program
says it is up to date.  Do the same before you start playing on the other one.
That avoids almost every conflict.

## What stays on this computer

The Save folder holds only your planets.  Backups of replaced saves (`work/backups`),
autosaves, quick saves, screenshots, snapshots and logs go to Lovelock's data folder,
so they are not uploaded:

| Start | Data folder |
|---|---|
| With a Save folder | `data` beside the settings file, on Windows `%APPDATA%\Lovelock\data`, on Linux `~/.config/lovelock/data` |
| Without one | the folder Lovelock is started in |
| With `--data-dir` or a launcher | that folder, for planets too; the Save folder setting is not used |

`SIMEARTH_BACKUP_DIR` moves the backups.  If the first folder cannot be used, Lovelock
takes the folder it is started in.

**Coming from 0.7.0:** there, the Save folder also got everything else.  At the next
start, your quick saves are copied to the data folder.  Older backups, screenshots and
logs stay in the `work` and `logs` folders of the Save folder.  Move or delete them if
you do not want them synced.

## When the Save folder is missing

- **At the start,** an error page says so.  Connect the drive and choose **Try again**,
  or choose another folder.  Lovelock does not make the folder again or save somewhere
  else, because you would not notice.
- **While you play,** a save fails with a message, and your planet goes on.  Save
  again once the folder is back, or pick another folder in **File > Save As**.

## Two versions of one planet

If you play the same planet on two computers before they are in sync, the sync
program keeps both files and gives one a longer name:

| Program | Name of the second file |
|---|---|
| Dropbox | `earth (Anna's conflicted copy 2024-03-01).pla` |
| Nextcloud | `earth (conflicted copy 2024-03-01 093612).pla` |
| Syncthing | `earth.sync-conflict-20240301-093612-ABCDEFG.pla` |
| OneDrive | `earth-DESKTOP-1A2B3C4.pla` |

When you load or save such a planet, Lovelock says once that there is a second
version.  It never replaces, merges or deletes one by itself.  To sort it out:

1. Load each file and see which planet you want to keep.
2. Delete the other one in your file manager, or rename it to keep both.

OneDrive adds the name of a computer, which could also be part of a planet's name.
So Lovelock mentions such a file only if the original is beside it, and only for
this computer's name and for names like `DESKTOP-1A2B3C4`, `LAPTOP-1A2B3C4D` or
`ANNA-PC`.  Copies named in some other languages, or by other programs, are not
recognized.  They are still safe: they are files of their own.  If only the name
suggests a copy, the message says so: it may be a planet of its own, so load it before
you decide anything.

If you close the game and choose Save, but the file has changed since you loaded or
saved it, Lovelock asks where to save instead of replacing it.

If a save replaced the wrong version, the old one is in `work/backups`.

## When a file cannot be used

The planet you are playing stays in the game in all of these cases.

| Message | What to do |
|---|---|
| Another program is using the file | Lovelock waited half a second.  Wait a moment and save or load again, or use another name. |
| Stored online only | The file could not be downloaded.  Check the connection and the sync program. |
| The folder is not available | Connect the drive or start the sync program, or save to another folder. |
| The old version could not be backed up | The file you are replacing is stored online only.  Lovelock keeps it.  Let it download first, or use another name. |
| The save is incomplete | It has probably not arrived in full.  Wait for the sync to finish. |

## Temporary files

A planet is first written as `~$earth.pla.<numbers>.lvtmp` in the same folder and
gets its real name when it is complete and checked.  So a sync program never
uploads half a planet under its real name.

[Dropbox](https://help.dropbox.com/sync/files-not-syncing) and
[Nextcloud](https://raw.githubusercontent.com/nextcloud/desktop/master/sync-exclude.lst)
skip names that start with `~$`, and
[OneDrive](https://support.microsoft.com/en-us/office/restrictions-and-limitations-in-onedrive-and-sharepoint-64883a5d-228e-48f5-b3d2-eb39e07630fa)
does not accept them.  Other programs may upload the file for a moment, which does
no harm.  In Syncthing you can add this line to the folder's
[ignore patterns](https://docs.syncthing.net/users/ignoring.html):

```
*.lvtmp
```

A crash can leave such a file behind.  Lovelock removes it after a day, when it
next saves to that folder.

## For developers

- `save_dir_set_player()` sets the Save folder.  `save_dir_path(SAVE_DIR_PLAYER)` and
  `save_player_path()` give it to everything that lists or writes planets, including
  the DOS calls of the game's own file window.  Neither makes it.
- `src/recomp/host/save_sync.c` recognizes the names above and words the problems.
  It reads names only, so listing a folder downloads nothing.
- `check_planet_load()` in `runtime16.c` reads all of a file before the game sees
  it, because the game clears the running planet first.  The game gets those bytes.
- Autosaves, backups, lists and locks belong in the data folder: ask
  `save_dir_path()`, and never put them beside the player's saves.
- `SIMEARTH_SAVE_FAULT=read` and `read-online` make every read of a planet fail,
  `load-pause` waits 1.5 s between the check and the load, for tests.
- The names come from the help pages of
  [Dropbox](https://help.dropbox.com/organize/conflicted-copy),
  [Nextcloud](https://docs.nextcloud.com/server/latest/user_manual/en/desktop/conflicts.html)
  and [Syncthing](https://docs.syncthing.net/users/syncing.html).  For OneDrive there
  are only reports from users.
