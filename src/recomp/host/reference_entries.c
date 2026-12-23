/* reference_entries.c - see reference_entries.h. */
#include "reference_entries.h"
#include "host_actions.h"
#include "host_text.h"

#include <stdio.h>
#include <string.h>

/* Grouped by category, in the order the page lists them. */
static const HostReferenceEntry g_entries[] = {
    /* ---- Lovelock ------------------------------------------------------- */
    { "reference", HOST_REF_LOVELOCK, "Using this reference",
      "Type to search.  Up and Down choose a topic, and Enter moves to its text "
      "so you can scroll it.  The mouse and its wheel work too.\n\n"
      "Esc goes back one step.  The shortcut closes the page, unless you changed "
      "it to a key that types.\n\n"
      "Keys and clicks do not reach the game while the page is open, but its "
      "time keeps running.  To stop it, pause the game first ({pause}).",
      "help glossary search manual", "reference", "page_reference.c" },
    { "menu", HOST_REF_LOVELOCK, "The Lovelock menu",
      "This menu brings together what Lovelock adds and what you often need: "
      "pause, save, load, your saved and recent planets, settings, this reference, the map "
      "viewer, the dashboard, the event log, the guide for a first planet, extension packs, restart and quit.  Saving uses the game's own commands.  "
      "Restart and Quit ask first if you would lose unsaved progress.\n\n"
      "Esc goes back one step, and the shortcut closes everything.  "
      "Ctrl+Shift+F9 always works too, even if you change the shortcut.\n\n"
      "Time keeps running while the menu is open.  To stop it, turn on Pause "
      "while open in the settings ({settings}), on the Enhancements tab.  Closing "
      "the menu then brings back the speed you had, and a planet you paused "
      "yourself stays paused.  Pause unfocused and Pause minimized do the same "
      "while you use another window or minimize this one.",
      "F9 hub overlay pause resume guide open focus minimize", HOST_ACTION_OVERLAY,
      "docs/OVERLAY.md, Menu; page_hub.c" },
    { "settings", HOST_REF_LOVELOCK, "Lovelock settings",
      "Lovelock has its own settings, apart from the game's Options menu.  They "
      "are sorted into tabs, and each one explains itself when you select it.\n\n"
      "Most changes work at once.  The others tell you that they need a "
      "restart.  If the planet has unsaved progress, Lovelock asks first.\n\n"
      "They are also in the Lovelock menu ({overlay}).",
      "options preferences restart reset defaults", "settings",
      "docs/OVERLAY.md; docs/QOL.md, Host shortcuts" },
    { "shortcuts", HOST_REF_LOVELOCK, "Changing shortcuts",
      "Open the settings ({settings}), go to the Input tab and choose Keyboard "
      "shortcuts.  Every Lovelock function can have two shortcuts.\n\n"
      "Lovelock warns you before it takes a key from the game.  You can keep "
      "several sets of shortcuts as profiles.  This reference always shows the "
      "keys that work now.\n\n"
      "The game has keys of its own, which open its menus:\n"
      "F2 File\nF3 Windows\nF4 Models\nF5 Graphs\nF6 Options\nF7 Speed\n"
      "F8 DataSound\n\n"
      "The digits 0 to 3 set its speed: 0 Pause, 1 Slow, 2 Moderate, 3 Fast.",
      "keys keyboard rebind hotkey profile input menu", NULL,
      "docs/QOL.md, Host shortcuts; docs/OVERLAY.md, Reference page (table at "
      "DGROUP:1052, each key tried in a running game); docs/MENU_SPEED.md" },
    { "gamepad", HOST_REF_LOVELOCK, "Playing with a gamepad",
      "A gamepad works as soon as you connect it, next to the mouse and "
      "keyboard.  The left stick and the directional pad move the pointer, and "
      "the right stick scrolls the map.  A is the left mouse button: hold it to "
      "open a game menu, point at a command and let go.  B cancels.\n\n"
      "In Lovelock's own pages, the left stick or directional pad moves, A "
      "chooses, B goes back, and LB and RB change tabs.\n\n"
      "The settings ({settings}), on the Input tab, have the pointer speed, the "
      "stick deadzone and a switch to turn gamepads off.  The buttons can be "
      "changed there under Keyboard shortcuts, in the last column.",
      "controller joystick steam deck xbox stick pointer mouse button",
      "click right_click cancel edit_window map_window switch_view",
      "docs/GAMEPAD.md" },
    { "accessible_input", HOST_REF_LOVELOCK, "Easier keys and clicks",
      "The settings ({settings}), on the Input tab, have help if you cannot hold "
      "keys or buttons, or press them quickly.  All of it is off at first.\n\n"
      "Sticky modifiers: press Shift, Ctrl or left Alt once for the next key or "
      "click, twice to lock it, and once more to release it.\n\n"
      "Toggle right click: one click holds the right button, and the next lets "
      "go.  Drag lock does this for the left button once you have held it for "
      "the time you set.\n\n"
      "Double-click gives you more time for the second click.  Key repeat lets "
      "a held key repeat in the game's text fields.\n\n"
      "Two functions without a shortcut at first hold a mouse button or let it "
      "go: \"Hold or let go of left button\" and the same for the right one.  "
      "Give them a key under Keyboard shortcuts.",
      "accessibility sticky toggle hold drag lock double-click repeat one hand "
      "modifier shift ctrl alt", "hold_click hold_right_click",
      "docs/ACCESSIBILITY.md" },
    { "keymap", HOST_REF_LOVELOCK, "Remapping game keys",
      "A keymap file makes a key on your keyboard act as another key in the "
      "game.  Choose the file in the settings ({settings}), on the Input tab.  "
      "Lovelock's own shortcuts are changed separately.",
      "keyboard layout input keys", NULL, "docs/QOL.md, Optional remap file" },
    { "packs", HOST_REF_LOVELOCK, "Extension packs",
      "A pack is a folder with extras made by other players: topics for this "
      "reference, a set of shortcuts, or picture settings.  A pack cannot change the "
      "game's rules or your saves.\n\n"
      "Choose Extension packs in the Lovelock menu ({overlay}).  Every pack is off "
      "until you turn it on, and also after its files have changed.  Its topics are "
      "then at the end of this list.  Its shortcuts and picture are used only when "
      "you choose the button for it, and are then yours: they stay when you turn the "
      "pack off.",
      "extensions addons mods share profile preset", NULL,
      "docs/EXTENSION_PACKS.md; extension_packs.c" },
    { "enhancements", HOST_REF_LOVELOCK, "Enhancements",
      "Enhancements are optional extras.  They are all off until you name them "
      "in the settings ({settings}).  For example, mute-focus silences the game "
      "while you use another window.",
      "mods features extras mute-focus", NULL, "docs/ENHANCEMENTS.md" },
    { "mouse_wheel", HOST_REF_LOVELOCK, "Mouse wheel",
      "In the game, the wheel scrolls Help, the Tutorial and the game's own file "
      "lists.  Over the map in the Edit window, wheel up zooms in and wheel down "
      "zooms out.  It acts on the window under the pointer.\n\n"
      "You can turn it off in the settings ({settings}), on the Input tab.  It "
      "still scrolls Lovelock's own pages.",
      "scroll zoom mouse input edit", NULL, "docs/QOL.md, Mouse wheel" },
    { "pointer", HOST_REF_LOVELOCK, "Pointer speed and size",
      "If the game's pointer is hard to see or to steer, open the settings "
      "({settings}) and choose the Input tab.\n\n"
      "Pointer speed is in percent of your system's speed.  Pointer accel. moves "
      "the pointer further when you move the mouse fast.  Pointer ring draws a "
      "ring around the pointer, and Pointer size makes it two or three times as "
      "large.  Neither is in screenshots.",
      "mouse cursor sensitivity acceleration halo ring large find input", NULL,
      "docs/QOL.md, Pointer speed and visibility" },
    { "safe_mode", HOST_REF_LOVELOCK, "If Lovelock won't start",
      "Start Lovelock with the option --safe-mode.  It then ignores your saved "
      "settings and shortcuts and uses the defaults, so a bad setting cannot "
      "stop it.\n\n"
      "It still uses the game folder and game program you set.  If one is "
      "wrong, Lovelock shows an error page, where Choose game folder corrects "
      "it.  You can also correct the lines game_dir and exe in Lovelock's "
      "settings file, host.ini.\n\n"
      "Your save folder counts too.  If it cannot be used, safe mode saves in "
      "another folder until you close the game, and tells you which.\n\n"
      "Press Ctrl+F9, choose Reset all settings and then Save reset.  After that, "
      "Restart game starts Lovelock normally.  Nothing is reset unless you "
      "choose Save reset, and your planets are never touched.",
      "safe mode recovery repair broken crash reset problem folder", NULL,
      "docs/QOL.md, Safe mode and recovery (shortcuts have their defaults "
      "there, so Ctrl+F9 is always right); docs/CRASH.md, Error page" },
    { "error_page", HOST_REF_LOVELOCK, "Error pages",
      "When the game cannot start, or a save or another file fails, Lovelock "
      "shows what went wrong, which file or folder it concerns and what you can "
      "do.  You see only the buttons that can help:\n\n"
      "Copy details copies the message, so you can paste it into a report.\n"
      "Open folder shows the file or folder.\n"
      "Choose game folder lets you pick the folder with SimEarth, remembers it "
      "and starts again.\n"
      "Choose another save folder and Try again appear when your save folder "
      "cannot be used, for example because its drive is not connected.\n"
      "Start in safe mode starts again with default settings.\n"
      "Reset display puts the display settings back to their defaults and "
      "starts again.\n\n"
      "If a save fails while you play, your planet keeps running and an "
      "earlier save with that name is unchanged.  Close the page and save again, "
      "in another folder if needed.",
      "problem failed message missing damaged fix button copy details reset", NULL,
      "docs/CRASH.md, Error page; host_error.c" },
    { "first_run", HOST_REF_LOVELOCK, "First-run setup",
      "When Lovelock does not know where SimEarth is, it opens a setup window.  "
      "Choose the folder with SIMEARTH.EXE or drop it on the window, and "
      "Lovelock lists files that are missing or damaged.\n\n"
      "Then pick a folder for your saves.  You can also copy planets you saved "
      "before into it: choose their folder, or drop it or one .pla file on the "
      "window.  No file is replaced, and the originals stay where they are.\n\n"
      "Setup does not open again once a game folder is saved.  Change either "
      "folder in the settings ({settings}).",
      "setup wizard start install folder import copy old saves drop", NULL,
      "docs/QOL.md, First-run setup; page_setup.c; save_import.c" },
    { "game_files", HOST_REF_LOVELOCK, "Your SimEarth files",
      "Lovelock runs from your own copy of SimEarth.  It only reads those files "
      "and never changes them.  Planets, screenshots and settings are kept "
      "somewhere else.",
      "folder directory original data", NULL,
      "docs/QOL.md, Host prefs file and Native file dialogs" },

    /* ---- Saving and loading --------------------------------------------- */
    { "saving", HOST_REF_SAVES, "Saving a planet",
      "Choose Save Planet or Save As in the File menu.  Pick a folder and a "
      "name in the window that opens; if your system has no such window, the "
      "game's own one appears.\n\n"
      "Planet files end in .pla.  The old file is replaced only once the new "
      "one is complete, so a failed save does not damage it.  If a save fails, an "
      "error page says why.\n\n"
      "Folder and file names can use letters from any language.  Lovelock does "
      "not save into the folder with your original game files, not even through "
      "a link to it.",
      "save pla file store folder", NULL,
      "docs/QOL.md, Native file dialogs; docs/SAVE_FORMAT.md, Atomic host writes" },
    { "loading", HOST_REF_SAVES, "Loading a planet",
      "Choose Load Planet in the File menu and pick a .pla file.  The planet "
      "continues from the moment it was saved.\n\n"
      "Load planet in the Lovelock menu ({overlay}) does the same, but asks "
      "first if you would lose unsaved progress.\n\n"
      "Lovelock checks the file first.  If it is damaged, incomplete or cannot "
      "be read, it says why and the planet you were playing stays.",
      "load open pla file continue resume damaged", NULL,
      "docs/QOL.md, Native file dialogs; docs/PLAYTEST.md, load scenario; "
      "runtime16.c, check_planet_load" },
    { "saved_planets", HOST_REF_SAVES, "Saved planets page",
      "Saved planets in the Lovelock menu ({overlay}) lists your planets, quick "
      "saves and backups, each with a small map, its name, type and date.  Type "
      "to search, and press Enter to load.\n\n"
      "Tab moves to the buttons that copy, rename or remove a file, or show it "
      "in its folder.  Copying and renaming never replace a file.  Removed files go to the trash if "
      "your system has one.  Otherwise Lovelock asks again before it deletes "
      "one for good.\n\n"
      "Damaged files are marked, and the page says what is wrong with them.",
      "save manager browser preview thumbnail duplicate rename delete trash "
      "organize", NULL,
      "docs/SAVE_MANAGER.md; page_saves.c" },
    { "open_files", HOST_REF_SAVES, "Opening planet files",
      "Drop a .pla file on the game window to load it.  You can also start Lovelock "
      "with --open and the file name.  If Lovelock is already running, the planet "
      "opens there.\n\n"
      "To open planets by double-clicking them, choose Recent planets in the Lovelock "
      "menu ({overlay}) and turn on Open from desktop.  It changes only your user "
      "account.  Press the button again to undo it.\n\n"
      "Lovelock checks the file, and asks first if you would lose unsaved progress.  "
      "Files in your original SimEarth folder are refused, so copy them somewhere else.  "
      "Open planet files in the settings ({settings}), on the Saves tab, turns all of "
      "this off.",
      "drag drop double-click association command line explorer desktop start", NULL,
      "docs/OPEN_FILES.md; open_request.c" },
    { "recent_planets", HOST_REF_SAVES, "Recent planets",
      "Recent planets in the Lovelock menu ({overlay}) lists the planets you saved or "
      "loaded last.  Choose one to load it, show its folder or take it off the list.  "
      "The files themselves are never changed or deleted here.\n\n"
      "Quick saves, autosaves and backups are not listed.  To stop the list, turn off "
      "Recent planets in the settings ({settings}), on the Saves tab.",
      "history last list resume continue", NULL,
      "docs/OPEN_FILES.md; recents.c" },
    { "save_folder", HOST_REF_SAVES, "Save folder",
      "Save folder in the settings ({settings}), on the Saves tab, is where "
      "Lovelock keeps your planets.  It can be a folder that a sync program "
      "watches.  A change works after a restart.  Planets you already have are "
      "not moved, so copy them yourself if you want them there.\n\n"
      "Backups, quick saves, screenshots and logs stay on this computer, in the "
      "folder data beside Lovelock's settings file.\n\n"
      "The folder must exist, and it cannot be inside your SimEarth folder.  "
      "If it is missing at the next start or when you save, Lovelock says so "
      "instead of saving somewhere else, and your planet keeps running.\n\n"
      "Without a save folder, Lovelock uses the folder it was started in.  If "
      "that is your SimEarth folder, it asks for another one first.\n\n"
      "Reset all settings keeps this folder.",
      "directory location where planets data drive network save_dir", NULL,
      "docs/CLOUD_SAVES.md; docs/QOL.md, First-run setup; host_settings.c, save_dir" },
    { "synced_folders", HOST_REF_SAVES, "Playing on two computers",
      "You can save planets in a folder that a program such as OneDrive, "
      "Dropbox, Nextcloud or Syncthing keeps the same on several computers.  "
      "Choose it as Save folder in the settings ({settings}), or in the Save As "
      "window.  Before you change computers, save, quit "
      "and wait until that program has finished.\n\n"
      "If a planet changed on both computers, the sync program keeps two files, "
      "one with a longer name.  Lovelock tells you when it notices this and never "
      "deletes or replaces the other file by itself.  Load both, keep the one you "
      "want and delete or rename the other in your file manager.\n\n"
      "If a file is in use or only stored online, the planet you are playing "
      "stays in the game.  Try again once the sync program has finished.  Save "
      "backups stay in Lovelock's work folder.",
      "cloud sync onedrive dropbox nextcloud syncthing conflict copy online "
      "version share", NULL,
      "docs/CLOUD_SAVES.md; save_sync.c" },
    { "import_export", HOST_REF_SAVES, "Import and export",
      "Import and export in the Lovelock menu puts planets into one file, called "
      "a bundle, to take to another computer or to share.  Backups can go in "
      "too.  Save the running planet first: a bundle holds planets as they were "
      "last saved.\n\n"
      "When you import a bundle, Lovelock checks it and shows what is in it "
      "before it copies anything.  If you already have another planet with the "
      "same name, both are kept unless you choose otherwise.  A planet that is "
      "replaced goes to the backups first.\n\n"
      "A damaged bundle is refused as a whole.  Do not unpack a bundle and pack "
      "it again: Lovelock only reads the ones it made.",
      "bundle zip move transfer share copy other computer export import", NULL,
      "docs/SAVE_BUNDLES.md; save_bundle.c" },
    { "quick_saves", HOST_REF_SAVES, "Quick-save and quick-load",
      "Save the planet to one of three slots, or load it again, without a file "
      "window.  A message says when it is done, or why it did not work.\n\n"
      "A quick-save replaces what was in the slot, after making a backup if "
      "Save backups is on.  If the planet has changed since the last save or "
      "load, Lovelock asks before a quick-load replaces it.\n\n"
      "While one of the game's menus or windows waits for an answer, close it "
      "first.\n\n"
      "The slots are ordinary planet files in the folder work/quick, so Load "
      "Planet can open them too.  After a quick-load, Save Planet asks for a "
      "name.",
      "quicksave quickload slot fast save load hotkey",
      "quick_save_1 quick_save_2 quick_save_3 "
      "quick_load_1 quick_load_2 quick_load_3",
      "docs/SAVE_SERVICE.md; docs/QOL.md; save_ui.c" },
    { "backups", HOST_REF_SAVES, "Save backups",
      "When a save replaces a planet file, Lovelock first copies the old one to "
      "the backups folder inside its work folder.  If "
      "no copy can be made, an error page tells you, and the game still saves "
      "your planet.\n\n"
      "To go back, open Saved planets in the Lovelock menu ({overlay}), go to "
      "Backups and choose Restore.  You can put the backup back in its old place or "
      "make a new file of it.  A file that it replaces is backed up first.\n\n"
      "All copies are kept, unless you set a limit in the settings ({settings}), "
      "on the Saves tab.  Then older ones are removed, but never the newest copy "
      "that can be loaded, and never your own saves.\n\n"
      "You can also turn copies off there.  To clean up at once, choose Clean up on "
      "the Backups or Autosaves tab of Saved planets.  It shows first what would be "
      "removed and why the rest stays.",
      "undo restore copy safety clean up remove space disk", "clean_saves",
      "docs/AUTOSAVE.md; host_settings.c, save_backups; host_error.c, backup" },
    { "autosaves", HOST_REF_SAVES, "Autosaves",
      "Lovelock can save the planet by itself every few minutes, after a number "
      "of years on the planet, and when you quit.  Turn on Autosave in the "
      "settings ({settings}), on the Saves tab.\n\n"
      "Autosaves go to the folder work/autosaves.  The newest few for each planet "
      "name are kept.  To go back, load one from the Autosaves tab of Saved planets in "
      "the Lovelock menu ({overlay}), then use Save As to "
      "give the planet a file of its own.\n\n"
      "An autosave does not count as saving: your own file stays as it is, and "
      "Lovelock still asks about unsaved progress.  While a menu or a message of "
      "the game is open, the autosave waits.",
      "automatic save autosave rolling interval recover crash", NULL,
      "docs/AUTOSAVE.md; autosave.c" },
    { "recovery", HOST_REF_SAVES, "Recovery after a crash",
      "If Lovelock crashed or was ended from outside, it lists the autosaves and "
      "backups that are newer than your last save, right away or at the next start.  "
      "Choose Recover to load one, or Not now to go on without it.\n\n"
      "Recovering changes no file.  Use Save As to give the planet a file of its "
      "own.  The copies also stay in Saved planets in the Lovelock menu "
      "({overlay}).\n\n"
      "There is usually something to recover only if Autosave is on.  To turn the "
      "question off, use Offer recovery in the settings ({settings}), on the Saves "
      "tab.",
      "crash recover lost progress power failure killed", NULL,
      "docs/RECOVERY.md; page_recover.c" },
    { "snapshot", HOST_REF_SAVES, "Planet snapshots",
      "Snapshot in the File menu writes a picture of the whole planet map as "
      "one or four PCX files.  It is not a saved game, so you cannot load it "
      "again.  For a picture of the screen, take a screenshot.",
      "map picture pcx export image", NULL,
      "docs/PLAYTEST.md, snapshot; docs/SAVE_FORMAT.md, PCX" },
    { "quitting", HOST_REF_SAVES, "Quitting",
      "Choose Quit in the File menu.  If a planet is running, the game asks "
      "whether to save it, throw the changes away or keep playing.\n\n"
      "If you close the window instead, for example with Alt+F4, or choose Quit or "
      "Restart in the Lovelock menu ({overlay}), Lovelock asks the same when "
      "there is unsaved progress.",
      "exit close leave discard alt+f4 restart", NULL,
      "docs/PLAYTEST.md, clean quit; window 25 in docs/GUEST_UI.md; "
      "docs/SAVE_SERVICE.md, Leaving" },

    /* ---- Display and sound ---------------------------------------------- */
    { "fullscreen", HOST_REF_PICTURE_SOUND, "Fullscreen",
      "The shortcut switches between a window and the full screen.  Fullscreen "
      "is also in the settings ({settings}), on the Display tab.\n\n"
      "If you quit in fullscreen, Lovelock starts that way next time.  See "
      "Remembered window.",
      "window screen monitor display", "fullscreen",
      "host_settings.c, fullscreen; docs/QOL.md, Remembered window" },
    { "window_place", HOST_REF_PICTURE_SOUND, "Remembered window",
      "When you quit, Lovelock remembers where its window was, how large it "
      "was, and whether it was maximized or fullscreen.  The next start opens it "
      "the same way.  If that monitor is gone, the window opens on another one.\n\n"
      "To always start with the Scale and Fullscreen settings instead, turn off "
      "Remember window in the settings ({settings}), on the Display tab.  "
      "Resetting that tab forgets the saved place.",
      "position size monitor maximized fullscreen restore remember", NULL,
      "docs/QOL.md, Remembered window" },
    { "scale", HOST_REF_PICTURE_SOUND, "Window size",
      "Scale in the settings ({settings}) sets the size of the window, as a "
      "multiple of the game's picture.  Auto doubles it if that fits your "
      "screen.  Fit makes the window as large as whole multiples allow.\n\n"
      "You can also drag the edge of the window, and Lovelock remembers that "
      "size.  A larger window can give the "
      "game more room for its own windows.  How the picture fills the window is "
      "a separate setting: see Picture shape and filter.",
      "zoom resize larger small display scale fit", NULL,
      "docs/QOL.md, Window scaling, virtual workspace and fullscreen" },
    { "picture", HOST_REF_PICTURE_SOUND, "Picture shape and filter",
      "Settings on the Picture and Display tabs ({settings}) change how the "
      "picture looks in the window or on the full screen.\n\n"
      "Filter: Nearest shows exact pixels.  Sharp evens out pixels at odd sizes. "
      " CRT looks like an old monitor and needs a picture at least twice the "
      "original size; its scanlines, colours and curve can be tuned.\n\n"
      "Colours has sets for colour blindness and one with more contrast.  "
      "Brightness and Gamma work with every filter.\n\n"
      "Reduce motion hides the moving sound meters and shows fewer messages, for "
      "longer.  Auto follows Windows, KDE or GTK.\n\n"
      "Aspect: Square keeps pixels square.  4:3 makes them taller, as on "
      "monitors of the time.  Stretch fills all the space.\n\n"
      "Scaling: Integer uses only whole multiples, and Fit the largest picture "
      "that keeps its shape.  Auto fills a window but uses whole multiples in "
      "fullscreen.  Unlike Scale: Fit, Scaling: Fit never changes the size of "
      "the window.",
      "display filter aspect scaling crt scanlines sharp nearest 4:3 stretch "
      "integer fit black bars palette colour color blind protanopia "
      "deuteranopia tritanopia contrast brightness gamma curvature vignette mask dark "
      "reduce motion animation accessibility", NULL,
      "docs/QOL.md, Filter, aspect and scaling" },
    { "screenshot", HOST_REF_PICTURE_SOUND, "Screenshots",
      "A screenshot saves the game's picture in Lovelock's work folder, with "
      "the date and time as its name.  Lovelock's own pages are never in it, "
      "and the shortcuts do nothing while one is open.\n\n"
      "You can then copy the last screenshot, to paste it into another program "
      "(on Windows only), or show it in its folder.",
      "picture image png bmp capture clipboard paste folder find explorer",
      "screenshot screenshot_copy screenshot_reveal",
      "docs/QOL.md, F12 host screenshot" },
    { "volume", HOST_REF_PICTURE_SOUND, "Volume and mute",
      "Volume and Mute in the settings ({settings}) change everything you hear.  "
      "Each device you choose under Output device keeps its own volume.  "
      "To turn off only the music or only the sound effects, use the game's "
      "Options menu.",
      "sound audio music effects loud quiet silent", NULL,
      "host_settings.c, volume and mute; docs/AUDIO.md, section 10; "
      "docs/GUEST_UI.md, Options menu" },
    { "speech", HOST_REF_PICTURE_SOUND, "Reading menus aloud",
      "Lovelock can read its own menus, settings, this reference, the guide and "
      "its messages aloud.  Turn on Read menus aloud in the settings ({settings}), "
      "on the Audio tab, or press {speech}.  Reading speed is below it.\n\n"
      "Each step you take interrupts what is being read.  {speech_read} reads the "
      "whole page again.\n\n"
      "The picture of the game itself, with its windows and menus, cannot be read "
      "aloud, and screen readers cannot read it either.\n\n"
      "The voice comes from your system and needs no network.",
      "voice speech speak blind accessibility screen reader narrator tts",
      "speech speech_read", "docs/SPEECH.md" },
    { "auto_mute", HOST_REF_PICTURE_SOUND, "Silence in the background",
      "Lovelock can go silent by itself while you do something else.  Both ways "
      "are off at first.\n\n"
      "Mute minimized in the settings ({settings}), on the Audio tab, silences "
      "the game while its window is minimized.\n\n"
      "The enhancement mute-focus silences it whenever another window is active. "
      " Add it on the Enhancements tab; it needs a restart.\n\n"
      "The sound comes back when you return, unless you muted the game "
      "yourself.  The Mute setting tells you why the game is silent.",
      "mute minimize minimized unfocused focus background inactive quiet", NULL,
      "docs/AUDIO.md, Mute sources" },
    { "sound_levels", HOST_REF_PICTURE_SOUND, "Sound levels",
      "The Audio tab of the settings ({settings}) has a level for each kind of "
      "sound hardware.  Balance turns the left or right side down, and Mono "
      "plays everything on both sides.  Limiter turns loud peaks down so that "
      "they do not distort.  In PC speaker mode, Speaker tone can "
      "make the buzz softer.",
      "audio mixer gain balance mono limiter stereo tone buzz", NULL,
      "docs/AUDIO.md, section 7; host_settings.c" },
    { "sound_device", HOST_REF_PICTURE_SOUND, "Sound hardware",
      "SimEarth was made for several kinds of sound hardware, and each sounds "
      "different.  Sound in the settings ({settings}) chooses which one Lovelock "
      "imitates.  Auto uses AdLib if your game is set to the PC speaker.  A "
      "change needs a restart.",
      "audio adlib blaster speaker covox tandy music", NULL,
      "docs/AUDIO.md; host_settings.c, sound" },
    { "output_device", HOST_REF_PICTURE_SOUND, "Output device",
      "Output device in the settings ({settings}), on the Audio tab, chooses "
      "which speakers or headphones Lovelock plays on.  It changes at once, and "
      "Play test tone lets you hear where the sound goes.\n\n"
      "If you unplug the chosen device, the system default takes over.  When it "
      "is plugged in again, Lovelock goes back to it.\n\n"
      "With System default, Lovelock plays where your system's sound settings "
      "say.",
      "speakers headphones headset usb bluetooth audio sound unplugged silent",
      NULL,
      "docs/AUDIO.md, section 9; page_audio.c" },
    { "latency", HOST_REF_PICTURE_SOUND, "Latency and crackling",
      "Latency in the settings ({settings}), on the Audio tab, is how much sound "
      "Lovelock prepares ahead.  If the sound crackles or has gaps, choose high "
      "or very-high.  You then hear everything a little later.  Low reacts "
      "sooner but needs a computer that is not busy.",
      "audio sound delay lag buffer crackle stutter gaps", NULL,
      "docs/AUDIO.md, section 9; host_settings.c, audio_latency" },

    /* ---- Playing SimEarth ----------------------------------------------- */
    { "new_planet", HOST_REF_PLAYING, "Starting a planet",
      "Choose New Planet in the File menu.  Pick a mode: Easy, Average or "
      "Hard, or Experimental for unlimited energy.  Then pick a random world or "
      "one of the ready-made planets: Aquarium, Stag Nation, two "
      "Earths, Mars, Venus and DaisyWorld.\n\n"
      "The game may first ask a question from its printed manual.  Leave the "
      "answer empty and choose Continue: Lovelock fills it in.",
      "new game begin scenario copy protection question difficulty random "
      "mode easy average hard experimental", NULL,
      "docs/PLAYTEST.md, file_actions and game_modes; docs/SIMULATION.md, "
      "section 2; docs/STATUS.md, copy protection" },
    { "speed", HOST_REF_PLAYING, "Game speed",
      "The Speed menu sets how fast time passes.  Fast, Moderate, Slow and "
      "Pause belong to the original game.  Lovelock adds Ultra Fast, which is "
      "about twice as fast as Fast, and Uncapped, which runs as fast as your "
      "computer can.\n\n"
      "The shortcuts above go through the same speeds.  While the game is "
      "paused, slower and faster choose the speed it continues at.  Turbo runs "
      "Uncapped as long as you hold the key.  A short message shows the "
      "result.  They need a planet, and do nothing while the game "
      "asks you something.\n\n"
      "The game's own keys work too: 0 Pause, 1 Slow, 2 Moderate, 3 Fast.",
      "pause fast slow uncapped ultra turbo time stop resume digits",
      "pause speed_down speed_up turbo",
      "docs/MENU_SPEED.md; docs/QOL.md, Speed shortcuts" },
    { "date", HOST_REF_PLAYING, "Reading the date",
      "The date shows how old the planet is.  In the Speed menu, Absolute Date "
      "shows the full age.  Relative Date shows a shorter number in a unit that "
      "suits the time scale.",
      "year age clock absolute relative calendar", NULL,
      "docs/GUEST_ABI.md, Date text; docs/PLAYTEST.md, speed_dates" },
    { "energy", HOST_REF_PLAYING, "Omega energy",
      "Omega energy is what you pay with when you change the planet.  Painting "
      "land, placing life or cities and moving the model sliders all cost some.  "
      "It comes back while time runs, but not while the game is paused.\n\n"
      "If something costs more than you have, the game refuses and nothing "
      "changes.  How much you can have depends on the mode you chose in New "
      "Planet: 5,000 in Easy, 2,000 in Average and Hard, and no limit in "
      "Experimental.",
      "omega budget cost points money easy average hard experimental", NULL,
      "docs/SAVE_FORMAT.md, chunk 91 and OMEGA energy; docs/PLAYTEST.md, energy_controls "
      "and map_paint; docs/SIMULATION.md, section 1" },
    { "editing", HOST_REF_PLAYING, "Changing the planet",
      "Edit in the Windows menu shows part of the map close up, with tools "
      "beside it.  You can paint land, place life, cities and machines, or "
      "start a disaster.  Hold the button and drag to paint.\n\n"
      "Some things are allowed only in certain time scales.  The game tells you "
      "when that is the case and takes no energy.",
      "edit tools paint terrain place terraform", NULL,
      "docs/PLAYTEST.md, map_paint and tool_palettes" },
    { "undo", HOST_REF_PLAYING, "Undoing land edits",
      "Lovelock can take back painting, raising and lowering land in the Edit "
      "window.  This is an experiment and off until you turn it on in the "
      "settings ({settings}), on the Enhancements tab.\n\n"
      "Each step is one stroke, from pressing the button to letting go, and you "
      "get its energy back.  Pause the game before you edit.  While time runs, "
      "the planet changes the same land, and undo leaves those spots alone.\n\n"
      "Placing, moving and events cannot be undone.  Using one of them, loading "
      "a planet or reaching a new time scale clears the list.",
      "undo redo take back mistake paint raise lower revert", "undo redo",
      "docs/MAP_UNDO.md" },
    { "disasters", HOST_REF_PLAYING, "Disasters",
      "The game starts random events on the map as time passes.  You can also "
      "cause trouble yourself: the tools of the Edit window offer hurricanes, "
      "tidal waves, meteors, volcanoes, earthquakes, fires, plagues and atomic "
      "tests.",
      "event hurricane tidal wave meteor volcano earthquake fire plague atomic",
      NULL, "docs/PLAYTEST.md, tool_palettes; docs/SIMULATION.md, section 3, "
      "random map events" },
    { "map", HOST_REF_PLAYING, "Map layers",
      "The buttons beside the map choose what it shows.  One group shows the "
      "surface and what lives on it, such as biomes, life, cities and events.  "
      "The other shows forces such as heat, rainfall, winds and sea currents.  "
      "Some can be shown together.",
      "map view layer overlay buttons heat rain wind", NULL,
      "docs/PLAYTEST.md, in_game_controls and climate_layers" },
    { "map_inspector", HOST_REF_PLAYING, "Map inspector",
      "The map inspector tells you what is at the spot under the pointer in the "
      "Map and Edit windows: the surface, its height, the weather, life and "
      "more.  Choose pointer for a small box beside the pointer, or pinned for "
      "a panel with every value and a color key.\n\n"
      "It is off until you turn it on in the settings ({settings}), on the "
      "Enhancements tab.",
      "cell tile info tooltip legend values", NULL, "docs/MAP_INSPECTOR.md" },
    { "map_viewer", HOST_REF_PLAYING, "Map viewer",
      "The map viewer shows one map layer at a time, as large as your window. "
      " Open the Lovelock menu ({overlay}) and choose Map viewer.\n\n"
      "Pick a layer from the list.  The mouse wheel zooms, dragging moves the "
      "map, and pointing at a spot tells you what is there.  Fit shows the whole "
      "planet again, Grid adds numbered lines, and Export PNG saves the layer as "
      "a picture in Lovelock's work folder.\n\n"
      "It only shows the planet.  To change it, use the game's Edit window.  "
      "The colors are Lovelock's own, not the game's.",
      "layers zoom grid legend export png picture terrain biomes", NULL,
      "docs/MAP_VIEWER.md" },
    { "globe", HOST_REF_PLAYING, "Globe",
      "Globe in the Windows menu shows the planet as a turning ball.",
      "sphere world window", NULL,
      "docs/GUEST_UI.md, window 9; AGENTS.md, Globe animation" },
    { "models", HOST_REF_PLAYING, "Planet models",
      "The Models menu opens four control panels: Geosphere for the ground, "
      "Atmosphere for the air, Biosphere for life and Civilization for its "
      "people.  Moving a slider changes how that part of the planet works and "
      "costs omega energy for every step.",
      "geosphere atmosphere biosphere civilization slider control panel", NULL,
      "docs/GUEST_UI.md, Menus; docs/PLAYTEST.md, model_views and "
      "energy_controls" },
    { "history", HOST_REF_PLAYING, "History graph",
      "History in the Windows menu draws how the planet has changed.  You can "
      "choose from fifteen values, among them gases, temperatures, rainfall, "
      "population, fuels, war and pollution.",
      "chart graph past trend co2 oxygen methane", NULL,
      "docs/SAVE_FORMAT.md, history buffer; docs/PLAYTEST.md, history_graph" },
    { "dashboard", HOST_REF_PLAYING, "Planet dashboard",
      "The dashboard draws the values of the History graph in one large chart.  "
      "You can show several together and read out older points.  Export CSV and "
      "Export PNG save them as a table or a picture in Lovelock's work "
      "folder.\n\n"
      "Open the Lovelock menu ({overlay}) and choose Planet dashboard.",
      "chart graph statistics export csv png history", NULL,
      "docs/OVERLAY.md, Planet dashboard" },
    { "graphs", HOST_REF_PLAYING, "Graphs and report",
      "The Graphs menu compares what the planet is made of now: the gases in "
      "its air, its biomes, its kinds of life and its levels of technology.  "
      "Report in the Windows menu sums up the planet in words and numbers.",
      "chart air sample biomes life-forms technology report status", NULL,
      "docs/GUEST_UI.md, windows 14 to 17 and 21; docs/PLAYTEST.md, "
      "graph_views and climate_layers" },
    { "event_log", HOST_REF_PLAYING, "Event log",
      "The event log lists what has happened since you started or loaded the "
      "planet, with the date: new life, new time scales, alerts, wars and "
      "events on the map.  It also works when Messages is off.  Something that "
      "keeps happening is listed once, with how many times.\n\n"
      "Open the Lovelock menu ({overlay}) and choose Event log.  Left and Right choose what is listed, and Dismiss takes an entry "
      "off the list without changing the planet.\n\n"
      "Show new events, in the settings ({settings}) on the Enhancements tab, also shows each new one for a "
      "moment while you play.",
      "notification notice message history news alert war toast", NULL,
      "docs/EVENT_LOG.md" },
    { "assists", HOST_REF_PLAYING, "Assists",
      "Assists make the planet you are playing easier.  Open the Lovelock menu "
      "({overlay}) and choose Assists.  Have fewer random disasters or none, or "
      "get back at once the energy you spend.\n\n"
      "The menu and the window title show when an assist is on.  Assists end when "
      "you start or load a planet or close Lovelock, and are never saved.",
      "assist sandbox easy easier cheat relax disasters energy unlimited help",
      NULL, "docs/ASSISTS.md" },
    { "messages", HOST_REF_PLAYING, "Messages",
      "The game stops to tell you about important changes.  Press Enter to "
      "continue.  Messages in the Options menu turns them on or off.",
      "notice popup news events options", NULL,
      "docs/PLAYTEST.md, long_simulation; docs/GUEST_UI.md, Options menu" },

    /* ---- Planet and climate --------------------------------------------- */
    { "time_scales", HOST_REF_PLANET, "Time scales",
      "A planet goes through four time scales.  One step of time lasts\n"
      "7,500,000 years in the Geologic,\n"
      "250,000 years in the Evolution,\n"
      "10 years in the Civilized and\n"
      "a tenth of a year in the Technology time scale.\n\n"
      "Each has its own goal: first complex life, then the use of fire, then "
      "industry, and at last travel to other stars.  When a new age begins, the "
      "time scale changes by itself.  If life or civilization is lost, it can "
      "go back.",
      "geologic evolution civilized technology era age years goal task", NULL,
      "docs/SIMULATION.md, section 2; task names in SIMEARTH.EXE" },
    { "old_age", HOST_REF_PLANET, "The end of a planet",
      "A planet can live for 10,000 million years.  After that it dies of old "
      "age, and you need to start or load another one.",
      "death die over lifetime", NULL,
      "docs/SIMULATION.md, section 2; docs/SAVE_FORMAT.md, chunk 94" },
    { "biomes", HOST_REF_PLANET, "Biomes",
      "A biome is a kind of landscape with its own plants, such as desert, "
      "grassland, forest, jungle or swamp.  Each spot gets its biome from its "
      "temperature, its rainfall and its height above the sea.  When the "
      "climate changes, biomes change too.",
      "desert grass forest jungle swamp arctic boreal rock plants", NULL,
      "docs/MODULES.md, cell_biome_classify; docs/PLAYTEST.md, tool_palettes" },
    { "temperature", HOST_REF_PLANET, "Temperature",
      "Air and sea each have their own temperature.  More heat from the sun "
      "warms both.  Winds carry heat across the planet, so a change in one "
      "place is felt in others.",
      "heat sun solar warm cold air sea climate", NULL,
      "docs/SIMULATION.md, sections 4 to 6" },
    { "rainfall", HOST_REF_PLANET, "Rainfall",
      "Warm seas bring rain, and winds carry the moisture onto land.  More rain "
      "changes the biomes, and that changes the temperature in turn.  A small "
      "push can therefore have large effects later.",
      "rain water wet dry moisture climate", NULL,
      "docs/SIMULATION.md, section 6, Example: scale rainfall" },
    { "currents", HOST_REF_PLANET, "Winds and sea currents",
      "Winds arise between warm and cool air and carry heat and moisture.  Sea "
      "currents depend on how deep the water is.  Some events at sea drift along "
      "with the currents.",
      "wind air ocean seaflow current", NULL,
      "docs/SIMULATION.md, sections 5 and 7" },
    { "drift", HOST_REF_PLANET, "Moving continents",
      "Continents move, and land rises and sinks, in the Geologic and Evolution "
      "time scales.  Later steps of time are too short, so the land then stays "
      "in place unless something else changes it.",
      "continental drift plates mountains geology magma", NULL,
      "docs/SIMULATION.md, section 3" },
    { "sea_level", HOST_REF_PLANET, "Sea level and ice",
      "The sea level depends on the shape of the land and on how much ice there "
      "is.  As ice forms or melts, coasts can move.",
      "ocean flood ice coast water melt", NULL,
      "docs/SIMULATION.md, section 4, sea_level_recompute and "
      "ice_sea_level_offset_update" },
    { "gaia", HOST_REF_PLANET, "Gaia",
      "Gaia is the idea that living things and their planet shape each other, "
      "and together can keep the planet fit for life.  The scientist James "
      "Lovelock proposed it.  You can see such links in the game: rain changes "
      "the biomes, and the biomes change the climate.\n\n"
      "The game also has a Gaia window, in the Windows menu.",
      "theory lovelock balance living planet", NULL,
      "general knowledge; docs/SIMULATION.md, section 6; docs/GUEST_UI.md, "
      "window 28" },
    { "daisyworld", HOST_REF_PLANET, "DaisyWorld",
      "DaisyWorld is a small experiment instead of a full planet.  Daisies grow "
      "on it while its temperature changes.  It has no rain, currents or "
      "civilization, so you can watch life and temperature on their own.",
      "daisy daisies gaia lovelock experiment", NULL,
      "docs/SIMULATION.md, section 3, DaisyWorld" },

    /* ---- Life and civilization ------------------------------------------ */
    { "life", HOST_REF_LIFE, "Life",
      "Complex life is the first goal on a young planet.  Life then develops "
      "into many classes, and Life-Forms in the Graphs menu compares them.  The exact rules for how life spreads and "
      "changes are not fully known, so this reference does not guess.",
      "animals species evolution classes creatures", NULL,
      "docs/SIMULATION.md, sections 2 and 7" },
    { "biomass", HOST_REF_LIFE, "Biomass and diversity",
      "Biomass is the amount of life on the planet.  Diversity describes its "
      "variety.  Both are in the History graph.  In the Evolution "
      "time scale, a planet with too little biomass can fall back to the "
      "Geologic one.",
      "life amount kinds variety", NULL,
      "docs/SAVE_FORMAT.md, chunks 56 and 57; docs/SIMULATION.md, Selector "
      "changes" },
    { "civilization", HOST_REF_LIFE, "Civilization",
      "When intelligent life appears, it builds cities.  Technology then grows "
      "from the Stone Age through bronze, iron and industry to the Nanotech "
      "Age.  A civilization can also slip back or be lost.",
      "city cities technology stone bronze iron industrial nanotech people",
      NULL, "docs/SIMULATION.md, Selector changes; docs/PLAYTEST.md, map_paint" },
    { "fuels", HOST_REF_LIFE, "Fossil and atomic fuel",
      "In the Geologic and Evolution time scales, the planet builds up "
      "reserves of fuel.  More life means more fossil fuel, and more land means "
      "more atomic fuel.  A civilization draws on these reserves, and they play "
      "a part in its wars.",
      "fossils atomic nuclear energy coal oil war", NULL,
      "docs/SIMULATION.md, section 4, fuel_reserve_update (not called in "
      "selectors 3, 4 and 6); docs/SAVE_FORMAT.md, chunks 51 and 52" },
    { "terraforming", HOST_REF_LIFE, "Mars and Venus",
      "On Mars and Venus the task is different: change the planet until people "
      "can settle there.  Time moves in the small steps of the Technology time "
      "scale.  Once there is enough life and a large enough population, they go "
      "on like other planets.",
      "terraform colonize mars venus", NULL,
      "docs/SIMULATION.md, section 2, terraform_complete_check; task "
      "names in SIMEARTH.EXE" },
};

enum { ENTRIES = sizeof g_entries / sizeof g_entries[0] };
typedef char entries_fit[ENTRIES <= HOST_REFERENCE_OWN_MAX ? 1 : -1];

static const HostReferenceEntry *g_extra;
static int g_extra_n;
static unsigned g_revision;

void host_reference_set_extra(const HostReferenceEntry *list, int n)
{
    g_extra = list;
    g_extra_n = !list || n < 0 ? 0 :
                n > HOST_REFERENCE_EXTRA_MAX ? HOST_REFERENCE_EXTRA_MAX : n;
    g_revision++;
}

unsigned host_reference_revision(void) { return g_revision; }

int host_reference_count(void) { return ENTRIES + g_extra_n; }

const HostReferenceEntry *host_reference_entry(int index)
{
    if (index < 0 || index >= host_reference_count()) return NULL;
    return index < ENTRIES ? &g_entries[index] : &g_extra[index - ENTRIES];
}

int host_reference_find(const char *id)
{
    for (int i = 0; id && i < host_reference_count(); i++)
        if (!strcmp(host_reference_entry(i)->id, id)) return i;
    return -1;
}

const char *host_reference_category(HostReferenceCategory c)
{
    switch (c) {
        case HOST_REF_LOVELOCK:
            return host_text("reference.category.lovelock", "Lovelock");
        case HOST_REF_SAVES:
            return host_text("reference.category.saves", "Saving and loading");
        case HOST_REF_PICTURE_SOUND:
            return host_text("reference.category.picture_sound",
                             "Display and sound");
        case HOST_REF_PLAYING:
            return host_text("reference.category.playing", "Playing SimEarth");
        case HOST_REF_PLANET:
            return host_text("reference.category.planet", "Planet and climate");
        case HOST_REF_LIFE:
            return host_text("reference.category.life", "Life and civilization");
        case HOST_REF_PACKS:
            return host_text("reference.category.packs", "From extension packs");
        case HOST_REF_CATEGORIES:
            break;
    }
    return "";
}

static const char *entry_text(int index, const char *part, const char *english)
{
    char key[80];
    if (index >= ENTRIES) return english;
    snprintf(key, sizeof key, "reference.%s.%s", g_entries[index].id, part);
    return host_text(key, english);
}

const char *host_reference_title(int index)
{
    const HostReferenceEntry *e = host_reference_entry(index);
    return e ? entry_text(index, "title", e->title) : "";
}

static void append(char *out, size_t outsz, size_t *n, const char *s, size_t len)
{
    if (*n + len >= outsz) len = outsz - 1 - *n;
    memcpy(out + *n, s, len);
    *n += len;
    out[*n] = '\0';
}

/* The next id of a space-separated list; 0 at its end (or for NULL). */
static int next_id(const char **list, char *id, size_t idsz)
{
    if (!*list) return 0;
    *list += strspn(*list, " ");
    size_t len = strcspn(*list, " ");
    snprintf(id, idsz, "%.*s", (int)len, *list);
    *list += len;
    return len > 0;
}

static const char *shortcut_text(int action, char *buf, size_t bufsz)
{
    if (host_action_binding(action, 0).kind == HOST_BIND_NONE &&
        host_action_binding(action, 1).kind == HOST_BIND_NONE)
        return host_text("reference.no_shortcut", "no shortcut");
    return host_action_text(action, buf, bufsz);
}

const char *host_reference_body(int index, char *out, size_t outsz)
{
    char buf[96];
    size_t n = 0;
    out[0] = '\0';
    const HostReferenceEntry *e = host_reference_entry(index);
    if (!e) return out;
    const char *list = e->actions;
    int several = list && strchr(list, ' ');
    char id[40];
    int action;
    while (next_id(&list, id, sizeof id)) {
        if ((action = host_action_find(id)) < 0) continue;
        const char *label = several ? host_action_label(action) :
                            host_text("reference.shortcut", "Shortcut");
        const char *keys = shortcut_text(action, buf, sizeof buf);
        append(out, outsz, &n, label, strlen(label));
        append(out, outsz, &n, ": ", 2);
        append(out, outsz, &n, keys, strlen(keys));
        append(out, outsz, &n, "\n", 1);
    }
    if (n) append(out, outsz, &n, "\n", 1);
    const char *s = entry_text(index, "body", e->body);
    while (*s) {
        size_t len = strcspn(s, "{");
        append(out, outsz, &n, s, len);
        s += len;
        if (!*s) break;
        const char *end = strchr(s, '}');
        if (!end || (size_t)(end - s) > sizeof id) {
            append(out, outsz, &n, s++, 1);
            continue;
        }
        snprintf(id, sizeof id, "%.*s", (int)(end - s - 1), s + 1);
        action = host_action_find(id);
        const char *keys = action >= 0 ? shortcut_text(action, buf, sizeof buf) :
                           host_text("reference.no_shortcut", "no shortcut");
        append(out, outsz, &n, keys, strlen(keys));
        s = end + 1;
    }
    return out;
}

/* ---- search -------------------------------------------------------------- */

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static int contains(const char *text, const char *word, size_t len)
{
    for (; *text; text++) {
        size_t i = 0;
        while (i < len && text[i] && lower(text[i]) == lower(word[i])) i++;
        if (i == len) return 1;
    }
    return 0;
}

/* 2 = every word is in the title, 1 = in the topic, 0 = no match. */
static int match(int index, const char *query)
{
    char body[HOST_REFERENCE_BODY_MAX];
    const HostReferenceEntry *e = host_reference_entry(index);
    const char *title = host_reference_title(index);
    int rank = 2;
    host_reference_body(index, body, sizeof body);
    for (query += strspn(query, " "); *query; query += strspn(query, " ")) {
        size_t len = strcspn(query, " ");
        if (!contains(title, query, len)) {
            rank = 1;
            if (!contains(e->words, query, len) && !contains(body, query, len) &&
                !contains(host_reference_category(e->category), query, len))
                return 0;
        }
        query += len;
    }
    return rank;
}

int host_reference_search(const char *query, int *out, int cap)
{
    unsigned char rank[HOST_REFERENCE_MAX];
    int n = 0, all = host_reference_count();
    for (int i = 0; i < all; i++) rank[i] = (unsigned char)match(i, query);
    for (int want = 2; want > 0; want--)
        for (int i = 0; i < all; i++)
            if (rank[i] == want && n < cap) out[n++] = i;
    return n;
}

int host_reference_describes(const char *action)
{
    char id[40];
    for (int i = 0; i < ENTRIES; i++)
        for (const char *list = g_entries[i].actions;
             next_id(&list, id, sizeof id); )
            if (!strcmp(id, action)) return 1;
    return 0;
}

const char *host_reference_missing_action(void)
{
    for (int a = 0; a < host_action_count(); a++)
        if (!host_reference_describes(host_action(a)->id))
            return host_action(a)->id;
    return NULL;
}
