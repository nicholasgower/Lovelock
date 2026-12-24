# Reading menus aloud (issue #60)

Lovelock can read its own menus, help and messages aloud through the speech voice of the
system.  It is off by default.

**The picture of the original game is not accessible.**  SimEarth draws its windows,
menus, maps and dialogs as pixels.  Neither this feature nor a screen reader can read
them, so the game itself still needs sight.  What is read is everything Lovelock adds:
the F9 menu, settings, reference, guide, map viewer texts, dashboard, event log, setup,
error page, questions and status messages.

## For players

| What | How |
|---|---|
| Turn it on or off | **Read menus aloud** on the Audio tab, Ctrl+F10, `--speech` / `--no-speech`, `SIMEARTH_SPEECH`, or prefs `speech` |
| Speed | **Reading speed** below it, -10 to 10, `--speech-rate`, `SIMEARTH_SPEECH_RATE`, or prefs `speech_rate` |
| Read the open page again | Ctrl+Shift+F10 |

Both shortcuts can be changed on the Keyboard shortcuts page.  Every page works with the
keyboard alone: Tab, arrows, Enter and Esc, and F9 closes everything.

A page is read when it opens: its title, what has the focus, then its other texts.
After that only what changed is read.  A new step interrupts the old one.  In a text
field the typed character is read.  On the game screen, Ctrl+Shift+F10 says that the
picture cannot be read.

- **Windows** uses the voice chosen under Windows speech settings (SAPI 5).
- **Linux** uses speech-dispatcher (`libspeechd.so.2`), which most desktops install with
  their screen reader.  A `SPEECHD_ADDRESS` that points to another computer is refused.
- **macOS and Wii U** have no voice yet.  Lovelock says so on the screen.

Nothing is sent over a network, and neither library is needed to start Lovelock.  If the
voice is missing or stops, a status line says so once and the game goes on.  With speech
off, no library is loaded and nothing is written to the log.

## How it works

| File (`src/recomp/host/`) | Job |
|---|---|
| `host_widgets.c` | Each widget describes itself while `HwCtx.say` is set |
| `host_pages.c` | `host_pages_read()` runs a page's `render` without a picture |
| `host_speech.c` | Finds the title, the focus and what changed; orders the texts |
| `speech_out.c` | Follows the settings and decides if this run may make a sound |
| `speech_worker.c` | The thread that owns the engine |
| `speech_engine.c` | SAPI and speech-dispatcher, loaded at run time |

- **Cost.**  Off, `host_speech_poll()` returns at once.  On, a page is read again only
  after it was redrawn or got input, at most every 40 ms.
- **Order.**  Something the player caused replaces what was not spoken yet and interrupts
  the voice.  Messages that came by themselves wait their turn, up to six.  The same
  waiting text is not queued twice.  A value that keeps changing by itself is read twice,
  then not again until the next input.
- **Never waiting.**  Every engine call is made on the worker's thread.  The game's thread
  only copies a text under a lock that is not held during such a call.  At exit it waits a
  tenth of a second at most, and a hung engine is left behind.

### New pages

A page built from the shared widgets ([OVERLAY.md](OVERLAY.md#building-an-overlay-page))
is read without extra code.  Three things to know:

- Something that is only drawn, such as a tick mark or a frame around the active part,
  needs one `hw_say()` call.
- A row that is selected while another part has the keyboard needs `HW_INACTIVE`.
  Otherwise it is read as the focus.
- `render` may run with `c->surface` NULL.  The drawing helpers allow that; code that
  writes pixels itself must check.

Every modal page needs a `SPEAKS()` check in its C test (`tools/host_tests/speaks.h`).
It fails if the page has no title or nothing to say, in a small window, with large text
or in high contrast, and `tools/host_ui_test.py` fails if
a page has no such check.  At run time such a page is logged as `[SPEECH] page 'x' cannot
be read`.

HUD pages are silent, because most follow the pointer.  `host_speech_add_hud()` opts one
in; the guide's checklist does.

## Tests

Tests never make a sound.  A run that is headless, scripted, has a time limit or has no
screen writes `[SPEECH] say "..."` lines to the log instead, and never loads an engine.
`speech_out_test.c` checks that rule.

| Test | Covers |
|---|---|
| `tools/host_tests/speech_test.c` | What is said when: focus, values, fields, dialogs, order, repeats |
| `tools/host_tests/speech_out_test.c` | A voice that is missing, is lost, or hangs; the rule above |
| `tools/host_tests/speech_engine_test.c` | The SAPI method table against `sapi.h`; the speech-dispatcher calls against a stand-in |
| `SPEAKS()` in each page's test | Every modal page |
| Playtest `speech` | Menu, settings, reference and guide in the real program; silence while off |

### Manual checklist

Only a person can check the real voice.  This makes sound.

1. Start Lovelock normally and press Ctrl+F10.  A voice says "Speech on".
2. Press F9 and move with the arrows.  Each step cuts off the one before it at once.
3. Settings, Audio tab: change **Reading speed**.  The next text is faster or slower.
4. Reference: type a word.  Each letter is read.  Enter reads the topic.
5. Quick-save with Ctrl+1.  The "Saved" message is read after the current text.
6. Hold Down in the settings.  The game and the menu stay smooth.
7. Press Ctrl+F10 while it speaks.  It stops at once.
8. Close the window while it speaks.  Lovelock ends without a delay.
9. Linux: stop speech-dispatcher and turn speech on.  It starts again by itself, or a
   status line says why there is no speech.
10. Linux without `libspeechd.so.2`: a status line says that it is not installed.
11. Do steps 2 to 5 with the screen covered.

## Not done

- **Screen readers.**  Narrator, NVDA, JAWS and Orca see only a window with a title.  A
  later step could offer the same page descriptions to them, through UI Automation on
  Windows and AT-SPI on Linux.  The collector in `host_speech.c` already has the name,
  role and value of each part.
- **The game's own windows.**  Reading them would mean interpreting the guest's window
  lists and texts ([GUEST_UI.md](GUEST_UI.md)).
- **Setup before Lovelock is built.**  The builder (`src/setup/`) is a program of its own
  and does not speak.
- **Languages.**  Lovelock is in English only for now ([LOCALIZATION.md](LOCALIZATION.md)),
  and the voice is the system's default one.  A voice for another language reads English
  badly.
