/*
 * builder.h - shared interface between the Lovelock setup/play bootstrap and
 * its graphical builder front-end.
 *
 * The bootstrap (lovelock_setup.c) owns validation, lifting/compiling and game
 * launch.  The graphical menu (builder_gui*.c) only drives those operations,
 * displays progress/log output and persists the selected folders.
 */
#ifndef LOVELOCK_BUILDER_H
#define LOVELOCK_BUILDER_H

#include <stddef.h>

#include "install_detect.h"

#ifndef LOVELOCK_VERSION
#define LOVELOCK_VERSION "0.6.0"
#endif

#define BUILDER_PATH_MAX 2048
#define BUILDER_REQUIRED_COUNT 10

/* Required SimEarth DOS files, in checklist order. */
extern const char *const builder_required_files[BUILDER_REQUIRED_COUNT];

/* Validate a SimEarth folder.  present_mask (if non-NULL) receives one bit per
 * builder_required_files[] entry that exists as a non-empty file.  Returns 0
 * when the folder can be used for --prepare, or -1 with a human-readable
 * reason. */
int builder_validate_game(const char *dir, unsigned *present_mask,
                          char *reason, size_t reasonsz);

/* Search common locations (or just only_root) for SimEarth folders, checking
 * complete ones with builder_validate_game().  Suggests only: the user picks. */
int builder_detect_games(const char *only_root, volatile int *cancel,
                         InstallDetectResult *out);

/* Path/util helpers shared with the GUI. */
int builder_abs_path(const char *path, char *out, size_t outsz);
int builder_dir_exists(const char *path);
int builder_file_nonempty(const char *path);
int builder_make_dirs(const char *path);
const char *builder_default_data_dir(char *out, size_t outsz);
const char *builder_config_path(char *out, size_t outsz);

/* 1 when <data>/build/Lovelock(.exe) and ready.json exist. */
int builder_build_ready(const char *data_dir, char *binary_out, size_t binary_sz);

/* Run the existing --prepare / --play logic in-process (used by the GUI).
 * Builder output is still written to logs; additionally, when an output hook
 * is installed, raw console/log chunks are forwarded to it. */
typedef void (*BuilderOutputHook)(const char *chunk, size_t len, void *user);
void builder_set_output_hook(BuilderOutputHook hook, void *user);

int builder_prepare_game(const char *game_dir, const char *data_dir);
/* Returns 0 when the built game ran to completion (*exit_code receives its
 * status), or -1 when it could not be launched. */
int builder_play_game(const char *data_dir, int *exit_code);

/* Console/terminal detection.  On Windows the bootstrap is linked as a GUI
 * subsystem executable: this attaches/reopens the parent console when run
 * from a terminal or script and returns 0 only for a desktop double-click
 * with no console. */
int builder_has_terminal(void);

/* Graphical builder entry point (returns process exit status). */
int builder_gui_run(const char *initial_game, const char *initial_data);

#endif /* LOVELOCK_BUILDER_H */
