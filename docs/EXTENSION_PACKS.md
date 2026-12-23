# Extension packs

Issue #77.  A pack is a folder with extras that players can share: topics for the
Reference, a shortcut profile, picture settings.  Packs hold data only.  They cannot run
code, change the game's rules, game files or saves, or reach the network.

## For players

1. Put the pack's folder into `extensions` in your data folder, so that there is
   `extensions/<pack>/pack.ini`.  The Extension packs page shows the full path.
   Unpack zip files first.
2. Press F9, choose **Extension packs**, select the pack and read what it holds.
3. Press Enter to turn it on.

| Part | After turning the pack on |
|---|---|
| Topics | At the end of the Reference, under "From extension packs" |
| Shortcuts | **Use shortcuts** adds them as a profile of your own and selects it |
| Picture | **Use picture** sets the rows on the Display tab, as if you had |

- Every pack is off until you turn it on.  If its files change, or another pack gets the
  same folder name, it is off again.
- Turning a pack off or deleting it removes its topics.  Shortcuts and picture settings
  that you took from it are yours and stay.
- If you already have a profile of that name, it is selected and not changed.  Delete it
  first to get the pack's version again.
- A pack that cannot be used shows the reason on the page and in the log
  (`logs/lovelock.log`).  The game starts anyway.
- Safe mode starts with every pack off.

There is a sample in the source: `extras/extensions/evening`.

## Format 1

All files are UTF-8 text, at most 64 KB each.  Lines are `name = value` or `[section]`.
Empty lines and lines that start with `#` or `;` are ignored.  An unknown name is an
error, so that a typing mistake does not go unnoticed.

The folder name identifies the pack: at most 32 letters, digits, `-`, `_` and `.`.

### pack.ini

```ini
format = 1
name = Evening planet
version = 1.0
author = Lovelock
about = One or two sentences.
capabilities = guide, shortcuts, picture
guide = guide.txt
shortcuts = shortcuts.ini
picture = picture.ini
```

| Name | Meaning |
|---|---|
| `format` | Must come first.  A higher number than Lovelock knows is refused as too new |
| `name`, `author` | At most 32 characters |
| `version` | Of the pack, at most 16 characters; only shown |
| `about` | Optional, at most 200 characters |
| `capabilities` | What the pack needs: `guide`, `shortcuts`, `picture`.  Any other word is refused as too new |
| `guide`, `shortcuts`, `picture` | The file for each capability, and only for those |

A file name is a path inside the pack with `/` between folders, at most 100 characters.
Each part has letters, digits, `-`, `_` and `.`, with no `.` at either end.  Other files
in the folder, such as a licence, are ignored.

### guide

```ini
[evening]
title = A quiet evening
words = crt relax
text = Lines are joined with a space.
text = An empty one starts a new paragraph.
text =
text = Pause ({pause}) and look around.
```

At most 16 topics.  An id has small letters, digits and `_`; a title has at most 32
characters and a text at most 1200 bytes.  `words` are extra search words.  `{pause}` becomes
the player's shortcut for that function.  The pack's name is shown above every topic.

Write your own text.  Do not copy the manual, the game's Help or a website.

### shortcuts

```ini
profile = Evening
quick_save_1 = Ctrl+1, Ctrl+F11
```

`profile` has 1 to 24 letters, digits, spaces, `-` or `_`.  Then one line for each
function, with one or two shortcuts or `none`.  Functions that are not named keep their
defaults.  The names are those in the player's shortcuts file ([QOL.md](QOL.md)).
A line that names only keys leaves the function's gamepad button as it is, and a line
that names only a button (`Pad:Y`) leaves the keys.

Refused: functions this Lovelock does not have, a shortcut given twice, keys that the
game itself uses, and shortcuts reserved by Lovelock or the system.  Nobody is asked
about each key, so nothing may be taken from the game.

### picture

```ini
display_filter = crt
display_aspect = 4:3
display_scaling = auto
```

These three, with the values of `host.ini`.  Any other setting is refused.

## How it works

`src/recomp/host/extension_packs.c` reads the packs, `page_packs.c` is the page.

- The folder is read once at the start and each time the page opens.  At most 20 packs
  are listed, the first by name.  Lovelock never writes into it or creates it.
- A pack is read and checked completely before any of it is used.  One mistake refuses
  all of it.
- **Paths:** only the names above are accepted, which rules out `..`, absolute paths,
  drives, `\`, streams and device names.  Then the real path, with links followed, must
  still be inside the pack's own folder, and the pack's folder inside `extensions`.
- **Text:** broken UTF-8, control characters and marks that reverse text are refused.
- The prefs key `extensions` holds the packs that are on, each with a checksum of its
  files.  It is a hidden setting that the page writes.  The checksum notices changes; it
  is no signature and says nothing about who made a pack.
- Topics go through `host_reference_set_extra()`, shortcuts through
  `host_profile_add()`, picture settings through `host_ui_step_setting()`.  A setting
  fixed on the command line or by the environment stays as it is.

## Adding to the format

| Change | What to do |
|---|---|
| Another picture setting | One line in `g_picture[]`.  Only settings that are harmless and easy to change back |
| Another kind of content | A row in `g_caps[]`, a parser, and its use on the page |
| A change to what a line means | A new format number; keep reading format 1 |

A new setting or capability needs no new format number: older versions refuse the pack
and name what they do not know.

- **CRT controls (#46, PR #131)** add rows to the Display tab.  When they are in, their
  settings join `g_picture[]`.  Numbers need no new code, because
  `host_setting_parse()` checks their range.  Raise `PACK_PICTURE_MAX` if needed.
- **Translations** wait for #75, which decides how texts are looked up.
- **Dashboards** need a stable list of values that a panel may show.
- **Scripts and native code** are not planned.  They would need their own design for
  trust and limits.

## Tests

- `tools/host_tests/extension_packs_test.c`: the sample; damaged, hostile and
  incompatible packs; links; limits; the page.
- `tools/playtest.py --only extension_packs`: the sample in the real game, also after a
  new start, next to a broken pack.
