/*
 * mac_app.h - macOS parts of the host, built only into Lovelock.app.
 *
 * CMake defines LOVELOCK_MAC_APP and compiles mac_app.m for macOS builds with
 * SDL2.  Headless macOS builds do not need AppKit and leave both out.
 */
#ifndef LOVELOCK_MAC_APP_H
#define LOVELOCK_MAC_APP_H

#include "../file_dialog.h"
#include "save_files.h"

/* Finder starts applications in "/", where saves and logs cannot be written.
 * In that case only, move to ~/Library/Application Support/Lovelock (created
 * if needed).  Returns 1 if the directory changed. */
int mac_app_enter_data_dir(void);

/* NSSavePanel / NSOpenPanel provider for file_dialog.c.  Call it on the main
 * thread.  Reports "unavailable" when there is no desktop session. */
FileDialogResult mac_file_dialog_provider(void *user,
                                          const FileDialogRequest *req,
                                          char *out, size_t outsz);

/* Move a file to the Trash (SaveTrashFn without user). */
SaveTrashResult mac_move_to_trash(const char *path, char *err, size_t err_n);

#endif
