/*
 * win_args.h - quoting for Windows command lines.
 *
 * Windows passes a program one string, which its C runtime splits again.
 * _spawnv() only joins the arguments with spaces, so each one must be quoted to
 * arrive unchanged.
 */
#ifndef LOVELOCK_HOST_WIN_ARGS_H
#define LOVELOCK_HOST_WIN_ARGS_H

/* arg as it must appear on the command line, or NULL if out of memory.  The
 * caller frees it. */
char *host_quote_win_arg(const char *arg);

#endif
