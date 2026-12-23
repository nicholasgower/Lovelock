/*
 * file_dialog.h - host OS file dialogs for the guest Save/Load Planet picker.
 *
 * The guest MAP.OVL save/load flows call ovl24_2E937 for their DOS file
 * picker.  This host adapter replaces that picker with a native OS dialog
 * (Windows common dialogs, macOS panels, or zenity/kdialog on Linux), hands the
 * guest a synthetic DOS-safe filename, and maps that filename in the DOS file layer
 * to the host-chosen path.  Guest serialization, save backups, error modals
 * and Cancel semantics stay in the lifted game code.
 *
 * Headless/scripted runs never open a visible dialog: SIMEARTH_HEADLESS keeps
 * the original guest picker unless SIMEARTH_FILE_DIALOG_SCRIPT supplies a
 * fake dialog script (see docs/QOL.md).
 */
#ifndef SIMEARTH_FILE_DIALOG_H
#define SIMEARTH_FILE_DIALOG_H

#include "cpu.h"
#include <stddef.h>

enum {
    FILE_DIALOG_KIND_NONE = 0,
    FILE_DIALOG_KIND_SAVE = 1,
    FILE_DIALOG_KIND_LOAD = 2
};

typedef struct FileDialogRequest {
    int is_save;
    int folder;                 /* choose an existing folder instead of a file */
    void *owner;                /* parent HWND on Windows; NULL = the game window */
    const char *title;
    const char *default_path;   /* suggested full path or filename (may be NULL) */
    const char *filter_label;
    const char *filter_pattern;
    const char *ext;            /* added to a new name without one; NULL = ".pla" */
    const char *initial_dir;    /* optional starting directory (may be NULL) */
} FileDialogRequest;

typedef enum {
    FILE_DIALOG_RESULT_CHOSEN = 1,
    FILE_DIALOG_RESULT_CANCELLED = 0,
    FILE_DIALOG_RESULT_UNAVAILABLE = -1,
    FILE_DIALOG_RESULT_ERROR = -2
} FileDialogResult;

typedef FileDialogResult (*FileDialogProviderFn)(void *user,
                                                 const FileDialogRequest *req,
                                                 char *out, size_t outsz);

/* Inject a custom provider (NULL restores the default platform/fake
 * provider).  An injected provider enables the host-dialog path even in
 * headless runs; tests use this or SIMEARTH_FILE_DIALOG_SCRIPT. */
void file_dialog_set_provider(FileDialogProviderFn fn, void *user);

/* Called from recomp_enter() for lifted function entries.  Returns nonzero
 * when the guest function body must be skipped (the caller return address
 * has already been popped and AX set). */
int file_dialog_guest_enter(CPU *cpu, const char *fn);

/* Show the Save dialog for the host itself, suggesting the planet's name.  title
 * may be NULL.  On CHOSEN, out is an absolute UTF-8 path that has not been checked further. */
FileDialogResult file_dialog_ask_save(CPU *cpu, const char *title, char *out, size_t outsz);

/* Resolve a synthetic DOS filename handed to the guest by the dialog hook to
 * the host-chosen path.  Returns 1 on a match and fills kind/host_path. */
int file_dialog_lookup_mapping(const char *dos_name, int *kind,
                               char *host_path, size_t host_path_size);

/* True when host file dialogs are active for this process. */
int file_dialog_enabled(void);

/* Let the player choose a folder.  SIMEARTH_FILE_DIALOG_SCRIPT answers with
 * "folder:PATH"; without it this opens a native dialog, so do not call it in
 * headless runs.  The path is UTF-8.  On anything but CHOSEN or CANCELLED, file_dialog_last_error()
 * has the reason. */
FileDialogResult file_dialog_choose_folder(const char *title, const char *initial,
                                           void *owner, char *out, size_t outsz);

/* Let the player choose a planet file to load, starting where they last loaded
 * or saved one.  Otherwise the same.  UNAVAILABLE without a dialog if
 * file_dialog_enabled() is 0. */
FileDialogResult file_dialog_choose_planet(char *out, size_t outsz);

/* Let the player choose a bundle of planets (save_bundle.h) to open or, if suggest is
 * a file name, to write.  Returns like file_dialog_choose_planet(). */
FileDialogResult file_dialog_choose_bundle(const char *suggest, char *out, size_t outsz);

/* Last host-side dialog error/refusal message (for diagnostics/tests). */
const char *file_dialog_last_error(void);

/* Clear cached script/mapping state (tests/selftests). */
void file_dialog_reset_for_tests(void);

#endif
