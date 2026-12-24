# Lovelock in other languages

Lovelock's own text is prepared for other languages: the F9 menu, the settings, the
error page, first-run setup, file dialogs, messages and what
[the voice](SPEECH.md) says (#75).  The game itself is
in English, so names of its menus, buttons, scenarios, layers and species do too.
For the game's menus see `menu-es` in [ENHANCEMENTS.md](ENHANCEMENTS.md).

| Language | Code | State |
|----------|------|-------|
| English | `en` | the original |
| German | `de` | **machine translation; needs review by a native speaker** |

## Status

**Lovelock is in English only for now.**  There is no language setting on purpose: it
comes back once the language of the game itself can be changed too, so that the menus of
Lovelock and of the game never differ.  Until then:

- There is no **Language** row, `--language`, `SIMEARTH_LANGUAGE` or system language.
- A `language` line in a settings file from a test build is ignored.
- The catalogs, `host_text()` and their checks stay, so keep new text translatable.
- `SIMEARTH_LANGUAGE_FILE` still loads a [catalog file](#the-catalog), for translators
  and tests.

To bring the setting back, add a `language` row to `src/recomp/host/host_settings.c` that
calls `host_text_set_language()` and redraws the pages, set the language in `src/main.c`
before the first message, and take `language` out of `prefs_retired()`.  The commit that
removed it shows all places.  Keep `en` as the default until a native speaker has
reviewed a language.

These stay in English in every language: option values (`auto`, `high`), file names,
keys of settings, the console, logs, and the labels in copied error details, so that a
report can be read by everyone.  Names of ready-made shortcut profiles do too, because
they are saved in your file, and so do topics of extension packs.

One exception: a log line can end with the reason that a page shows, for example
`[SAVE] failed 'x.pla': ...`.  That reason is in the language of the page; the words
before it stay English, so search logs for those.

## The catalog

There is one UTF-8 file per language in `src/recomp/host/lang/`, for example `de.txt`:

```c
// English: "Load %s?"
T("save.confirm_title", "%s laden?")
```

It is included as C source, so a build needs no extra files.  It can also be read as a
file, which lets you try a translation without a build:

```powershell
$env:SIMEARTH_LANGUAGE_FILE = "C:\path\to\de.txt"
.\Lovelock.exe
```

- Keep each entry on one line.  Write `\n` for a new line, `\"` for a quote and `\\` for
  a backslash.  Lines that begin with `//` are comments.
- Leave a text empty (`""`) if you have no translation.  The game then shows English.
- Keep `%s`, `%d` and the like in the same order, and keep names in braces such as
  `{settings}`.  An entry that does not match is ignored and shown in English, so a
  wrong one cannot crash the game.
- Keep spaces at the start and end.
- Texts have to fit at 640x350 and at 320x200.  Many have a `.short` variant for small
  windows.  The layout test names every text that is cut off.
- The fonts have the letters of code page 437.  Accented Latin-1 letters missing there
  show their base letter.  Every other character is drawn as a hollow box, so the check
  refuses it.  Polish, Greek, Cyrillic, Chinese, Japanese and Korean need more glyphs
  first.

## Adding a language

1. Copy `de.txt` to `src/recomp/host/lang/xx.txt` (ISO 639-1 code), change its head and
   empty the texts.
2. Add it to the list of catalogs in `src/recomp/host/host_text.c`.
3. Translate, then run the two commands under [Checks](#checks).
4. If no native speaker has read all of it, say so in the file and in the table above.

## Adding text to Lovelock

Write the English in the source and wrap it, as before:

```c
hw_text(c, x, y, font, host_text("page.key", "English text"), cols, color);
```

Nothing has to be registered.  Then run

```powershell
py -3.14 tools\host_text_catalog.py --update
```

It adds the new keys to every catalog with an empty text, marks translations whose
English has changed, and removes keys that are gone.  You do not have to translate
them.  A forgotten update is only a note, not a failed check.

- Both arguments must be string literals, and a key belongs to one English text.
- Texts in tables (settings, menu entries, reference topics) are found by
  `scan_tables()` in the tool.  A new kind of table needs a line there.
- Put whole sentences in one text.  Word order differs between languages.
- Leave room.  German is often a third longer.  `hw_text_pick()` takes a short variant
  if the long one does not fit.

## Checks

```powershell
py -3.14 tools\host_text_catalog.py            # runs in hosted CI
py -3.14 tools\host_ui_test.py --selftest-only  # layout in every language
```

| Problem | Result |
|---------|--------|
| other placeholders than in English, spaces at the ends, a letter without a glyph, a key twice, a broken line | error |
| `host_text()` without two literals, a key passed to another function, one key with two English texts | error |
| missing or outdated translation, unused key | note; an error with `--strict` |

The layout test runs every page test again with each catalog and with a pseudo language,
which has accents everywhere and is up to a third longer.  Text that is cut off, or that
does not go through `host_text()`, fails.  The pseudo language is checked only at 640x350
and normal text size.  To look at it, write it with `--pseudo FILE` and use
`SIMEARTH_LANGUAGE_FILE`.

`tools/host_tests/host_text_test.c` covers the lookup: fallback, placeholders, files,
the system language and missing glyphs.  No translation is made or fetched while the
game runs.
