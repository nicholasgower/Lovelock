/*
 * crash_report.h - self-contained crash reporting for Lovelock.
 *
 * Hosts the guest inside a guard (Win32 SEH __try/__except on MSVC, POSIX
 * signal handlers with an alternate signal stack elsewhere), tees console
 * output into a bounded ring, and turns fatal host/guest outcomes into a
 * report file plus an error window with Copy report and Open GitHub Issue
 * actions.  Nothing is ever submitted automatically.
 *
 * The module is intentionally independent of the main host UI: the platform
 * window (Win32 GDI or SDL2) lives in crash_report.c and can later be routed
 * through a shared host UI layer.  Tests inject CrashReportHooks to verify
 * report formatting, Copy/Open URL actions and recursion handling headlessly.
 */
#ifndef SIMEARTH_CRASH_REPORT_H
#define SIMEARTH_CRASH_REPORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CRASH_REPORT_GITHUB_NEW_ISSUE_URL \
    "https://github.com/nicholasgower/Lovelock/issues/new"
#define CRASH_REPORT_RING_BYTES (64u * 1024u)
#define CRASH_REPORT_FILE "work/crash_report.txt"

enum CrashReportAction {
    CRASH_ACTION_NONE = 0,
    CRASH_ACTION_COPY = 1,
    CRASH_ACTION_OPEN_GITHUB = 2,
    CRASH_ACTION_CLOSE = 3
};

typedef struct CrashReportInfo {
    const char *kind;     /* host-fault, guest-runtime, runtime-validation, ... */
    const char *summary;  /* short human-readable summary */
    const char *detail;   /* optional signal/exception detail */
    int exit_code;        /* process exit status associated with the report */
} CrashReportInfo;

typedef struct CrashReportHooks {
    void *user;
    /* Optional injected UI instead of the built-in platform window.  Return 0
     * when handled.  If *action is set, that action is performed afterwards. */
    int (*show)(void *user, const char *report_text, const char *report_path,
                const char *github_url, int *action);
    /* Optional injected clipboard / browser backends (return 0 on success). */
    int (*copy)(void *user, const char *text);
    int (*open_url)(void *user, const char *url);
} CrashReportHooks;

/* Configure version/settings metadata included in every report. */
void crash_report_configure(const char *version, const char *settings_text);
void crash_report_set_hooks(const CrashReportHooks *hooks);

/* Install the bounded console tee and host fault handlers.  Idempotent. */
int  crash_report_install(void);
/* Flush/stop the console tee (idempotent; safe to call from normal exit). */
void crash_report_shutdown(void);
int  crash_report_tee_active(void);
/* Flush stdio and wait briefly for the tee reader threads to catch up. */
void crash_report_sync_console(void);

/* Run fn(arg) inside the host fault guard.  Returns 0 on normal return and
 * nonzero when a host fault was caught; the fault detail is then available
 * through the crash_report_fault_* accessors. */
int  crash_report_run_guarded(void (*fn)(void *), void *arg);
const char *crash_report_fault_kind(void);
const char *crash_report_fault_summary(void);
const char *crash_report_fault_detail(void);
int  crash_report_fault_exit_code(void);

/* Handle a fatal outcome: capture console, format report, write
 * work/crash_report.txt, show UI (windowed) or print a concise marker
 * (headless / no UI backend), and return the exit code to use.  Never blocks
 * in headless mode and never calls UI code directly from a signal handler. */
int crash_report_handle_fatal(const char *kind, const char *summary,
                              int exit_code);
int crash_report_handle_host_fault(void);
int crash_report_handle_validation_failure(const char *summary);

/* Classify a nonzero DOS termination using captured console output. */
void crash_report_classify_guest_exit(int exit_code, char *kind,
                                      size_t kind_cap, char *summary,
                                      size_t summary_cap);

/* 1 if the captured console output has this text.  Waits for the capture to
 * catch up first. */
int crash_report_console_contains(const char *text);

/* Build/format helpers (also used by unit tests). */
int crash_report_format_text(char *out, size_t out_cap,
                             const CrashReportInfo *info,
                             const char *console_text, size_t console_len,
                             int console_truncated,
                             unsigned long long console_total);
int crash_report_build_github_url(char *out, size_t out_cap,
                                  const char *report_text);
int crash_report_perform_action(int action, const char *report_text,
                                const char *github_url);
const char *crash_report_last_report_path(void);
const char *crash_report_last_report_text(void);
const char *crash_report_last_github_url(void);

/* Test-only fault-injection hook (SIMEARTH_CRASH_TEST env var).  Supported
 * values: segv, abort, fpe, ill, recursion, r6000, r6001, guest_exit[:N],
 * fatal_validation.  Used by headless tests; has no effect when unset. */
int  crash_report_test_requested(const char *name);
void crash_report_test_hook_guest(void);
/* Crash now in one of these ways; for scripts that play first. */
void crash_report_test_crash(const char *how);

#ifdef __cplusplus
}
#endif

#endif
