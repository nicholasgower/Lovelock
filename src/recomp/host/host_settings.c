/*
 * host_settings.c - the host settings table and everything driven by it.
 * See host_settings.h.
 */
#ifndef _WIN32
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700       /* setenv, realpath, fchmod */
#endif
#endif
#include "host_settings.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <process.h>
#define getpid _getpid
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

/* ---- the table ----------------------------------------------------------- */

static const HostChoice g_scale_choices[] = {
    { "auto", NULL }, { "1", NULL }, { "2", NULL }, { "3", NULL },
    { "fit", NULL }, { NULL, NULL }
};
/* The Wii U build always keeps square pixels and is not filtered. */
#ifdef __WIIU__
#define DISPLAY_HELP(text) "Has no effect on Wii U."
#else
#define DISPLAY_HELP(text) text
#endif

/* In the order of HostFilter, HostAspect and HostFit in host_present.h. */
static const HostChoice g_display_filter_choices[] = {
    { "nearest", NULL }, { "sharp", NULL }, { "crt", NULL }, { NULL, NULL }
};
/* In the order of HostPalette (host_palette.h). */
static const HostChoice g_palette_choices[] = {
    { "original", "none off" }, { "protanopia", "protan" },
    { "deuteranopia", "deutan" }, { "tritanopia", "tritan" },
    { "high-contrast", "contrast" }, { NULL, NULL }
};
/* In the order of HostMotion (host_motion.h). */
static const HostChoice g_motion_choices[] = {
    { "auto", NULL }, { "on", "true yes 1" }, { "off", "false no 0" }, { NULL, NULL }
};
static const HostChoice g_display_aspect_choices[] = {
    { "square", NULL }, { "4:3", "4x3" }, { "stretch", NULL }, { NULL, NULL }
};
static const HostChoice g_display_scaling_choices[] = {
    { "auto", NULL }, { "integer", NULL }, { "fit", NULL }, { NULL, NULL }
};
static const HostChoice g_sound_choices[] = {
    { "auto", "default" }, { "config", "cfg" }, { "adlib", "opl2 a" },
    { "sb", "soundblaster sound-blaster b" }, { "pc", "speaker i" },
    { "covox", "ay ay8930 c" }, { "tandy", "sn76489 t" },
    { "none", "silent n" }, { NULL, NULL }
};
/* audio.c reads the same names and AudioSpeakerTone has the same order. */
static const HostChoice g_speaker_tone_choices[] = {
    { "authentic", NULL }, { "softened", NULL }, { "low-pass", NULL },
    { NULL, NULL }
};
/* In AudioLatency order (audio_output.h). */
static const HostChoice g_latency_choices[] = {
    { "low", NULL }, { "normal", NULL }, { "high", NULL },
    { "very-high", NULL }, { NULL, NULL }
};
static const HostChoice g_start_choices[] = {   /* HOST_START_* */
    { "title", NULL }, { "last", NULL }, { "recent", "recents list" }, { NULL, NULL }
};
static const HostChoice g_screenshot_choices[] = {
    { "png", NULL }, { "bmp", NULL }, { NULL, NULL }
};

/* In HostLook order (host_theme.h). */
static const HostChoice g_contrast_choices[] = {
    { "auto", NULL }, { "normal", NULL }, { "high", NULL }, { NULL, NULL }
};
static const HostChoice g_text_size_choices[] = {
    { "auto", NULL }, { "normal", NULL }, { "large", NULL }, { NULL, NULL }
};

/* The catalogs in host_text.c. */
static const HostChoice g_language_choices[] = {
    { "auto", NULL }, { "en", "english" }, { "de", "german deutsch" }, { NULL, NULL }
};

/* In MapInspectorMode order. */
static const HostChoice g_pointer_size_choices[] = {
    { "normal", NULL }, { "large", NULL }, { "huge", NULL }, { NULL, NULL }
};
static const HostChoice g_inspector_choices[] = {
    { "off", NULL }, { "pointer", NULL }, { "pinned", NULL }, { NULL, NULL }
};

/* In the order of g_years in autosave.c. */
static const HostChoice g_autosave_years_choices[] = {
    { "off", "0 none" }, { "10", NULL }, { "100", NULL }, { "1000", "1k" },
    { "10k", "10000" }, { "100k", "100000" }, { "1m", "1000000" },
    { "10m", "10000000" }, { "100m", "100000000" }, { "1b", "1000000000" },
    { NULL, NULL }
};
/* Saves are not written atomically there (save_txn.h). */
#ifdef __WIIU__
#define AUTOSAVE_HELP(text) "Has no effect on Wii U."
#else
#define AUTOSAVE_HELP(text) text
#endif

/* Backups kept of each planet file if the player sets nothing; "0" keeps all.  Texts
 * that name it too: reference_entries.c "backups", docs/AUTOSAVE.md, docs/OVERLAY.md. */
#define BACKUP_KEEP_DEFAULT "0"

static const HostSetting g_settings[HOST_UI_SET_COUNT] = {
    [HOST_UI_SET_SCALE] = {
        .key = "scale", .label = "Scale",
        .help = "Window size as a multiple of the game picture.  Auto uses 2x "
                "when it fits the screen; fit uses the largest size that does.",
        .tab = HOST_TAB_DISPLAY, .type = HOST_TYPE_ENUM,
        .def = "auto", .safe = "1", .choices = g_scale_choices,
        .cli_value = "--scale", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --scale auto|1|2|3|fit  integer window scale (default: auto = 2x if\n"
        "                          it fits, else 1x; fit = largest integer scale)\n",
        .prefs_line =
        "# scale = fit            # auto | 1 | 2 | 3 | fit (auto: 2x if it fits, else 1x)\n",
        .apply = host_apply_scale,
    },
    [HOST_UI_SET_FULLSCREEN] = {
        .key = "fullscreen", .label = "Fullscreen",
        .help = "Fill the screen without a window border.  F11 and Alt+Enter "
                "do not change this setting; see Remember window.",
        .tab = HOST_TAB_DISPLAY, .type = HOST_TYPE_BOOL, .def = "false",
        .cli_on = "--fullscreen", .cli_off = "--windowed",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --fullscreen            start in borderless/desktop fullscreen\n"
        "  --windowed              start windowed (default)\n",
        .prefs_line =
        "# fullscreen = false     # true/false, on/off, 1/0\n",
        .apply = host_apply_fullscreen,
    },
    [HOST_UI_SET_REMEMBER_WINDOW] = {
        .key = "remember_window", .label = "Remember window",
        .help = "Reopen the window where you closed it: monitor, place, size "
                "and fullscreen.",
        .tab = HOST_TAB_DISPLAY, .type = HOST_TYPE_BOOL, .def = "true",
        .cli_on = "--remember-window", .cli_off = "--no-remember-window",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --remember-window / --no-remember-window\n"
        "                          reopen the window as it was closed (default\n"
        "                          on; --scale, --display-aspect, --fullscreen\n"
        "                          and --windowed win and are not remembered)\n",
        .prefs_line =
        "# remember_window = on   # reopen the window where it was closed\n"
        "\n",
        .apply = host_apply_remember_window,
    },
    [HOST_UI_SET_DISPLAY_FILTER] = {
        .key = "display_filter", .label = "Filter",
        .help = DISPLAY_HELP(
                "Nearest shows exact pixels.  Sharp evens out odd window "
                "sizes.  CRT looks like an old monitor; tune it below."),
        .tab = HOST_TAB_PICTURE, .type = HOST_TYPE_ENUM,
        .def = "nearest", .choices = g_display_filter_choices,
        .env = "SIMEARTH_DISPLAY_FILTER",
        .cli_value = "--display-filter", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --display-filter nearest|sharp|crt\n"
        "                          how the picture is scaled (default nearest;\n"
        "                          env SIMEARTH_DISPLAY_FILTER)\n",
        .prefs_line =
        "# display_filter = nearest # nearest | sharp | crt\n",
        .apply = host_apply_display_filter,
    },
    [HOST_UI_SET_DISPLAY_ASPECT] = {
        .key = "display_aspect", .label = "Aspect",
        .help = DISPLAY_HELP(
                "Square pixels, pixels shaped as on a 4:3 monitor, or stretch "
                "to fill.  4:3 makes the window taller."),
        .tab = HOST_TAB_DISPLAY, .type = HOST_TYPE_ENUM,
        .def = "square", .choices = g_display_aspect_choices,
        .env = "SIMEARTH_DISPLAY_ASPECT",
        .cli_value = "--display-aspect", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --display-aspect square|4:3|stretch\n"
        "                          pixel shape (default square; env\n"
        "                          SIMEARTH_DISPLAY_ASPECT)\n",
        .prefs_line =
        "# display_aspect = square # square | 4:3 | stretch\n",
        .apply = host_apply_display_aspect,
    },
    [HOST_UI_SET_DISPLAY_SCALING] = {
        .key = "display_scaling", .label = "Scaling",
        .help = DISPLAY_HELP(
                "Auto fills a window, with whole-number sizes in fullscreen.  "
                "Integer always uses those; fit is largest.  Not for stretch."),
        .tab = HOST_TAB_DISPLAY, .type = HOST_TYPE_ENUM,
        .def = "auto", .choices = g_display_scaling_choices,
        .env = "SIMEARTH_DISPLAY_SCALING",
        .cli_value = "--display-scaling", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --display-scaling auto|integer|fit\n"
        "                          picture size in the window (default auto;\n"
        "                          no effect with --display-aspect stretch;\n"
        "                          env SIMEARTH_DISPLAY_SCALING)\n",
        .prefs_line =
        "# display_scaling = auto # auto | integer | fit\n"
        "\n",
        .apply = host_apply_display_scaling,
    },
    [HOST_UI_SET_PALETTE] = {
        .key = "palette", .label = "Colours",
        .help = DISPLAY_HELP(
                "Sets for colour blindness or more contrast in the game; for "
                "menus, see Menu contrast.  Boxes: old colours above, new below."),
        .tab = HOST_TAB_PICTURE, .type = HOST_TYPE_ENUM,
        .def = "original", .choices = g_palette_choices,
        .env = "SIMEARTH_PALETTE",
        .cli_value = "--palette", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --palette original|protanopia|deuteranopia|tritanopia|high-contrast\n"
        "                          colours for colour blindness or more contrast\n"
        "                          (default original; env SIMEARTH_PALETTE)\n",
        .prefs_line =
        "# palette = original     # original | protanopia | deuteranopia |\n"
        "                         # tritanopia | high-contrast\n",
        .apply = host_apply_palette,
    },
    [HOST_UI_SET_CRT_SCANLINES] = {
        .key = "crt_scanlines", .label = "Scanlines",
        .help = DISPLAY_HELP(
                "For the CRT filter: dark lines between the rows; 0 is off.  "
                "Needs a picture at least twice the original size."),
        .tab = HOST_TAB_PICTURE, .type = HOST_TYPE_INT,
        .def = "40", .min = 0, .max = 100, .step = 5,
        .env = "SIMEARTH_CRT_SCANLINES",
        .cli_value = "--crt-scanlines", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --crt-scanlines 0..100  dark lines of the crt filter (default 40;\n"
        "                          0 = off; env SIMEARTH_CRT_SCANLINES)\n",
        .prefs_line =
        "# crt_scanlines = 40     # 0..100, crt filter only\n",
        .apply = host_apply_crt_scanlines,
    },
    [HOST_UI_SET_CRT_MASK] = {
        .key = "crt_mask", .label = "Colour mask",
        .help = DISPLAY_HELP(
                "For the CRT filter: red, green and blue stripes; 0 is off.  "
                "Needs a picture at least twice the original size."),
        .tab = HOST_TAB_PICTURE, .type = HOST_TYPE_INT,
        .def = "20", .min = 0, .max = 100, .step = 5,
        .env = "SIMEARTH_CRT_MASK",
        .cli_value = "--crt-mask", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --crt-mask 0..100       colour stripes of the crt filter (default 20;\n"
        "                          0 = off; env SIMEARTH_CRT_MASK)\n",
        .prefs_line =
        "# crt_mask = 20          # 0..100, crt filter only\n",
        .apply = host_apply_crt_mask,
    },
    [HOST_UI_SET_CRT_SOFTNESS] = {
        .key = "crt_softness", .label = "Softness",
        .help = DISPLAY_HELP(
                "For the CRT filter: how much pixels blend into their neighbours.  0 "
                "keeps hard edges."),
        .tab = HOST_TAB_PICTURE, .type = HOST_TYPE_INT,
        .def = "100", .min = 0, .max = 100, .step = 10,
        .env = "SIMEARTH_CRT_SOFTNESS",
        .cli_value = "--crt-softness", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --crt-softness 0..100   blended pixels of the crt filter (default 100;\n"
        "                          0 = hard edges; env SIMEARTH_CRT_SOFTNESS)\n",
        .prefs_line =
        "# crt_softness = 100     # 0..100, crt filter only\n",
        .apply = host_apply_crt_softness,
    },
    [HOST_UI_SET_CRT_CURVATURE] = {
        .key = "crt_curvature", .label = "Curvature",
        .help = DISPLAY_HELP(
                "For the CRT filter: bend the picture like an old monitor.  The mouse "
                "follows it.  0 is flat."),
        .tab = HOST_TAB_PICTURE, .type = HOST_TYPE_INT,
        .def = "0", .min = 0, .max = 100, .step = 10,
        .env = "SIMEARTH_CRT_CURVATURE",
        .cli_value = "--crt-curvature", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --crt-curvature 0..100  bent screen of the crt filter (default 0 = flat;\n"
        "                          env SIMEARTH_CRT_CURVATURE)\n",
        .prefs_line =
        "# crt_curvature = 0      # 0..100, crt filter only\n",
        .apply = host_apply_crt_curvature,
    },
    [HOST_UI_SET_CRT_VIGNETTE] = {
        .key = "crt_vignette", .label = "Dark edges",
        .help = DISPLAY_HELP(
                "For the CRT filter: darken the picture towards its edges.  0 is off."),
        .tab = HOST_TAB_PICTURE, .type = HOST_TYPE_INT,
        .def = "0", .min = 0, .max = 100, .step = 10,
        .env = "SIMEARTH_CRT_VIGNETTE",
        .cli_value = "--crt-vignette", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --crt-vignette 0..100   darker edges of the crt filter (default 0 = off;\n"
        "                          env SIMEARTH_CRT_VIGNETTE)\n",
        .prefs_line =
        "# crt_vignette = 0       # 0..100, crt filter only\n",
        .apply = host_apply_crt_vignette,
    },
    [HOST_UI_SET_BRIGHTNESS] = {
        .key = "brightness", .label = "Brightness",
        .help = DISPLAY_HELP(
                "Percent above or below normal, with every filter.  Screenshots keep "
                "the original colours."),
        .tab = HOST_TAB_PICTURE, .type = HOST_TYPE_INT,
        .def = "0", .min = -50, .max = 50, .step = 5,
        .env = "SIMEARTH_BRIGHTNESS",
        .cli_value = "--brightness", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --brightness -50..50    percent above or below normal (default 0;\n"
        "                          env SIMEARTH_BRIGHTNESS)\n",
        .prefs_line =
        "# brightness = 0         # -50..50 percent, any filter\n",
        .apply = host_apply_brightness,
    },
    [HOST_UI_SET_GAMMA] = {
        .key = "gamma", .label = "Gamma",
        .help = DISPLAY_HELP(
                "Above 0 lightens dark colours, below 0 darkens them; black and white "
                "stay.  Works with every filter."),
        .tab = HOST_TAB_PICTURE, .type = HOST_TYPE_INT,
        .def = "0", .min = -50, .max = 100, .step = 10,
        .env = "SIMEARTH_GAMMA",
        .cli_value = "--gamma", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --gamma -50..100        lighten (+) or darken (-) middle tones\n"
        "                          (default 0; env SIMEARTH_GAMMA)\n",
        .prefs_line =
        "# gamma = 0              # -50..100, any filter\n",
        .apply = host_apply_gamma,
    },
    [HOST_UI_SET_REDUCE_MOTION] = {
        .key = "reduce_motion", .label = "Reduce motion",
        .help = "Fewer moving parts in Lovelock's pages and messages, not in the "
                "game.  Auto follows Windows, KDE or GTK; on GNOME choose On.",
        .tab = HOST_TAB_PICTURE, .type = HOST_TYPE_ENUM,
        .def = "auto", .choices = g_motion_choices,
        .env = "SIMEARTH_REDUCE_MOTION",
        .cli_value = "--reduce-motion", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --reduce-motion auto|on|off\n"
        "                          still sound meters and fewer messages (default\n"
        "                          auto: as the system is set; env\n"
        "                          SIMEARTH_REDUCE_MOTION)\n",
        .prefs_line =
        "# reduce_motion = auto   # auto (as the system is set) | on | off\n"
        "\n",
        .apply = host_apply_reduce_motion,
    },
    [HOST_UI_SET_VOLUME] = {
        .key = "volume", .label = "Volume",
        .help = "0 to 100.  Each device chosen under Output device keeps its "
                "own.  Music and Sound Effects are switches in the game's "
                "Options menu.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_INT,
        .def = "100", .min = 0, .max = 100, .step = 5,
        .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_VOLUME", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--volume", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --volume 0..100         SIMEARTH_VOLUME=<n>\n",
        .prefs_line = "# volume = 70            # 0..100 -> SIMEARTH_VOLUME\n",
        .apply = host_apply_volume,
    },
    [HOST_UI_SET_MUTE] = {
        .key = "mute", .label = "Mute",
        .help = "Silence everything Lovelock plays.  The game's own Options "
                "menu can turn off just Music or Sound Effects.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_BOOL, .def = "false",
        .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_MUTE", .env_rule = HOST_ENV_NUMBER,
        .cli_on = "--mute", .cli_off = "--no-mute",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --mute / --no-mute      SIMEARTH_MUTE=1 / 0\n",
        .prefs_line = "# mute = off             # -> SIMEARTH_MUTE\n",
        .apply = host_apply_mute,
    },
    [HOST_UI_SET_MUTE_MINIMIZED] = {
        .key = "mute_minimized", .label = "Mute minimized",
        .help = "Be silent while the window is minimized.  The Mute setting "
                "itself does not change.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_MUTE_MINIMIZED",
        .cli_on = "--mute-minimized", .cli_off = "--no-mute-minimized",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --mute-minimized / --no-mute-minimized\n"
        "                          silence while the window is minimized (default\n"
        "                          off; env SIMEARTH_MUTE_MINIMIZED)\n",
        .prefs_line =
        "# mute_minimized = off   # silence while the window is minimized\n",
        .apply = host_apply_mute_minimized,
    },
    [HOST_UI_SET_SPEECH] = {
        .key = "speech", .label = "Read menus aloud",
        .help = "A voice reads Lovelock's own menus, help and messages.  The "
                "picture of the game cannot be read.  Needs a speech voice on "
                "this computer.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_SPEECH",
        .cli_on = "--speech", .cli_off = "--no-speech",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --speech / --no-speech  read Lovelock's menus, help and messages aloud\n"
        "                          (default off; env SIMEARTH_SPEECH)\n",
        .prefs_line =
        "# speech = off           # read Lovelock's menus aloud (docs/SPEECH.md)\n",
        .apply = host_apply_speech,
    },
    [HOST_UI_SET_SPEECH_RATE] = {
        .key = "speech_rate", .label = "Reading speed",
        .help = "How fast the voice speaks.  0 is its normal speed.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_INT,
        .def = "0", .min = -10, .max = 10, .step = 1,
        .env = "SIMEARTH_SPEECH_RATE",
        .cli_value = "--speech-rate", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --speech-rate -10..10   how fast it reads (default 0; env\n"
        "                          SIMEARTH_SPEECH_RATE)\n",
        .prefs_line = "# speech_rate = 0        # -10..10\n",
        .apply = host_apply_speech_rate,
    },
    [HOST_UI_SET_AUDIO_DEVICE] = {
        .key = "audio_device", .label = "Output device",
        .help = "Where Lovelock plays its sound.  If the device is missing, the "
                "system default takes over until it is back.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_PATH, .def = "",
        .empty_text = "system default",
        .env = "SIMEARTH_AUDIO_DEVICE",
        .cli_value = "--audio-device", .cli_needs = "a device name",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --audio-device NAME     sound device by its full name, as listed in the\n"
        "                          settings (Ctrl+F9).  Default: the system\n"
        "                          default; env SIMEARTH_AUDIO_DEVICE\n",
        .prefs_line =
        "# audio_device = default\n",
        .apply = host_apply_audio_device,
    },
    [HOST_UI_SET_AUDIO_LATENCY] = {
        .key = "audio_latency", .label = "Latency",
        .help = "How much sound is prepared ahead.  Low reacts sooner; choose "
                "high or very-high if the sound crackles.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_ENUM,
        .def = "normal", .choices = g_latency_choices,
        .env = "SIMEARTH_AUDIO_LATENCY",
        .cli_value = "--audio-latency", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --audio-latency low|normal|high|very-high\n"
        "                          sound prepared ahead; raise it if the sound\n"
        "                          crackles (default normal; env\n"
        "                          SIMEARTH_AUDIO_LATENCY)\n",
        .prefs_line =
        "# audio_latency = normal # low | normal | high | very-high\n",
        .apply = host_apply_audio_latency,
    },
    [HOST_UI_SET_SAVE_BACKUPS] = {
        .key = "save_backups", .label = "Save backups",
        .help = "Copy an existing planet file to work/backups before a new "
                "save replaces it.",
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_BOOL, .def = "true",
        .flags = HOST_SET_EXPORT,       /* read before every save */
        .env = "SIMEARTH_SAVE_BACKUPS", .env_rule = HOST_ENV_WORD,
        .cli_on = "--save-backups", .cli_off = "--no-save-backups",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --save-backups / --no-save-backups\n"
        "                          SIMEARTH_SAVE_BACKUPS=1 / 0\n",
        .prefs_line = "# save_backups = on      # -> SIMEARTH_SAVE_BACKUPS\n",
    },
    [HOST_UI_SET_BACKUP_KEEP] = {
        .key = "backup_keep", .label = "  keep",
        .help = "How many backups to keep of each planet file.  Older ones are "
                "removed after a new backup.  0 keeps all.",
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_INT,
        .def = BACKUP_KEEP_DEFAULT, .min = 0, .max = 1000, .step = 10,
        .env = "SIMEARTH_BACKUP_KEEP",
        .cli_value = "--backup-keep", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --backup-keep 0..1000   backups kept of each planet file; 0 = all\n"
        "                          (default " BACKUP_KEEP_DEFAULT "; env SIMEARTH_BACKUP_KEEP)\n",
        .prefs_line = "# backup_keep = " BACKUP_KEEP_DEFAULT "      # 0..1000 of each planet file, 0 = all\n",
        .apply = host_apply_backup_keep,
    },
    [HOST_UI_SET_BACKUP_DAYS] = {
        .key = "backup_days", .label = "  keep all for days",
        .help = "Backups younger than this are never removed, whatever the "
                "limits say.  0 turns this off.",
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_INT,
        .def = "7", .min = 0, .max = 365, .step = 1,
        .env = "SIMEARTH_BACKUP_DAYS",
        .cli_value = "--backup-days", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --backup-days 0..365    never remove a younger backup (default 7;\n"
        "                          env SIMEARTH_BACKUP_DAYS)\n",
        .prefs_line = "# backup_days = 7        # 0..365, younger backups always stay\n",
        .apply = host_apply_backup_days,
    },
    [HOST_UI_SET_BACKUP_MAX_MB] = {
        .key = "backup_max_mb", .label = "Limit on copies (MB)",
        .help = "Most space for backups and autosaves.  The oldest go first, "
                "never the newest good one.  0 = no limit.",
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_INT,
        .def = "0", .min = 0, .max = 10000, .step = 10,
        .env = "SIMEARTH_BACKUP_MAX_MB",
        .cli_value = "--backup-max-mb", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --backup-max-mb 0..10000\n"
        "                          most space for backups and autosaves; 0 = no\n"
        "                          limit (default 0; env SIMEARTH_BACKUP_MAX_MB)\n",
        .prefs_line = "# backup_max_mb = 0      # 0..10000 with autosaves, 0 = no limit\n",
        .apply = host_apply_backup_max_mb,
    },
    [HOST_UI_SET_AUTOSAVE] = {
        .key = "autosave", .label = "Autosave",
        .help = AUTOSAVE_HELP(
                "Save the planet by itself to work/autosaves.  Your own saves "
                "are never touched.  The rows below say when."),
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_AUTOSAVE",
        .cli_on = "--autosave", .cli_off = "--no-autosave",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --autosave / --no-autosave\n"
        "                          save the planet by itself to work/autosaves\n"
        "                          (default off; env SIMEARTH_AUTOSAVE)\n",
        .prefs_line =
        "# autosave = off         # save by itself to work/autosaves (docs/AUTOSAVE.md)\n",
        .apply = host_apply_autosave,
    },
    [HOST_UI_SET_AUTOSAVE_MINUTES] = {
        .key = "autosave_minutes", .label = "  every minutes",
        .help = AUTOSAVE_HELP(
                "Autosave after this many minutes of play, if the planet has "
                "changed.  0 turns this off.  Needs Autosave."),
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_INT,
        .def = "10", .min = 0, .max = 120, .step = 5,
        .env = "SIMEARTH_AUTOSAVE_MINUTES",
        .cli_value = "--autosave-minutes", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --autosave-minutes 0..120\n"
        "                          minutes between autosaves; 0 = not by time\n"
        "                          (default 10; env SIMEARTH_AUTOSAVE_MINUTES)\n",
        .prefs_line = "# autosave_minutes = 10  # 0..120, 0 = not by time\n",
        .apply = host_apply_autosave_minutes,
    },
    [HOST_UI_SET_AUTOSAVE_YEARS] = {
        .key = "autosave_years", .label = "  every years",
        .help = AUTOSAVE_HELP(
                "Autosave after this many years on the planet, but at most once "
                "a minute.  k, m and b are thousand, million and billion."),
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_ENUM,
        .def = "off", .choices = g_autosave_years_choices,
        .env = "SIMEARTH_AUTOSAVE_YEARS",
        .cli_value = "--autosave-years", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --autosave-years off|10|100|1000|10k|100k|1m|10m|100m|1b\n"
        "                          years on the planet between autosaves, at most\n"
        "                          one a minute (default off; env\n"
        "                          SIMEARTH_AUTOSAVE_YEARS)\n",
        .prefs_line =
        "# autosave_years = off   # off | 10 | 100 | 1000 | 10k | 100k | 1m | 10m | 100m | 1b\n",
        .apply = host_apply_autosave_years,
    },
    [HOST_UI_SET_AUTOSAVE_QUIT] = {
        .key = "autosave_quit", .label = "  when quitting",
        .help = AUTOSAVE_HELP(
                "Autosave when you quit, close or restart, also if you choose "
                "not to save.  Needs Autosave."),
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_BOOL, .def = "true",
        .env = "SIMEARTH_AUTOSAVE_QUIT",
        .cli_on = "--autosave-quit", .cli_off = "--no-autosave-quit",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --autosave-quit / --no-autosave-quit\n"
        "                          autosave when the game ends (default on, but\n"
        "                          needs --autosave; env SIMEARTH_AUTOSAVE_QUIT)\n",
        .prefs_line = "# autosave_quit = on     # also when the game ends\n",
        .apply = host_apply_autosave_quit,
    },
    [HOST_UI_SET_AUTOSAVE_SLOTS] = {
        .key = "autosave_slots", .label = "  keep",
        .help = AUTOSAVE_HELP(
                "How many autosaves to keep for each planet name.  A new one "
                "removes the oldest."),
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_INT,
        .def = "5", .min = 1, .max = 50, .step = 1,
        .env = "SIMEARTH_AUTOSAVE_SLOTS",
        .cli_value = "--autosave-slots", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --autosave-slots 1..50  autosaves kept for each planet name (default 5;\n"
        "                          env SIMEARTH_AUTOSAVE_SLOTS)\n",
        .prefs_line = "# autosave_slots = 5     # 1..50 kept for each planet name\n",
        .apply = host_apply_autosave_slots,
    },
    [HOST_UI_SET_SAVE_RECOVERY] = {
        .key = "save_recovery", .label = "Offer recovery",
        .help = "After a crash, ask whether to load an autosave or backup newer "
                "than your last save.  No file is changed.",
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_BOOL, .def = "true",
        .env = "SIMEARTH_SAVE_RECOVERY",
        .cli_on = "--save-recovery", .cli_off = "--no-save-recovery",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --save-recovery / --no-save-recovery\n"
        "                          after a crash, offer autosaves and backups newer\n"
        "                          than the last save (default on; env\n"
        "                          SIMEARTH_SAVE_RECOVERY)\n",
        .prefs_line = "# save_recovery = on     # after a crash, offer newer copies\n",
        .apply = host_apply_save_recovery,
    },
    /* main() reads this one early, because --data-dir and the variable also
     * decide where host.ini is; a folder named in that file cannot. */
    [HOST_UI_SET_SAVE_DIR] = {
        .key = "save_dir", .label = "Save folder",
        .help = "For your planets only; can be a synced folder.  Backups, quick "
                "saves and logs stay here.  Existing files are not moved.",
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_PATH, .restart_required = 1,
        .def = "", .empty_text = "(current folder)",
        .flags = HOST_SET_SAFE_KEEP,
        .env = "RECOMPLAUNCHER_DATA",
        .cli_value = "--data-dir", .cli_needs = "a directory argument",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --data-dir DIR          writable data root (saves, prefs, work/,\n"
        "                          logs); overrides RECOMPLAUNCHER_DATA; the\n"
        "                          process cwd is switched there before boot.\n"
        "                          Prefs save_dir moves only the planets and is\n"
        "                          ignored when this is given\n",
        .prefs_line =
        "# save_dir = C:\\path\\to\\saves  # folder for planets only; may be synced\n",
        .validate = host_validate_save_dir,
    },
    [HOST_UI_SET_OPEN_FILES] = {
        .key = "open_files", .label = "Open planet files",
        .help = "Load a .pla file that you drop on the window, open from your "
                "desktop or name with --open.",
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_BOOL, .def = "true",
        .env = "SIMEARTH_OPEN_FILES",
        .cli_on = "--open-files", .cli_off = "--no-open-files",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --open-files / --no-open-files\n"
        "                          load planets dropped on the window, opened\n"
        "                          from the desktop or named with --open\n"
        "                          (default on; env SIMEARTH_OPEN_FILES)\n",
        .prefs_line = "# open_files = on        # load dropped files and --open FILE\n",
        .apply = host_apply_open_files,
    },
    [HOST_UI_SET_RECENT_FILES] = {
        .key = "recent_files", .label = "Recent planets",
        .help = "Keep a list of the planets you saved or loaded last.  See Recent "
                "planets in the Lovelock menu.",
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_BOOL, .def = "true",
        .env = "SIMEARTH_RECENT_FILES",
        .cli_on = "--recent-files", .cli_off = "--no-recent-files",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --recent-files / --no-recent-files\n"
        "                          list the planets saved or loaded last\n"
        "                          (default on; env SIMEARTH_RECENT_FILES)\n",
        .prefs_line = "# recent_files = on      # list planets saved or loaded last\n",
        .apply = host_apply_recent_files,
    },
    [HOST_UI_SET_START_WITH] = {
        .key = "start_with", .label = "Start with",
        .help = "Title starts as usual.  Last goes on with the planet you saved or "
                "loaded last.  Recent shows your recent planets first.",
        .tab = HOST_TAB_SAVES, .type = HOST_TYPE_ENUM, .restart_required = 1,
        .def = "title", .choices = g_start_choices,
        .env = "SIMEARTH_START_WITH",
        .cli_value = "--start-with", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --start-with title|last|recent\n"
        "                          load the last planet, or show the recent ones,\n"
        "                          once the title is closed (default title; env\n"
        "                          SIMEARTH_START_WITH)\n",
        .prefs_line = "# start_with = title     # title | last | recent planets\n",
    },
    [HOST_UI_SET_SOUND] = {
        .key = "sound", .key_alias = "sound_mode", .label = "Sound",
        .help = "Sound hardware the game uses.  Config keeps the Sound Mode "
                "in SIMEARTH.CFG; auto also upgrades PC speaker to AdLib.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_ENUM, .restart_required = 1,
        .def = "auto", .choices = g_sound_choices,
        .env = "SIMEARTH_SOUND",
        .cli_value = "--sound", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --sound MODE            guest sound system: auto (default: upgrade\n"
        "                          Sound Mode I to AdLib/OPL2), config (honor\n"
        "                          SIMEARTH.CFG), adlib, sb, pc, covox, tandy, none\n",
        .prefs_line =
        "# sound = auto           # auto | config | adlib | sb | pc | covox | tandy | none\n",
    },
    [HOST_UI_SET_GAIN_SPEAKER] = {
        .key = "gain_speaker", .label = "Speaker level",
        .help = "Level of the PC speaker sound, in percent.  Above 100 can distort unless the limiter is on.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_INT,
        .def = "100", .min = 0, .max = 200, .step = 10,
        .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_GAIN_SPEAKER", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--gain-speaker", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --gain-speaker 0..200   SIMEARTH_GAIN_SPEAKER=<percent>\n",
        .prefs_line = "# gain_speaker = 100     # 0..200 percent -> SIMEARTH_GAIN_SPEAKER\n",
        .apply = host_apply_gain_speaker,
    },
    [HOST_UI_SET_GAIN_ADLIB] = {
        .key = "gain_adlib", .label = "AdLib level",
        .help = "Level of AdLib and Sound Blaster music and effects, in percent.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_INT,
        .def = "100", .min = 0, .max = 200, .step = 10,
        .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_GAIN_ADLIB", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--gain-adlib", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --gain-adlib 0..200     SIMEARTH_GAIN_ADLIB=<percent>\n",
        .prefs_line = "# gain_adlib = 100       # 0..200 percent -> SIMEARTH_GAIN_ADLIB\n",
        .apply = host_apply_gain_adlib,
    },
    [HOST_UI_SET_GAIN_COVOX] = {
        .key = "gain_covox", .label = "Covox level",
        .help = "Level of Covox Sound Master music and effects, in percent.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_INT,
        .def = "100", .min = 0, .max = 200, .step = 10,
        .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_GAIN_COVOX", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--gain-covox", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --gain-covox 0..200     SIMEARTH_GAIN_COVOX=<percent>\n",
        .prefs_line = "# gain_covox = 100       # 0..200 percent -> SIMEARTH_GAIN_COVOX\n",
        .apply = host_apply_gain_covox,
    },
    [HOST_UI_SET_GAIN_TANDY] = {
        .key = "gain_tandy", .label = "Tandy level",
        .help = "Level of Tandy music and effects, in percent.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_INT,
        .def = "100", .min = 0, .max = 200, .step = 10,
        .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_GAIN_TANDY", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--gain-tandy", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --gain-tandy 0..200     SIMEARTH_GAIN_TANDY=<percent>\n",
        .prefs_line = "# gain_tandy = 100       # 0..200 percent -> SIMEARTH_GAIN_TANDY\n",
        .apply = host_apply_gain_tandy,
    },
    [HOST_UI_SET_BALANCE] = {
        .key = "balance", .label = "Balance",
        .help = "Turns one side down: -100 is left only, 0 is both, 100 is "
                "right only.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_INT,
        .def = "0", .min = -100, .max = 100, .step = 10,
        .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_BALANCE", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--balance", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --balance -100..100     SIMEARTH_BALANCE=<n> (left .. right)\n",
        .prefs_line = "# balance = 0            # -100 left .. 100 right -> SIMEARTH_BALANCE\n",
        .apply = host_apply_balance,
    },
    [HOST_UI_SET_MONO] = {
        .key = "mono", .label = "Mono",
        .help = "Play the full sound on both sides, whatever the balance is.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_BOOL, .def = "false",
        .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_MONO", .env_rule = HOST_ENV_NUMBER,
        .cli_on = "--mono", .cli_off = "--no-mono",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --mono / --no-mono      SIMEARTH_MONO=1 / 0\n",
        .prefs_line = "# mono = off             # -> SIMEARTH_MONO\n",
        .apply = host_apply_mono,
    },
    [HOST_UI_SET_LIMITER] = {
        .key = "limiter", .label = "Limiter",
        .help = "Turns loud peaks down so they do not distort.  Its bar shows "
                "by how much; a red Volume bar means distortion.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_BOOL, .def = "false",
        .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_LIMITER", .env_rule = HOST_ENV_NUMBER,
        .cli_on = "--limiter", .cli_off = "--no-limiter",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --limiter / --no-limiter\n"
                 "                          SIMEARTH_LIMITER=1 / 0\n",
        .prefs_line = "# limiter = off          # -> SIMEARTH_LIMITER\n",
        .apply = host_apply_limiter,
    },
    [HOST_UI_SET_SPEAKER_TONE] = {
        .key = "speaker_tone", .label = "Speaker tone",
        .help = "Only for PC speaker mode (Sound: pc).  Softened and low-pass "
                "make its buzz less harsh but are not authentic.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_ENUM,
        .def = "authentic", .choices = g_speaker_tone_choices,
        .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_SPEAKER_TONE",
        .cli_value = "--speaker-tone", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --speaker-tone authentic|softened|low-pass\n"
        "                          SIMEARTH_SPEAKER_TONE=<name>; PC speaker\n"
        "                          mode only (--sound pc)\n",
        .prefs_line = "# speaker_tone = authentic # authentic | softened | low-pass (PC speaker mode)\n",
        .apply = host_apply_speaker_tone,
    },
    [HOST_UI_SET_SPEAKER_CUTOFF] = {
        .key = "speaker_cutoff", .label = "Speaker cutoff",
        .help = "Only for PC speaker mode with the low-pass tone.  Turns down "
                "sound above this many Hz; lower is softer.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_INT,
        .def = "2000", .min = 500, .max = 8000, .step = 500,
        .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_SPEAKER_CUTOFF", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--speaker-cutoff", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --speaker-cutoff 500..8000\n"
                 "                          SIMEARTH_SPEAKER_CUTOFF=<Hz> (low-pass)\n",
        .prefs_line = "# speaker_cutoff = 2000  # 500..8000 Hz for low-pass -> SIMEARTH_SPEAKER_CUTOFF\n",
        .apply = host_apply_speaker_cutoff,
    },
    [HOST_UI_SET_SUBSTITUTE_RESOURCES] = {
        .key = "substitute_resources", .label = "Extra resources",
        .help = "Use stand-in fonts and tiles when the files for another "
                "display mode are missing.  They are not original artwork.",
        .tab = HOST_TAB_ADVANCED, .type = HOST_TYPE_BOOL, .restart_required = 1,
        .def = "false", .flags = HOST_SET_EXPORT,
        .env = "SIMEARTH_SUBSTITUTE_RESOURCES", .env_rule = HOST_ENV_WORD,
        .cli_on = "--substitute-resources", .cli_off = "--no-substitute-resources",
        .section = HOST_HELP_RESOURCES,
        .usage =
        "  --substitute-resources / --no-substitute-resources\n"
        "                          SIMEARTH_SUBSTITUTE_RESOURCES=1 / 0 (prefs\n"
        "                          substitute_resources); serve\n"
        "                          documented fallback lcegaIA/monoIA/tdygaIA\n"
        "                          resources from a private temp dir (HCEGAIA\n"
        "                          copies + embedded BIOS 8x8 font + blank\n"
        "                          tile/palette fallback; original game dir\n"
        "                          untouched; not authentic artwork/fonts)\n",
        .prefs_line =
        "# substitute_resources = off # -> SIMEARTH_SUBSTITUTE_RESOURCES (restart required)\n",
    },
    [HOST_UI_SET_ENHANCE] = {
        .key = "enhance", .label = "Enhancements",
        .help = "Optional features by name, separated by commas: guest-trace, "
                "mute-focus, menu-es, reference-audio.  None turns them all off.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_LIST,
        .restart_required = 1, .def = "", .max_text = 256, .empty_text = "none",
        .flags = HOST_SET_ENV_EMPTY, .env = "SIMEARTH_ENHANCE",
        .cli_value = "--enhance", .cli_needs = "a feature list",
        .cli_off = "--no-enhance",
        .section = HOST_HELP_ENHANCE,
        .usage =
        "  --enhance LIST          comma-separated features: guest-trace,\n"
        "                          mute-focus, menu-es, reference-audio\n"
        "                          (or none; env SIMEARTH_ENHANCE)\n"
        "  --no-enhance            disable enhancements (overrides env/prefs)\n",
        .prefs_line =
        "# enhance = guest-trace  # comma-separated features (docs/ENHANCEMENTS.md)\n",
        .validate = host_validate_enhance,
    },
    [HOST_UI_SET_MAP_INSPECTOR] = {
        .key = "map_inspector", .label = "Map inspector",
        .help = "Show what is in the map cell under the pointer: next to it, "
                "or in a pinned panel with every value and a legend.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_ENUM,
        .def = "off", .choices = g_inspector_choices,
        .env = "SIMEARTH_MAP_INSPECTOR",
        .cli_value = "--map-inspector", .cli_needs = "a value",
        .section = HOST_HELP_ENHANCE,
        .usage =
        "  --map-inspector off|pointer|pinned\n"
        "                          show the map cell under the pointer (default\n"
        "                          off; env SIMEARTH_MAP_INSPECTOR)\n",
        .prefs_line =
        "# map_inspector = pointer # off | pointer | pinned (docs/MAP_INSPECTOR.md)\n",
        .apply = host_apply_map_inspector,
    },
    [HOST_UI_SET_PAUSE_WHILE_OPEN] = {
        .key = "pause_while_open", .label = "Pause while open",
        .help = "Stop the planet's time while the Lovelock menu or one of its "
                "pages is open.  Closing them brings back the speed you had.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_PAUSE_WHILE_OPEN",
        .cli_on = "--pause-while-open", .cli_off = "--no-pause-while-open",
        .section = HOST_HELP_ENHANCE,
        .usage =
        "  --pause-while-open / --no-pause-while-open\n"
        "                          stop the planet's time while a Lovelock page is\n"
        "                          open (default off; env SIMEARTH_PAUSE_WHILE_OPEN)\n",
        .prefs_line =
        "# pause_while_open = off # stop time while a Lovelock page is open\n",
        .apply = host_apply_pause_while_open,
    },
    [HOST_UI_SET_PAUSE_UNFOCUSED] = {
        .key = "pause_unfocused", .label = "Pause unfocused",
        .help = "Stop the planet's time while another window is active.  Coming "
                "back brings back the speed you had.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_PAUSE_UNFOCUSED",
        .cli_on = "--pause-unfocused", .cli_off = "--no-pause-unfocused",
        .section = HOST_HELP_ENHANCE,
        .usage =
        "  --pause-unfocused / --no-pause-unfocused\n"
        "                          stop the planet's time while another window is\n"
        "                          active (default off; env SIMEARTH_PAUSE_UNFOCUSED)\n",
        .prefs_line =
        "# pause_unfocused = off  # stop time while another window is active\n",
        .apply = host_apply_pause_unfocused,
    },
    [HOST_UI_SET_PAUSE_MINIMIZED] = {
        .key = "pause_minimized", .label = "Pause minimized",
        .help = "Stop the planet's time while the window is minimized.  Restoring "
                "it brings back the speed you had.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_PAUSE_MINIMIZED",
        .cli_on = "--pause-minimized", .cli_off = "--no-pause-minimized",
        .section = HOST_HELP_ENHANCE,
        .usage =
        "  --pause-minimized / --no-pause-minimized\n"
        "                          stop the planet's time while the window is\n"
        "                          minimized (default off; env\n"
        "                          SIMEARTH_PAUSE_MINIMIZED)\n",
        .prefs_line =
        "# pause_minimized = off  # stop time while the window is minimized\n",
        .apply = host_apply_pause_minimized,
    },
    [HOST_UI_SET_MAP_UNDO] = {
        .key = "map_undo", .label = "Undo (experimental)",
        .help = "Ctrl+Backspace undoes painting, raising and lowering land in "
                "Edit.  Add Shift to redo.  Not for placing, moving or events.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_MAP_UNDO",
        .cli_on = "--map-undo", .cli_off = "--no-map-undo",
        .section = HOST_HELP_ENHANCE,
        .usage =
        "  --map-undo / --no-map-undo\n"
        "                          experimental: Ctrl+Backspace undoes a land\n"
        "                          edit, with Shift it redoes it (default off;\n"
        "                          env SIMEARTH_MAP_UNDO; docs/MAP_UNDO.md)\n",
        .prefs_line =
        "# map_undo = off         # undo land edits, experimental (docs/MAP_UNDO.md)\n",
        .apply = host_apply_map_undo,
    },
    [HOST_UI_SET_EVENT_LOG] = {
        .key = "event_log", .label = "Event log",
        .help = "Keep a list of what happens on the planet, with dates.  Read it "
                "with Event log in the Lovelock menu.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_BOOL, .def = "true",
        .env = "SIMEARTH_EVENT_LOG",
        .cli_on = "--event-log", .cli_off = "--no-event-log",
        .section = HOST_HELP_ENHANCE,
        .usage =
        "  --event-log / --no-event-log\n"
        "                          list the game's notices with their dates\n"
        "                          (default on; env SIMEARTH_EVENT_LOG)\n",
        .prefs_line =
        "# event_log = on         # list the game's notices (docs/EVENT_LOG.md)\n",
        .apply = host_apply_event_log,
    },
    [HOST_UI_SET_EVENT_TOAST] = {
        .key = "event_toast", .label = "Show new events",
        .help = "Show each new story, alert or war for a moment at the edge of "
                "the picture.  Needs the event log.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_EVENT_TOAST",
        .cli_on = "--event-toast", .cli_off = "--no-event-toast",
        .section = HOST_HELP_ENHANCE,
        .usage =
        "  --event-toast / --no-event-toast\n"
        "                          show new events for a moment (default off;\n"
        "                          env SIMEARTH_EVENT_TOAST)\n",
        .prefs_line =
        "# event_toast = off      # show new events for a moment\n",
        .apply = host_apply_event_toast,
    },
    [HOST_UI_SET_CHECKLIST] = {
        .key = "checklist", .label = "First planet checklist",
        .help = "Show a small list of things to try on your first planet.  It "
                "ticks them off as you play.  Also under Guide in the Lovelock "
                "menu.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_CHECKLIST",
        .cli_on = "--checklist", .cli_off = "--no-checklist",
        .section = HOST_HELP_ENHANCE,
        .usage =
        "  --checklist / --no-checklist\n"
        "                          show a checklist for a first planet (default\n"
        "                          off; env SIMEARTH_CHECKLIST)\n",
        .prefs_line =
        "# checklist = off        # list of first things to try (docs/GUIDE.md)\n",
        .apply = host_apply_checklist,
    },
    [HOST_UI_SET_SCREEN_CARDS] = {
        .key = "screen_cards", .label = "Explain new windows",
        .help = "Show a card that says what a game window is for, the first "
                "time you open it.  Also under Guide in the Lovelock menu.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_SCREEN_CARDS",
        .cli_on = "--screen-cards", .cli_off = "--no-screen-cards",
        .section = HOST_HELP_ENHANCE,
        .usage =
        "  --screen-cards / --no-screen-cards\n"
        "                          explain each game window the first time (default\n"
        "                          off; env SIMEARTH_SCREEN_CARDS)\n",
        .prefs_line =
        "# screen_cards = off     # explain each game window once (docs/GUIDE.md)\n",
        .apply = host_apply_screen_cards,
    },
    [HOST_UI_SET_GOALS] = {
        .key = "goals", .label = "Guided goals",
        .help = "Follow three goals on a Random World in a small panel.  The "
                "game does not change.  Also under Guide in the Lovelock menu.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_GOALS", .cli_on = "--goals", .cli_off = "--no-goals",
        .section = HOST_HELP_ENHANCE,
        .usage =
        "  --goals / --no-goals    follow three goals on a Random World (default off;\n"
        "                          env SIMEARTH_GOALS)\n",
        .prefs_line =
        "# goals = off            # goals for a Random World (docs/GUIDE.md)\n",
        .apply = host_apply_goals,
    },
    /* Written as the player gets on with the guide (guide_seen.h). */
    [HOST_UI_SET_GUIDE_SEEN] = {
        .key = "guide_seen", .label = "Guide progress",
        .help = "What you have done in the guide.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_LIST, .def = "",
        .empty_text = "none", .flags = HOST_SET_HIDDEN,
        .section = HOST_HELP_ENHANCE, .usage = "", .prefs_line = "",
        .apply = host_apply_guide_seen,
    },
    /* Written by the Extension packs page (extension_packs.h). */
    [HOST_UI_SET_EXTENSIONS] = {
        .key = "extensions", .label = "Extension packs",
        .help = "The extension packs that are turned on.",
        .tab = HOST_TAB_ENHANCEMENTS, .type = HOST_TYPE_LIST, .def = "",
        .empty_text = "none", .flags = HOST_SET_HIDDEN,
        .section = HOST_HELP_ENHANCE, .usage = "", .prefs_line = "",
        .apply = host_apply_extensions,
    },
    [HOST_UI_SET_SCREENSHOT_FORMAT] = {
        .key = "screenshot_format", .label = "Screenshots",
        .help = "File type of F12 screenshots in the work folder.  The game's "
                "own File > Snapshot always writes PCX.",
        .tab = HOST_TAB_DISPLAY, .type = HOST_TYPE_ENUM,
        .def = "png", .choices = g_screenshot_choices,
        .env = "SIMEARTH_SCREENSHOT_FORMAT",
        .cli_value = "--screenshot-format", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --screenshot-format png|bmp\n"
        "                          F12 file format (default png; env\n"
        "                          SIMEARTH_SCREENSHOT_FORMAT, prefs\n"
        "                          screenshot_format)\n",
        .prefs_line =
        "# screenshot_format = png # png | bmp (F12 files under work/)\n"
        "\n",
        .apply = host_apply_screenshot_format,
    },
    [HOST_UI_SET_UI_CONTRAST] = {
        .key = "ui_contrast", .label = "Menu contrast",
        .help = "For Lovelock's menus; for the game, see Colours.  High is black and "
                "white with yellow marks.  Auto follows a Windows contrast theme.",
        .tab = HOST_TAB_DISPLAY, .type = HOST_TYPE_ENUM,
        .def = "auto", .choices = g_contrast_choices,
        .env = "SIMEARTH_UI_CONTRAST",
        .cli_value = "--ui-contrast", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --ui-contrast auto|normal|high\n"
        "                          colors of Lovelock's own menus (default auto:\n"
        "                          high under a Windows contrast theme; env\n"
        "                          SIMEARTH_UI_CONTRAST)\n",
        .prefs_line =
        "# ui_contrast = auto     # auto | normal | high (Lovelock's own menus)\n",
        .apply = host_apply_ui_contrast,
    },
    [HOST_UI_SET_UI_TEXT_SIZE] = {
        .key = "ui_text_size", .label = "Menu text size",
        .help = "Text of Lovelock's own menus.  Large is as big as the window "
                "allows.  Auto follows a Windows text size of 150% or more.",
        .tab = HOST_TAB_DISPLAY, .type = HOST_TYPE_ENUM,
        .def = "auto", .choices = g_text_size_choices,
        .env = "SIMEARTH_UI_TEXT_SIZE",
        .cli_value = "--ui-text-size", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --ui-text-size auto|normal|large\n"
        "                          text of Lovelock's own menus (default auto:\n"
        "                          large if Windows shows text at 150% or more;\n"
        "                          env SIMEARTH_UI_TEXT_SIZE)\n",
        .prefs_line =
        "# ui_text_size = auto    # auto | normal | large (Lovelock's own menus)\n",
        .apply = host_apply_ui_text_size,
    },
    [HOST_UI_SET_LANGUAGE] = {
        .key = "language", .label = "Language",
        .help = "For Lovelock's own menus, not the game.  Auto follows your "
                "system.  de is a machine translation, not checked yet.",
        .tab = HOST_TAB_DISPLAY, .type = HOST_TYPE_ENUM,
        .def = "en", .choices = g_language_choices,
        .env = "SIMEARTH_LANGUAGE",
        .cli_value = "--language", .cli_needs = "a value",
        .section = HOST_HELP_WINDOW,
        .usage =
        "  --language auto|en|de   language of Lovelock's own menus and messages\n"
        "                          (default en; auto follows the system;\n"
        "                          env SIMEARTH_LANGUAGE)\n",
        .prefs_line =
        "# language = en          # auto | en | de (Lovelock's own menus)\n"
        "\n",
        .apply = host_apply_language,
    },
    [HOST_UI_SET_GAME_DIR] = {
        .key = "game_dir", .label = "Game dir",
        .help = "Folder with your original SimEarth files.  Lovelock only "
                "reads it.",
        .tab = HOST_TAB_ADVANCED, .type = HOST_TYPE_PATH, .restart_required = 1,
        .def = "", .empty_text = "(not set)",
        .flags = HOST_SET_CLI_EMPTY | HOST_SET_SAFE_KEEP,
        .env = "SIMEARTH_DIR",
        .cli_value = "--game-dir", .cli_needs = "a directory argument",
        .section = HOST_HELP_GAME,
        .usage =
        "  --game-dir DIR          directory with SIMEARTH.EXE/.OVL/.DAT/.NDX/.WIN\n"
        "                          (default: SIMEARTH_DIR, then host prefs\n"
        "                          game_dir; without them a setup window asks)\n",
        .prefs_line =
        "# game_dir = C:\\path\\to\\SimEarth  # used when --game-dir/SIMEARTH_DIR unset\n",
        .validate = host_validate_game_dir,
    },
    [HOST_UI_SET_EXE] = {
        .key = "exe", .label = "Game EXE",
        .help = "Another SIMEARTH.EXE to run instead of the one in the game "
                "folder.  Leave it empty for the normal one.",
        .tab = HOST_TAB_ADVANCED, .type = HOST_TYPE_PATH, .restart_required = 1,
        .def = "", .empty_text = "(auto)",
        .flags = HOST_SET_CLI_EMPTY | HOST_SET_SAFE_KEEP,
        .cli_value = "--exe", .cli_needs = "a file argument",
        .section = HOST_HELP_GAME,
        .usage =
        "  --exe FILE              override SIMEARTH.EXE path (prefs exe\n"
        "                          fallback when CLI --exe is absent)\n",
        .prefs_line =
        "# exe = C:\\path\\to\\SIMEARTH.EXE    # override SIMEARTH.EXE (restart required)\n",
        .validate = host_validate_exe,
    },
    [HOST_UI_SET_MOUSE_WHEEL] = {
        .key = "mouse_wheel", .label = "Mouse wheel",
        .help = "Let the wheel scroll the game's text windows and file lists "
                "and zoom the Edit map.  Off is like the original.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_BOOL, .def = "true",
        .env = "SIMEARTH_MOUSE_WHEEL",
        .cli_on = "--mouse-wheel", .cli_off = "--no-mouse-wheel",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --mouse-wheel / --no-mouse-wheel\n"
        "                          wheel scrolling and Edit map zoom in game\n"
        "                          windows (default on; env SIMEARTH_MOUSE_WHEEL)\n",
        .prefs_line =
        "# mouse_wheel = on       # wheel scrolls game windows and zooms the Edit map\n",
        .apply = host_apply_mouse_wheel,
    },
    [HOST_UI_SET_POINTER_SPEED] = {
        .key = "pointer_speed", .label = "Pointer speed",
        .help = "How far the pointer moves in the game, in percent of your "
                "system's speed.  100 leaves it alone.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_INT,
        .def = "100", .min = 25, .max = 400, .step = 25,
        .env = "SIMEARTH_POINTER_SPEED", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--pointer-speed", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --pointer-speed 25..400 pointer speed in the game, in percent (default\n"
        "                          100; env SIMEARTH_POINTER_SPEED)\n",
        .prefs_line =
        "# pointer_speed = 100    # 25..400 percent of the system's speed\n",
        .apply = host_apply_pointer_speed,
    },
    [HOST_UI_SET_POINTER_ACCELERATION] = {
        .key = "pointer_acceleration", .label = "Pointer accel.",
        .help = "Move the pointer up to twice as far when you move the mouse "
                "fast.  Comes on top of your system's own setting.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_POINTER_ACCELERATION",
        .cli_on = "--pointer-acceleration", .cli_off = "--no-pointer-acceleration",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --pointer-acceleration / --no-pointer-acceleration\n"
        "                          faster movements go further (default off; env\n"
        "                          SIMEARTH_POINTER_ACCELERATION)\n",
        .prefs_line =
        "# pointer_acceleration = off # faster movements go further\n",
        .apply = host_apply_pointer_acceleration,
    },
    [HOST_UI_SET_POINTER_HALO] = {
        .key = "pointer_halo", .label = "Pointer ring",
        .help = "Draw a black and white ring around the game's pointer, so that "
                "you can find it.  Not in screenshots.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_POINTER_HALO",
        .cli_on = "--pointer-halo", .cli_off = "--no-pointer-halo",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --pointer-halo / --no-pointer-halo\n"
        "                          ring around the game's pointer (default off;\n"
        "                          env SIMEARTH_POINTER_HALO)\n",
        .prefs_line =
        "# pointer_halo = off     # ring around the game's pointer\n",
        .apply = host_apply_pointer_halo,
    },
    [HOST_UI_SET_POINTER_SIZE] = {
        .key = "pointer_size", .label = "Pointer size",
        .help = "Show the game's pointer at two or three times its size.  Not in "
                "screenshots.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_ENUM,
        .def = "normal", .choices = g_pointer_size_choices,
        .env = "SIMEARTH_POINTER_SIZE",
        .cli_value = "--pointer-size", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --pointer-size normal|large|huge\n"
        "                          size of the game's pointer (default normal; env\n"
        "                          SIMEARTH_POINTER_SIZE)\n",
        .prefs_line =
        "# pointer_size = normal  # normal | large | huge\n",
        .apply = host_apply_pointer_size,
    },
    [HOST_UI_SET_GAMEPAD] = {
        .key = "gamepad", .label = "Gamepad",
        .help = "Play with a connected gamepad.  The mouse and keyboard keep "
                "working.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_BOOL, .def = "true",
        .env = "SIMEARTH_GAMEPAD",
        .cli_on = "--gamepad", .cli_off = "--no-gamepad",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --gamepad / --no-gamepad\n"
        "                          use connected gamepads (default on; env\n"
        "                          SIMEARTH_GAMEPAD; not in GDI builds)\n",
        .prefs_line = "# gamepad = on           # use connected gamepads\n",
        .apply = host_apply_gamepad,
    },
    [HOST_UI_SET_GAMEPAD_SPEED] = {
        .key = "gamepad_speed", .label = "Gamepad speed",
        .help = "How fast a gamepad moves the pointer, in percent.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_INT,
        .def = "100", .min = 25, .max = 300, .step = 25,
        .env = "SIMEARTH_GAMEPAD_SPEED", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--gamepad-speed", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --gamepad-speed 25..300 SIMEARTH_GAMEPAD_SPEED=<percent>\n",
        .prefs_line = "# gamepad_speed = 100    # 25..300 percent, pointer speed\n",
        .apply = host_apply_gamepad_speed,
    },
    [HOST_UI_SET_GAMEPAD_DEADZONE] = {
        .key = "gamepad_deadzone", .label = "Stick deadzone",
        .help = "How far a stick must move before it does anything, in percent.  "
                "Raise it if the pointer drifts by itself.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_INT,
        .def = "20", .min = 0, .max = 60, .step = 5,
        .env = "SIMEARTH_GAMEPAD_DEADZONE", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--gamepad-deadzone", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage = "  --gamepad-deadzone 0..60\n"
                 "                          SIMEARTH_GAMEPAD_DEADZONE=<percent>\n",
        .prefs_line = "# gamepad_deadzone = 20  # 0..60 percent of a stick's travel\n",
        .apply = host_apply_gamepad_deadzone,
    },
    [HOST_UI_SET_STICKY_MODIFIERS] = {
        .key = "sticky_modifiers", .label = "Sticky modifiers",
        .help = "Press Shift, Ctrl or left Alt once and it stays down for the next "
                "key or click.  Press it twice to lock it, and again to release it.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_STICKY_MODIFIERS",
        .cli_on = "--sticky-modifiers", .cli_off = "--no-sticky-modifiers",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --sticky-modifiers / --no-sticky-modifiers\n"
        "                          Shift, Ctrl and Alt stay down for the next\n"
        "                          key (default off; env\n"
        "                          SIMEARTH_STICKY_MODIFIERS)\n",
        .prefs_line = "# sticky_modifiers = off # Shift, Ctrl, Alt stay down for the next key\n",
        .apply = host_apply_sticky_modifiers,
    },
    [HOST_UI_SET_TOGGLE_RIGHT_CLICK] = {
        .key = "toggle_right_click", .label = "Toggle right click",
        .help = "The right mouse button stays down after a click, until you click "
                "again.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_BOOL, .def = "false",
        .env = "SIMEARTH_TOGGLE_RIGHT_CLICK",
        .cli_on = "--toggle-right-click", .cli_off = "--no-toggle-right-click",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --toggle-right-click / --no-toggle-right-click\n"
        "                          a right click holds the button until the next\n"
        "                          click (default off; env\n"
        "                          SIMEARTH_TOGGLE_RIGHT_CLICK)\n",
        .prefs_line = "# toggle_right_click = off # right button stays down until the next click\n",
        .apply = host_apply_toggle_right_click,
    },
    [HOST_UI_SET_DRAG_LOCK] = {
        .key = "drag_lock", .label = "Drag lock (ms)",
        .help = "Hold the left mouse button this long and it stays down when you let "
                "go, until you click again.  0 turns this off.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_INT,
        .def = "0", .min = 0, .max = 3000, .step = 100,
        .env = "SIMEARTH_DRAG_LOCK", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--drag-lock", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --drag-lock 0..3000     SIMEARTH_DRAG_LOCK=<ms>: left button stays down\n"
        "                          once held this long (default 0 = off)\n",
        .prefs_line = "# drag_lock = 0          # ms; left button stays down once held this long\n",
        .apply = host_apply_drag_lock,
    },
    [HOST_UI_SET_DOUBLE_CLICK] = {
        .key = "double_click", .label = "Double-click (ms)",
        .help = "Longest time for a double-click on Map icons, the Globe and in file "
                "lists.  0 keeps the game's limit, a third of a second.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_INT,
        .def = "0", .min = 0, .max = 3000, .step = 100,
        .env = "SIMEARTH_DOUBLE_CLICK", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--double-click", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --double-click 0..3000  SIMEARTH_DOUBLE_CLICK=<ms>: time for a second\n"
        "                          click (default 0 = the game's own limit)\n",
        .prefs_line = "# double_click = 0       # ms for a double-click; 0 = the game's own limit\n",
        .apply = host_apply_double_click,
    },
    [HOST_UI_SET_KEY_REPEAT] = {
        .key = "key_repeat", .label = "Key repeat",
        .help = "How often a held key repeats per second when you type in the game, "
                "for example to delete a name.  0 turns this off.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_INT,
        .def = "0", .min = 0, .max = 30, .step = 1,
        .env = "SIMEARTH_KEY_REPEAT", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--key-repeat", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --key-repeat 0..30      SIMEARTH_KEY_REPEAT=<per second> for a held key\n"
        "                          in the game's text fields (default 0 = off)\n",
        .prefs_line = "# key_repeat = 0         # 0..30 per second in the game's text fields\n",
        .apply = host_apply_key_repeat,
    },
    [HOST_UI_SET_KEY_REPEAT_DELAY] = {
        .key = "key_repeat_delay", .label = "Repeat delay (ms)",
        .help = "How long you hold a key before it repeats.  Only with Key repeat.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_INT,
        .def = "500", .min = 100, .max = 3000, .step = 100,
        .env = "SIMEARTH_KEY_REPEAT_DELAY", .env_rule = HOST_ENV_NUMBER,
        .cli_value = "--key-repeat-delay", .cli_needs = "a value",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --key-repeat-delay 100..3000\n"
        "                          SIMEARTH_KEY_REPEAT_DELAY=<ms> (default 500)\n",
        .prefs_line = "# key_repeat_delay = 500 # 100..3000 ms before a held key repeats\n",
        .apply = host_apply_key_repeat_delay,
    },
    [HOST_UI_SET_KEYMAP] = {
        .key = "keymap", .label = "Keymap",
        .help = "File that maps keys on your keyboard to game keys.  Leave it "
                "empty for no remapping.",
        .tab = HOST_TAB_INPUT, .type = HOST_TYPE_PATH, .restart_required = 1,
        .def = "", .empty_text = "(none)", .env = "SIMEARTH_KEYMAP",
        .cli_value = "--keymap", .cli_needs = "a file argument",
        .section = HOST_HELP_AUDIO_SAVE,
        .usage =
        "  --keymap FILE           host real-key remap file (overrides\n"
        "                          SIMEARTH_KEYMAP and prefs keymap; lines are\n"
        "                          host_key = guest_AX, e.g. A = 1C0D)\n",
        .prefs_line =
        "# keymap = C:\\path\\to\\keys.map     # optional host key remap file\n",
        .validate = host_validate_keymap,
    },
    /* Written when the volume changes on a chosen device (device_volumes.h). */
    [HOST_UI_SET_DEVICE_VOLUMES] = {
        .key = "device_volumes", .label = "Device volumes",
        .help = "The volume of each output device.",
        .tab = HOST_TAB_AUDIO, .type = HOST_TYPE_LIST, .def = "",
        .empty_text = "none", .flags = HOST_SET_HIDDEN,
        .section = HOST_HELP_AUDIO_SAVE, .usage = "", .prefs_line = "",
        .apply = host_apply_device_volumes,
    },
    /* Not checked here: a damaged value is ignored, not an error at startup
     * (host/window_state.h). */
    [HOST_UI_SET_WINDOW_STATE] = {
        .key = "window_state", .label = "Window state",
        .help = "Where the window was when it was last closed.",
        .tab = HOST_TAB_DISPLAY, .type = HOST_TYPE_LIST, .def = "",
        .empty_text = "none", .flags = HOST_SET_HIDDEN,
        .section = HOST_HELP_WINDOW, .usage = "", .prefs_line = "",
        .apply = host_apply_window_state,
    },
};

static const struct { const char *name, *label; } g_tabs[HOST_TAB_COUNT] = {
    [HOST_TAB_DISPLAY] = { "display", "Display" },
    [HOST_TAB_AUDIO] = { "audio", "Audio" },
    [HOST_TAB_INPUT] = { "input", "Input" },
    [HOST_TAB_SAVES] = { "saves", "Saves" },
    [HOST_TAB_ENHANCEMENTS] = { "enhancements", "Enhancements" },
    [HOST_TAB_ADVANCED] = { "advanced", "Advanced" },
    [HOST_TAB_PICTURE] = { "picture", "Picture" },
};

/* ---- --help and the generated prefs file --------------------------------- */

static const char *const g_help_title[HOST_HELP_COUNT] = {
    [HOST_HELP_GAME] = "Game files:\n",
    [HOST_HELP_WINDOW] = "Host window:\n",
    [HOST_HELP_AUDIO_SAVE] =
        "Host audio/save preferences (exported to the runtime/audio/file layer):\n",
    [HOST_HELP_RESOURCES] =
        "Host resources (opt-in, default off; see docs/VIDEO.md):\n",
    [HOST_HELP_ENHANCE] =
        "Host enhancements (opt-in, default off; see docs/ENHANCEMENTS.md):\n",
};

/* Help that is not about a setting: after the named row, or with -1 at the end
 * of the section. */
static const struct { HostHelpSection section; int after; const char *text; }
g_help_extra[] = {
    { HOST_HELP_WINDOW, HOST_UI_SET_FULLSCREEN,
      "  Alt+Enter / F11         toggle host fullscreen (not sent to the guest)\n"
      "  F12                     write work/screenshot_<date>_<time>.png (host\n"
      "                          only; the guest frame without the overlay)\n"
      "  Ctrl+F12                copy the last screenshot to the clipboard\n"
      "                          (Windows; other platforms print a message)\n"
      "  Shift+F12               show the last screenshot in its folder\n" },
    { HOST_HELP_WINDOW, -1,
      "  Ctrl+F2                 open/close the reference: help and glossary\n"
      "                          (host only)\n"
      "  F9                      open/close the Lovelock menu: pause, save, load,\n"
      "                          settings, reference, viewers, restart, quit\n"
      "                          (host only)\n"
      "  Ctrl+F9                 open/close the Lovelock settings overlay (host\n"
      "                          only; changes every host option below, saves\n"
      "                          to host prefs, marks CLI/env-fixed rows, and\n"
      "                          has a confirmed Restart game action)\n" },
    { HOST_HELP_AUDIO_SAVE, -1,
      "  --prefs FILE            host prefs file (default: SIMEARTH_PREFS,\n"
      "                          DATA_DIR/host.ini when --data-dir is set,\n"
      "                          or per-user Lovelock/host.ini; a missing\n"
      "                          file is generated with default settings;\n"
      "                          never SIMEARTH.CFG or the game directory)\n" },
    { HOST_HELP_ENHANCE, -1,
      "  SIMEARTH_ENHANCE_TRACE=1\n"
      "                          log generic [ENH] hook-fire telemetry\n" },
};

static void help_extra(FILE *out, int section, int after)
{
    for (size_t i = 0; i < sizeof g_help_extra / sizeof g_help_extra[0]; i++)
        if ((int)g_help_extra[i].section == section &&
            g_help_extra[i].after == after)
            fputs(g_help_extra[i].text, out);
}

void host_settings_print_help(FILE *out, const char *version)
{
    fprintf(out, "Lovelock %s\n\nUsage: Lovelock [options]\n\n", version);
    for (int sec = 0; sec < HOST_HELP_COUNT; sec++) {
        fputs(g_help_title[sec], out);
        for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
            if ((int)g_settings[id].section != sec) continue;
            fputs(g_settings[id].usage, out);
            help_extra(out, sec, id);
        }
        help_extra(out, sec, -1);
        fputs("\n", out);
    }
    fputs("Moving planets (docs/SAVE_BUNDLES.md; exits without starting the game):\n"
          "  --export-saves FILE     put the planets of the save folder into FILE\n"
          "    --planet NAME         only this planet file; can be repeated\n"
          "    --with-backups        put the backups in as well\n"
          "  --import-saves FILE     copy the planets in FILE to the save folder\n"
          "    --if-exists MODE      if a name is taken: keep-both, skip or replace\n"
          "                          (makes a backup).  Without it, nothing is\n"
          "                          copied then, and the exit code is 3\n"
          "    --dry-run             only list what would be copied\n"
          "\n"
          "Other:\n"
          "  --open FILE             load this .pla file; if Lovelock is already\n"
          "                          running, it does.  Just FILE works too\n"
          "  --safe-mode             start in a 1x window with default settings.\n"
          "                          Ignores the host prefs file and setting\n"
          "                          variables except for the game files; other\n"
          "                          options still apply.  Reset the saved\n"
          "                          settings with Ctrl+F9 (docs/QOL.md)\n"
          "  --help, -h              show this help and exit 0\n"
          "  --version, -V           show version and exit 0\n"
          "\n"
          "Precedence: CLI > existing environment > host prefs > built-in default.\n",
          out);
}

void host_settings_write_default_prefs(FILE *out)
{
    fputs("# Lovelock host preferences (generated with default settings)\n"
          "# Separate from SIMEARTH.CFG; edit by hand, or press Ctrl+F9 in the game\n"
          "# for the Lovelock settings overlay.  Values below are commented out so this\n"
          "# default file keeps the built-in behavior unchanged.\n"
          "\n", out);
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        fputs(g_settings[id].prefs_line, out);
}

/* ---- table access and values -------------------------------------------- */

static int str_eq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

/* Prefs keys: also '-' for '_'. */
static int key_eq(const char *given, const char *key)
{
    for (; *given && *key; given++, key++) {
        int g = tolower((unsigned char)*given);
        if (g != *key && !(g == '-' && *key == '_')) return 0;
    }
    return *given == *key;
}

/* Is word one of the space-separated words in list? */
static int in_words(const char *list, const char *word)
{
    size_t n = strlen(word);
    if (!list || !n || strchr(word, ' ')) return 0;
    while (*list) {
        const char *end = strchr(list, ' ');
        size_t len = end ? (size_t)(end - list) : strlen(list);
        if (len == n) {
            size_t k = 0;
            while (k < n && list[k] == tolower((unsigned char)word[k])) k++;
            if (k == n) return 1;
        }
        list += len + (end ? 1 : 0);
    }
    return 0;
}

static int is_text(const HostSetting *s)
{
    return s->type == HOST_TYPE_LIST || s->type == HOST_TYPE_PATH;
}

const HostSetting *host_setting(int id)
{
    return id >= 0 && id < HOST_UI_SET_COUNT ? &g_settings[id] : NULL;
}

int host_setting_find(const char *key)
{
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        if (key_eq(key, g_settings[id].key) ||
            (g_settings[id].key_alias && key_eq(key, g_settings[id].key_alias)))
            return id;
    return -1;
}

const char *host_tab_name(int tab)
{
    return tab >= 0 && tab < HOST_TAB_COUNT ? g_tabs[tab].name : "";
}

const char *host_tab_label(int tab)
{
    return tab >= 0 && tab < HOST_TAB_COUNT ? g_tabs[tab].label : "";
}

int host_choice_count(const HostSetting *s)
{
    int n = 0;
    if (s->choices)
        while (s->choices[n].name) n++;
    return n;
}

static int false_word(const char *s)
{
    return !strcmp(s, "0") || str_eq_ci(s, "false") || str_eq_ci(s, "no") ||
           str_eq_ci(s, "off");
}

int host_setting_parse(const HostSetting *s, const char *text, int *i)
{
    if (is_text(s)) return 0;
    if (!text || !*text) return -1;
    switch (s->type) {
        case HOST_TYPE_BOOL:
            if (false_word(text)) *i = 0;
            else if (!strcmp(text, "1") || str_eq_ci(text, "true") ||
                     str_eq_ci(text, "yes") || str_eq_ci(text, "on")) *i = 1;
            else return -1;
            return 0;
        case HOST_TYPE_ENUM:
            for (int k = 0; s->choices[k].name; k++)
                if (str_eq_ci(text, s->choices[k].name) ||
                    in_words(s->choices[k].aliases, text)) {
                    *i = k;
                    return 0;
                }
            return -1;
        default: {
            char *end = NULL;
            errno = 0;
            long v = strtol(text, &end, 10);
            if (end == text || *end || errno == ERANGE ||
                v < s->min || v > s->max)
                return -1;
            *i = (int)v;
            return 0;
        }
    }
}

const char *host_setting_format(const HostSetting *s, int i, const char *text,
                                char *buf, size_t bufsz)
{
    if (!buf || !bufsz) return "";
    switch (s->type) {
        case HOST_TYPE_BOOL: snprintf(buf, bufsz, "%s", i ? "true" : "false"); break;
        case HOST_TYPE_ENUM: {
            int n = host_choice_count(s);
            snprintf(buf, bufsz, "%s", s->choices[i >= 0 && i < n ? i : 0].name);
            break;
        }
        case HOST_TYPE_INT: snprintf(buf, bufsz, "%d", i); break;
        case HOST_TYPE_LIST:
            snprintf(buf, bufsz, "%s", text && *text ? text : s->empty_text);
            break;
        case HOST_TYPE_PATH: snprintf(buf, bufsz, "%s", text ? text : ""); break;
    }
    return buf;
}

const char *host_ui_source_name(HostUiSource src)
{
    switch (src) {
        case HOST_UI_SRC_CLI: return "cli";
        case HOST_UI_SRC_ENV: return "env";
        case HOST_UI_SRC_PREFS: return "prefs";
        case HOST_UI_SRC_DEFAULT:
        default: return "default";
    }
}

/* "auto, 1, 2, 3 or fit" / "integer 0..100" for error messages. */
static const char *expected(const HostSetting *s, char *buf, size_t bufsz)
{
    if (s->type == HOST_TYPE_INT) {
        snprintf(buf, bufsz, "integer %d..%d", s->min, s->max);
        return buf;
    }
    if (s->type == HOST_TYPE_BOOL) return "on or off";
    int n = host_choice_count(s);
    size_t len = 0;
    buf[0] = '\0';
    for (int k = 0; k < n && len < bufsz; k++)
        len += (size_t)snprintf(buf + len, bufsz - len, "%s%s",
                                !k ? "" : k == n - 1 ? " or " : ", ",
                                s->choices[k].name);
    return buf;
}

/* ---- command line -------------------------------------------------------- */

int host_opt_match(const char *arg, const char *name, const char **inline_val)
{
    size_t n = strlen(name);
    if (strncmp(arg, name, n) != 0) return 0;
    if (arg[n] == '\0') { *inline_val = NULL; return 1; }
    if (arg[n] == '=') { *inline_val = arg + n + 1; return 1; }
    return 0;
}

int host_settings_arg_takes_value(const char *arg)
{
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        if (g_settings[id].cli_value && !strcmp(arg, g_settings[id].cli_value))
            return 1;
    return 0;
}

static int parse_cli_value(const HostSetting *s, const char *text,
                           HostSettingValue *v)
{
    char buf[256];
    if (!text || (!*text && is_text(s) && !(s->flags & HOST_SET_CLI_EMPTY))) {
        fprintf(stderr, "%s requires %s\n", s->cli_value, s->cli_needs);
        return -1;
    }
    if (s->type == HOST_TYPE_LIST) {
        if (strlen(text) >= s->max_text) {
            fprintf(stderr, "%s value is too long\n", s->cli_value);
            return -1;
        }
        if (s->validate && s->validate(text, buf, sizeof buf) != 0) {
            fprintf(stderr, "invalid %s value '%s': %s\n", s->cli_value, text, buf);
            return -1;
        }
    } else if (host_setting_parse(s, text, &v->i) != 0) {
        fprintf(stderr, "invalid %s value '%s' (expected %s)\n", s->cli_value,
                text, expected(s, buf, sizeof buf));
        return -1;
    }
    v->text = is_text(s) ? text : NULL;
    v->source = HOST_UI_SRC_CLI;
    return 1;
}

int host_settings_parse_arg(HostSettings *hs, int argc, char **argv, int *i)
{
    const char *arg = argv[*i], *text = NULL;
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = &g_settings[id];
        if (s->cli_value && host_opt_match(arg, s->cli_value, &text)) {
            if (!text && *i + 1 < argc) text = argv[++*i];
            return parse_cli_value(s, text, &hs->cli[id]);
        }
        int on = s->cli_on && !strcmp(arg, s->cli_on);
        if (on || (s->cli_off && !strcmp(arg, s->cli_off))) {
            hs->cli[id].i = on;
            hs->cli[id].text = is_text(s) ? "" : NULL;
            hs->cli[id].source = HOST_UI_SRC_CLI;
            return 1;
        }
    }
    return 0;
}

/* ---- prefs file reader --------------------------------------------------- */

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
                     s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = '\0';
    return s;
}

/* Report a problem in the prefs file.  Safe mode carries on, so there only the
 * first one is printed.  Returns -1. */
static int prefs_problem(HostSettings *hs, const char *fmt, ...)
{
    va_list ap;
    if (!hs->problem[0]) {
        va_start(ap, fmt);
        vsnprintf(hs->problem, sizeof hs->problem, fmt, ap);
        va_end(ap);
        hs->problem[strcspn(hs->problem, "\r\n")] = '\0';
    }
    if (!hs->safe_mode || !hs->prefs_problems) {
        if (hs->safe_mode) fputs("safe mode: ignored ", stderr);
        va_start(ap, fmt);
        vfprintf(stderr, fmt, ap);
        va_end(ap);
    }
    hs->prefs_problems++;
    return -1;
}

/* key and val come from one line; returns 0, or -1 after reporting an error. */
static int prefs_value(HostSettings *hs, const char *path, int lineno,
                       const char *key, const char *val)
{
    int id = host_setting_find(key);
    if (id < 0)
        return prefs_problem(hs, "error: %s:%d: unknown key '%s'\n", path, lineno,
                             key);
    hs->saved[id] = 1;
    const HostSetting *s = &g_settings[id];
    HostSettingValue v = { 0, NULL, HOST_UI_SRC_PREFS };
    char why[256];
    why[0] = '\0';
    if (is_text(s)) {
        size_t max = sizeof hs->prefs_text[id];
        if (s->max_text && s->max_text < max) max = s->max_text;
        if (strlen(val) >= max || (!*val && s->type == HOST_TYPE_PATH))
            return prefs_problem(hs, "error: %s:%d: invalid value for '%s' "
                                 "(path empty or too long)\n", path, lineno, key);
    }
    int bad = host_setting_parse(s, val, &v.i) != 0;
    if (s->type == HOST_TYPE_LIST && s->validate)
        bad = s->validate(val, why, sizeof why) != 0;
    if (bad)
        return prefs_problem(hs, "error: %s:%d: invalid value '%s' for '%s'%s%s\n",
                             path, lineno, val, key, why[0] ? ": " : "", why);
    if (is_text(s)) {
        snprintf(hs->prefs_text[id], sizeof hs->prefs_text[id], "%s", val);
        v.text = hs->prefs_text[id];
    }
    hs->prefs[id] = v;
    return 0;
}

static int ui_line_matches_key(const char *line, size_t len, const char *key);

/* An overlong line is an error, except for data Lovelock saves by itself: that
 * is only damaged, and is ignored like any other bad value of it. */
static const char *prefs_long_line_ok(const char *line, size_t len)
{
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        if ((g_settings[id].flags & HOST_SET_HIDDEN) &&
            ui_line_matches_key(line, len, g_settings[id].key))
            return g_settings[id].key;
    return NULL;
}

#define PREFS_LINE_MAX 1024     /* with the newline and terminator */

/* One line of the file, which is changed.  Returns 0, or -1 after reporting. */
static int prefs_line(HostSettings *hs, const char *path, int lineno, char *s)
{
    if (lineno == 1 && !strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
    s = trim(s);
    if (!*s || *s == '#' || *s == ';') return 0;
    char *eq = strchr(s, '=');
    if (!eq) eq = strchr(s, ':');
    if (!eq)
        return prefs_problem(hs, "error: %s:%d: expected key = value\n", path,
                             lineno);
    *eq = '\0';
    char *key = trim(s);
    char *val = trim(eq + 1);
    size_t vn = strlen(val);
    if (vn >= 2 && ((val[0] == '"' && val[vn - 1] == '"') ||
                    (val[0] == '\'' && val[vn - 1] == '\''))) {
        val[vn - 1] = '\0';
        val++;
    }
    if (!*key)
        return prefs_problem(hs, "error: %s:%d: empty key\n", path, lineno);
    return prefs_value(hs, path, lineno, key, val);
}

int host_settings_load_prefs(HostSettings *hs, const char *path)
{
    if (!path || !*path) return 0;
    errno = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno == ENOENT || errno == ENOTDIR) return 0;
        prefs_problem(hs, "error: cannot read host prefs file '%s': %s\n",
                      path, strerror(errno));
        return hs->safe_mode ? 0 : -1;
    }
    char line[PREFS_LINE_MAX];
    int lineno = 0;
    int rc = 0;
    while ((rc == 0 || hs->safe_mode) && fgets(line, sizeof line, f)) {
        lineno++;
        size_t len = strlen(line);
        if (len == sizeof(line) - 1 && line[len - 1] != '\n') {
            const char *ok = prefs_long_line_ok(line, len);
            if (!ok)
                rc = prefs_problem(hs, "error: %s:%d: line too long\n", path, lineno);
            for (int c = 0; (ok || hs->safe_mode) && c != EOF && c != '\n'; )
                c = fgetc(f);
            if (!ok) continue;
            snprintf(line, sizeof line, "%s =", ok);
        }
        rc = prefs_line(hs, path, lineno, line);
    }
    if ((rc == 0 || hs->safe_mode) && ferror(f))
        rc = prefs_problem(hs, "error: cannot read host prefs file '%s'\n", path);
    fclose(f);
    return hs->safe_mode ? 0 : rc;
}

/* ---- environment and precedence ------------------------------------------ */

int host_env_set(const char *name, const char *value)
{
#ifdef _WIN32
    return _putenv_s(name, value ? value : "") == 0 ? 0 : -1;
#else
    return (value ? setenv(name, value, 1) : unsetenv(name)) == 0 ? 0 : -1;
#endif
}

/* The rules match how audio.c and runtime16.c read the same variables. */
static int env_value(HostSettings *hs, const HostSetting *s, const char *text,
                     HostSettingValue *v)
{
    v->source = HOST_UI_SRC_ENV;
    v->text = is_text(s) ? text : NULL;
    if (is_text(s)) return 0;
    if (s->env_rule == HOST_ENV_WORD) {
        v->i = !false_word(text);
        return 0;
    }
    if (s->env_rule == HOST_ENV_NUMBER) {
        char *end = NULL;
        long n = strtol(text, &end, 10);
        int junk = end == text;
        while (*end == ' ' || *end == '\t') end++;
        if (junk || *end) return host_setting_parse(s, s->def, &v->i);
        if (s->type == HOST_TYPE_BOOL) v->i = n != 0;
        else v->i = n < s->min ? s->min : n > s->max ? s->max : (int)n;
        return 0;
    }
    if (host_setting_parse(s, text, &v->i) != 0) {
        char buf[256];
        snprintf(hs->problem, sizeof hs->problem,
                 "invalid %s value '%s' (expected %s)", s->env, text,
                 expected(s, buf, sizeof buf));
        fprintf(stderr, "%s\n", hs->problem);
        return -1;
    }
    return 0;
}

int host_settings_resolve(HostSettings *hs)
{
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = &g_settings[id];
        const char *env = s->env ? getenv(s->env) : NULL;
        HostSettingValue *v = &hs->value[id];
        int export_env = 0;
        memset(v, 0, sizeof *v);
        if (hs->cli[id].source) {
            *v = hs->cli[id];
            export_env = 1;
        } else if (hs->safe_mode && !(s->flags & HOST_SET_SAFE_KEEP)) {
            const char *safe = s->safe ? s->safe : s->def;
            v->text = is_text(s) ? safe : NULL;
            (void)host_setting_parse(s, safe, &v->i);
            export_env = 1;     /* hide the user's variable from the runtime */
        } else if (env && (*env || (s->flags & HOST_SET_ENV_EMPTY))) {
            if (env_value(hs, s, env, v) != 0) return -1;
        } else if (hs->prefs[id].source) {
            *v = hs->prefs[id];
            export_env = !env;
        } else {
            v->text = is_text(s) ? s->def : NULL;
            (void)host_setting_parse(s, s->def, &v->i);
        }
        hs->export_env[id] = export_env && (s->flags & HOST_SET_EXPORT);
    }
    return 0;
}

static int export_value(const HostSetting *s, const HostSettingValue *v)
{
    char buf[1024];
    if (s->type == HOST_TYPE_BOOL) snprintf(buf, sizeof buf, "%d", v->i);
    else host_setting_format(s, v->i, v->text, buf, sizeof buf);
    return host_env_set(s->env, buf);
}

int host_settings_export_env(const HostSettings *hs)
{
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        if (!hs->export_env[id]) continue;
        if (export_value(&g_settings[id], &hs->value[id]) != 0) {
            fprintf(stderr, "error: failed to set %s\n", g_settings[id].env);
            return -1;
        }
    }
    return 0;
}

int host_setting_apply(const HostSetting *s, const HostSettingValue *v,
                       char *err, size_t errsz)
{
    if (s->apply && s->apply(v, err, errsz) != 0) return -1;
    if ((s->flags & HOST_SET_EXPORT) && export_value(s, v) != 0) {
        snprintf(err, errsz, "cannot set %s", s->env);
        return -1;
    }
    return 0;
}

static char *g_saved_env[HOST_UI_SET_COUNT];    /* NULL = was not set */

void host_settings_save_env(void)
{
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const char *v = g_settings[id].flags & HOST_SET_EXPORT ?
            getenv(g_settings[id].env) : NULL;
        free(g_saved_env[id]);
        g_saved_env[id] = NULL;
        if (!v) continue;
        size_t n = strlen(v) + 1;
        g_saved_env[id] = (char *)malloc(n);
        if (g_saved_env[id]) memcpy(g_saved_env[id], v, n);
    }
}

void host_settings_restore_env(void)
{
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        if (g_settings[id].flags & HOST_SET_EXPORT)
            (void)host_env_set(g_settings[id].env, g_saved_env[id]);
}

/* ---- prefs file writer -------------------------------------------------- */

struct UiBuf {
    char *data;
    size_t len;
    size_t cap;
    int failed;
};

static int uibuf_reserve(struct UiBuf *b, size_t extra)
{
    if (b->failed) return -1;
    if (b->len + extra + 1 <= b->cap) return 0;
    size_t ncap = b->cap ? b->cap : 256;
    while (ncap < b->len + extra + 1) {
        if (ncap > (1u << 22)) { b->failed = 1; return -1; }
        ncap *= 2;
    }
    char *np = (char *)realloc(b->data, ncap);
    if (!np) { b->failed = 1; return -1; }
    b->data = np;
    b->cap = ncap;
    return 0;
}

static void uibuf_append(struct UiBuf *b, const char *s, size_t n)
{
    if (uibuf_reserve(b, n) != 0) return;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

/* Another accepted spelling of a setting's key matches too; otherwise a later
 * `save-backups` line would keep overriding the updated `save_backups`. */
static int ui_line_matches_key(const char *line, size_t len, const char *key)
{
    char buf[1024];
    if (len >= sizeof buf) len = sizeof buf - 1;     /* the key is in front */
    memcpy(buf, line, len);
    buf[len] = '\0';
    size_t n = len;
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
    char *s = buf;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s || *s == '#' || *s == ';') return 0;
    char *eq = strchr(s, '=');
    if (!eq) eq = strchr(s, ':');
    if (!eq) return 0;
    *eq = '\0';
    char *end = eq;
    while (end > s && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
    int id = host_setting_find(key);
    return id >= 0 ? host_setting_find(s) == id : str_eq_ci(s, key);
}

/* The whole file, NUL-terminated, or NULL and *len 0 if there is none.  Returns
 * 0, or -1 with a message in err. */
static int prefs_read_all(const char *path, char **data, size_t *len,
                          char *err, size_t errsz)
{
    struct UiBuf b = {0};
    char chunk[4096];
    size_t got;
    *data = NULL;
    *len = 0;
    errno = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno == ENOENT || errno == ENOTDIR) return 0;
        snprintf(err, errsz, "cannot read prefs file '%s': %s", path,
                 strerror(errno));
        return -1;
    }
    while ((got = fread(chunk, 1, sizeof chunk, f)) > 0)
        uibuf_append(&b, chunk, got);
    int bad = ferror(f);
    fclose(f);
    if (bad || b.failed) {
        free(b.data);
        if (bad) snprintf(err, errsz, "cannot read prefs file '%s'", path);
        else snprintf(err, errsz, "prefs file too large");
        return -1;
    }
    *data = b.data;
    *len = b.len;
    return 0;
}

/* The Wii U file system is not known to replace files by renaming, so that port
 * writes in place, as save_txn.c does. */
#ifdef __WIIU__
#define PREFS_CAN_RENAME 0
#else
#define PREFS_CAN_RENAME 1
#endif
#define PREFS_PATH_MAX 4096

/* Test only: SIMEARTH_PREFS_FAULT = temp | write | publish */
static int prefs_fault(const char *kind)
{
    const char *s = getenv("SIMEARTH_PREFS_FAULT");
    return s && !strcmp(s, kind);
}

#if PREFS_CAN_RENAME
/* Find the file to replace: links are followed, so that they stay links.  old is
 * the open file, or NULL if there is none.  Returns 0 if replacing would break a
 * link, and the file must be written in place. */
static int prefs_real_path(const char *path, FILE *old, char *out, size_t n)
{
    int len;
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE h = old ? (HANDLE)_get_osfhandle(_fileno(old)) : NULL;
    if (!old && attr != INVALID_FILE_ATTRIBUTES) return 0;  /* dangling link */
    if (old && GetFileInformationByHandle(h, &info) && info.nNumberOfLinks > 1)
        return 0;
    if (old && attr != INVALID_FILE_ATTRIBUTES &&
        (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        DWORD got = GetFinalPathNameByHandleA(h, out, (DWORD)n, 0);
        return got && got + 64 < n && GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES;
    }
#else
    struct stat st;
    if (!old && lstat(path, &st) == 0) return 0;            /* dangling link */
    if (old) {
        if (fstat(fileno(old), &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink > 1)
            return 0;
        char *real = realpath(path, NULL);
        len = real ? snprintf(out, n, "%s", real) : -1;
        free(real);
        return len >= 0 && (size_t)len + 64 < n;
    }
#endif
    len = snprintf(out, n, "%s", path);
    return len >= 0 && (size_t)len + 64 < n;
}

/* Rename temp over dest, which keeps its content if that fails. */
static int prefs_publish(const char *temp, const char *dest)
{
    if (prefs_fault("publish")) { errno = EACCES; return 0; }
#ifdef _WIN32
    /* Scanners and sync clients briefly hold files open; retry for ~0.2 s. */
    for (int i = 0; ; i++) {
        if (MoveFileExA(temp, dest, MOVEFILE_REPLACE_EXISTING |
                                    MOVEFILE_WRITE_THROUGH)) return 1;
        DWORD e = GetLastError();
        if (i == 10 || (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED)) {
            errno = EACCES;
            return 0;
        }
        Sleep(20);
    }
#else
    return rename(temp, dest) == 0;
#endif
}
#endif

typedef void (*PrefsFill)(FILE *f, const void *arg);

/* Write everything and close f.  Returns 1 if it all reached the disk. */
static int prefs_fill(FILE *f, PrefsFill fill, const void *arg)
{
    errno = 0;
    fill(f, arg);
    int ok = !ferror(f) && fflush(f) == 0;
#if PREFS_CAN_RENAME
#ifdef _WIN32
    ok = ok && _commit(_fileno(f)) == 0;
#else
    ok = ok && fsync(fileno(f)) == 0;
#endif
#endif
    if (ok && prefs_fault("write")) { errno = ENOSPC; ok = 0; }
    int e = errno;
    if (fclose(f) != 0) { e = errno; ok = 0; }
    errno = e;
    return ok;
}

/* Every write of the prefs file.  The new content goes to a temporary file next
 * to it, which then takes its place, so a full disk or a crash cannot lose the
 * old one.  Two cases are written in place instead: a link that replacing would
 * break, and a folder that takes no new files.  A temporary file left by a crash
 * is removed by save_txn_sweep_stale(), which knows this kind of name. */
static int prefs_replace(const char *path, PrefsFill fill, const void *arg,
                         char *err, size_t errsz)
{
    FILE *f = NULL;
    int ok = 0;
#if PREFS_CAN_RENAME
    static unsigned seq;
    char dest[PREFS_PATH_MAX], temp[PREFS_PATH_MAX + 64];
    errno = 0;
    /* Renaming could replace a read-only file, so ask first. */
    FILE *old = fopen(path, "r+b");
    if (!old && errno != ENOENT) goto done;
    int rename_it = prefs_real_path(path, old, dest, sizeof dest);
#ifndef _WIN32
    struct stat st;
    int have_mode = old && fstat(fileno(old), &st) == 0;
#endif
    if (old) fclose(old);
    if (rename_it) {
        for (int tries = 0; tries < 100 && !f; tries++) {
            snprintf(temp, sizeof temp, "%s.%ld-%u.lvtmp", dest, (long)getpid(), ++seq);
            errno = 0;
            if (prefs_fault("temp")) errno = EACCES;
            else f = fopen(temp, "wbx");
            if (!f && errno != EEXIST) break;
        }
        if (f) {
#ifndef _WIN32
            if (have_mode) (void)fchmod(fileno(f), st.st_mode & 0777);
#endif
            ok = prefs_fill(f, fill, arg) && prefs_publish(temp, dest);
            if (!ok) {
                int e = errno;
                (void)remove(temp);
                errno = e;
            }
            goto done;
        }
        if (errno != EACCES && errno != EPERM && errno != ENAMETOOLONG) goto done;
    }
#endif
    errno = 0;
    f = fopen(path, "wb");
    ok = f && prefs_fill(f, fill, arg);
#if PREFS_CAN_RENAME
done:
#endif
    if (!ok)
        snprintf(err, errsz, "cannot write prefs file '%s': %s", path,
                 errno ? strerror(errno) : "write error");
    return ok ? 0 : -1;
}

static void fill_buf(FILE *f, const void *arg)
{
    const struct UiBuf *b = (const struct UiBuf *)arg;
    if (b->len) (void)fwrite(b->data, 1, b->len, f);
}

static void fill_default(FILE *f, const void *arg)
{
    (void)arg;
    host_settings_write_default_prefs(f);
}

int host_prefs_create_default(const char *path, char *err, size_t errsz)
{
    return prefs_replace(path, fill_default, NULL, err, errsz);
}

/* Write b to path and free it. */
static int prefs_write_all(const char *path, struct UiBuf *b, char *err,
                           size_t errsz)
{
    int rc = -1;
    if (b->failed) snprintf(err, errsz, "out of memory updating prefs");
    else rc = prefs_replace(path, fill_buf, b, err, errsz);
    free(b->data);
    return rc;
}

static int host_prefs_rewrite(const char *path, const char *key,
                              const char *value, int remove_key,
                              char *err, size_t errsz)
{
    char scratch[8];
    if (!err || !errsz) {
        err = scratch;
        errsz = sizeof scratch;
    }
    if (err && errsz) err[0] = '\0';
    if (!path || !*path) {
        if (err && errsz) snprintf(err, errsz, "empty host prefs path");
        return -1;
    }
    if (!key || !*key || strpbrk(key, "=\r\n") != NULL) {
        if (err && errsz) snprintf(err, errsz, "invalid prefs key");
        return -1;
    }
    if (!remove_key) {
        if (!value || strpbrk(value, "\r\n") != NULL) {
            if (err && errsz) snprintf(err, errsz, "invalid prefs value");
            return -1;
        }
        if (strlen(key) + strlen(value) >= 900) {
            if (err && errsz) snprintf(err, errsz, "prefs key/value too long");
            return -1;
        }
    }

    char *src;
    size_t src_len;
    if (prefs_read_all(path, &src, &src_len, err, errsz) != 0) return -1;

    struct UiBuf out = {0};
    int replaced = 0;
    if (src && src_len) {
        const char *p = src;
        const char *end = src + src_len;
        if (src_len >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3)) {
            uibuf_append(&out, p, 3);
            p += 3;
        }
        while (p < end) {
            const char *nl = (const char *)memchr(p, '\n', (size_t)(end - p));
            size_t l = nl ? (size_t)(nl - p + 1) : (size_t)(end - p);
            if (ui_line_matches_key(p, l, key)) {
                if (!replaced && !remove_key) {
                    char line[1024];
                    int n = snprintf(line, sizeof line, "%s = %s\n", key, value);
                    if (n > 0 && n < (int)sizeof line) uibuf_append(&out, line, (size_t)n);
                    else out.failed = 1;
                }
                replaced = 1;
            } else {
                uibuf_append(&out, p, l);
            }
            p += l;
        }
    }
    if (!replaced && !remove_key) {
        if (out.len > 0 && out.data[out.len - 1] != '\n')
            uibuf_append(&out, "\n", 1);
        char line[1024];
        int n = snprintf(line, sizeof line, "%s = %s\n", key, value);
        if (n > 0 && n < (int)sizeof line) uibuf_append(&out, line, (size_t)n);
        else out.failed = 1;
    }
    free(src);
    if (remove_key && !replaced) {      /* nothing to change */
        free(out.data);
        return 0;
    }
    return prefs_write_all(path, &out, err, errsz);
}

int host_prefs_update_file(const char *path, const char *key, const char *value,
                           char *err, size_t errsz)
{
    if (!value) {
        if (err && errsz) snprintf(err, errsz, "invalid prefs value");
        return -1;
    }
    return host_prefs_rewrite(path, key, value, 0, err, errsz);
}

int host_prefs_remove_key(const char *path, const char *key,
                          char *err, size_t errsz)
{
    return host_prefs_rewrite(path, key, NULL, 1, err, errsz);
}

/* Would this line, newline included, stop a normal start? */
static int prefs_line_bad(HostSettings *hs, const char *path, int lineno,
                          const char *line, size_t len)
{
    char buf[PREFS_LINE_MAX];
    int before = hs->prefs_problems;
    if (len >= sizeof buf || (len == sizeof buf - 1 && line[len - 1] != '\n'))
        return !prefs_long_line_ok(line, len);
    memcpy(buf, line, len);
    buf[len] = '\0';
    memset(hs->prefs, 0, sizeof hs->prefs);
    (void)prefs_line(hs, path, lineno, buf);
    if (hs->prefs_problems != before) return 1;
    /* Boot also stops at a missing or broken keymap file and the like.  The
     * game files are the exception: safe mode runs with them. */
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = &g_settings[id];
        char why[256];
        if (hs->prefs[id].source && s->type == HOST_TYPE_PATH && s->validate &&
            !(s->flags & HOST_SET_SAFE_KEEP))
            return s->validate(hs->prefs[id].text, why, sizeof why) != 0;
    }
    return 0;
}

int host_prefs_repair(const char *path, char *err, size_t errsz)
{
    static const char NOTE[] = "# disabled by safe mode: ";
    char *src;
    size_t len;
    int fixed = 0, lineno = 0;
    struct UiBuf out = {0};
    if (!path || !*path) return 0;      /* no file in use */
    if (prefs_read_all(path, &src, &len, err, errsz) != 0) return -1;
    HostSettings *hs = (HostSettings *)calloc(1, sizeof *hs);
    if (!hs) {
        free(src);
        snprintf(err, errsz, "out of memory updating prefs");
        return -1;
    }
    hs->safe_mode = 1;
    hs->prefs_problems = 1;     /* not the first problem: print nothing */
    for (size_t at = 0; at < len; ) {
        const char *line = src + at;
        const char *nl = (const char *)memchr(line, '\n', len - at);
        size_t n = nl ? (size_t)(nl - line) + 1 : len - at;
        at += n;
        if (!prefs_line_bad(hs, path, ++lineno, line, n)) {
            uibuf_append(&out, line, n);
            continue;
        }
        fixed++;
        if (lineno == 1 && n >= 3 && !memcmp(line, "\xEF\xBB\xBF", 3)) {
            uibuf_append(&out, line, 3);
            line += 3;
            n -= 3;
        }
        /* Keep it readable, and short enough to be a valid comment. */
        uibuf_append(&out, NOTE, sizeof NOTE - 1);
        for (size_t k = 0; k < n && k < 900 && line[k] != '\r' && line[k] != '\n'; k++)
            uibuf_append(&out, (unsigned char)line[k] < ' ' ? " " : line + k, 1);
        uibuf_append(&out, "\n", 1);
    }
    free(hs);
    free(src);
    if (!fixed) {
        int failed = out.failed;
        free(out.data);
        if (failed) snprintf(err, errsz, "out of memory updating prefs");
        return failed ? -1 : 0;
    }
    return prefs_write_all(path, &out, err, errsz) == 0 ? fixed : -1;
}
