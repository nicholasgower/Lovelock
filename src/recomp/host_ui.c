/*
 * host_ui.c - overlay root, F9 settings page, prefs writer and headless test
 * backend (issues #4 and #40).  See host_ui.h and docs/OVERLAY.md.
 */
#include "host_ui.h"
#include "host/host_clipboard.h"
#include "host/host_text.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

/* ---- setting metadata / classification --------------------------------- */

static const char *const g_scale_choices[] = {
    "auto", "1", "2", "3", "fit", NULL
};
static const char *const g_sound_choices[] = {
    "auto", "config", "adlib", "sb", "pc", "covox", "tandy", "none", NULL
};

static const HostUiSettingDesc g_settings[HOST_UI_SET_COUNT] = {
    {
        HOST_UI_SET_SCALE, "scale", "Scale", "--scale", HOST_UI_TYPE_ENUM,
        0, g_scale_choices, 0, 0, 0,
        "Window integer scale; applied live by resizing the window"
    },
    {
        HOST_UI_SET_FULLSCREEN, "fullscreen", "Fullscreen",
        "--fullscreen / --windowed", HOST_UI_TYPE_BOOL, 0, NULL, 0, 1, 1,
        "Borderless/desktop fullscreen; toggled live like F11/Alt+Enter"
    },
    {
        HOST_UI_SET_VOLUME, "volume", "Volume", "--volume", HOST_UI_TYPE_INT,
        0, NULL, 0, 100, 5,
        "Host master output volume 0..100; applied live at the PCM boundary"
    },
    {
        HOST_UI_SET_MUTE, "mute", "Mute", "--mute / --no-mute",
        HOST_UI_TYPE_BOOL, 0, NULL, 0, 1, 1,
        "Host master output mute; applied live at the PCM boundary"
    },
    {
        HOST_UI_SET_SAVE_BACKUPS, "save_backups", "Save backups",
        "--save-backups / --no-save-backups", HOST_UI_TYPE_BOOL, 0, NULL, 0, 1, 1,
        "Copy prior .pla saves to work/backups before guest overwrites; live"
    },
    {
        HOST_UI_SET_SOUND, "sound", "Sound", "--sound", HOST_UI_TYPE_ENUM,
        1, g_sound_choices, 0, 0, 0,
        "Guest sound policy; sound hardware/driver is initialized at boot"
    },
    {
        HOST_UI_SET_SUBSTITUTE_RESOURCES, "substitute_resources",
        "Extra resources", "--substitute-resources / --no-substitute-resources",
        HOST_UI_TYPE_BOOL, 1, NULL, 0, 1, 1,
        "Fallback alternate-mode resources; boot/lazy init is not refreshed live"
    },
    {
        HOST_UI_SET_ENHANCE, "enhance", "Enhancements",
        "--enhance / --no-enhance", HOST_UI_TYPE_TEXT, 1, NULL, 0, 0, 0,
        "Opt-in enhancement list (guest-trace, mute-focus, menu-es, reference-audio); hooks set at boot"
    },
    {
        HOST_UI_SET_GAME_DIR, "game_dir", "Game dir", "--game-dir",
        HOST_UI_TYPE_TEXT, 1, NULL, 0, 0, 0,
        "Game files directory; SIMEARTH.EXE/resources are loaded at boot"
    },
    {
        HOST_UI_SET_EXE, "exe", "Game EXE", "--exe", HOST_UI_TYPE_TEXT,
        1, NULL, 0, 0, 0,
        "Override SIMEARTH.EXE path; guest image is loaded at boot"
    },
    {
        HOST_UI_SET_KEYMAP, "keymap", "Keymap", "--keymap", HOST_UI_TYPE_TEXT,
        1, NULL, 0, 0, 0,
        "Host key remap file; validated/loaded at boot"
    },
};

int host_ui_setting_count(void) { return HOST_UI_SET_COUNT; }

const HostUiSettingDesc *host_ui_setting_desc(int id)
{
    if (id < 0 || id >= HOST_UI_SET_COUNT) return NULL;
    return &g_settings[id];
}

/* ---- small helpers ------------------------------------------------------ */

#define HOST_UI_MODE_LIST 0
#define HOST_UI_MODE_EDIT 1
#define HOST_UI_MODE_CONFIRM 2

static int ui_str_eq_ci(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

static void ui_log(HostUi *ui, const char *fmt, ...)
{
    if (!ui || !ui->host.log) return;
    char buf[640];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    ui->host.log(ui->host.user, buf);
}

static void ui_status(HostUi *ui, int is_error, const char *fmt, ...)
{
    char buf[sizeof ui->status];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    snprintf(ui->status, sizeof ui->status, "%s", buf);
    ui->status_is_error = is_error ? 1 : 0;
    ui->status_seq++;
}

static void ui_clear_status(HostUi *ui)
{
    ui->status[0] = '\0';
    ui->status_is_error = 0;
    ui->status_seq++;
}

static int ui_parse_bool_text(const char *s, int *out)
{
    if (!s) return -1;
    while (*s && isspace((unsigned char)*s)) s++;
    char buf[32];
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) n--;
    if (n >= sizeof buf) return -1;
    memcpy(buf, s, n);
    buf[n] = '\0';
    if (!strcmp(buf, "1") || ui_str_eq_ci(buf, "true") ||
        ui_str_eq_ci(buf, "yes") || ui_str_eq_ci(buf, "on")) {
        *out = 1;
        return 0;
    }
    if (!strcmp(buf, "0") || ui_str_eq_ci(buf, "false") ||
        ui_str_eq_ci(buf, "no") || ui_str_eq_ci(buf, "off")) {
        *out = 0;
        return 0;
    }
    return -1;
}

static int ui_choice_index(const HostUiSettingDesc *desc, const char *s)
{
    if (!desc || !desc->choices || !s) return -1;
    while (*s && isspace((unsigned char)*s)) s++;
    char buf[64];
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) n--;
    if (n == 0 || n >= sizeof buf) return -1;
    memcpy(buf, s, n);
    buf[n] = '\0';
    for (int i = 0; desc->choices[i]; i++)
        if (ui_str_eq_ci(buf, desc->choices[i])) return i;
    return -1;
}

static int ui_choice_count(const HostUiSettingDesc *desc)
{
    int n = 0;
    if (desc && desc->choices)
        while (desc->choices[n]) n++;
    return n;
}

static void ui_persist_text_from_state(int id, const HostUiSettingState *st,
                                       char *buf, size_t bufsz)
{
    const HostUiSettingDesc *desc = host_ui_setting_desc(id);
    if (!buf || !bufsz) return;
    buf[0] = '\0';
    if (!desc) return;
    switch (desc->type) {
        case HOST_UI_TYPE_ENUM: {
            int n = ui_choice_count(desc);
            int idx = 0;
            if (n > 0) {
                idx = st->i;
                if (idx < 0) idx = 0;
                if (idx >= n) idx = n - 1;
            }
            snprintf(buf, bufsz, "%s", n > 0 ? desc->choices[idx] : "");
            break;
        }
        case HOST_UI_TYPE_BOOL:
            snprintf(buf, bufsz, "%s", st->i ? "true" : "false");
            break;
        case HOST_UI_TYPE_INT:
            snprintf(buf, bufsz, "%d", st->i);
            break;
        case HOST_UI_TYPE_TEXT:
            if (st->text[0])
                snprintf(buf, bufsz, "%s", st->text);
            else if (id == HOST_UI_SET_ENHANCE)
                snprintf(buf, bufsz, "none");
            else
                snprintf(buf, bufsz, "%s", "");
            break;
    }
}

static void ui_value_text_from_state(int id, const HostUiSettingState *st,
                                     char *buf, size_t bufsz)
{
    const HostUiSettingDesc *desc = host_ui_setting_desc(id);
    if (!buf || !bufsz) return;
    buf[0] = '\0';
    if (!desc) return;
    switch (desc->type) {
        case HOST_UI_TYPE_ENUM: {
            int n = ui_choice_count(desc);
            int idx = n > 0 ? st->i : 0;
            if (idx < 0) idx = 0;
            if (n > 0 && idx >= n) idx = n - 1;
            snprintf(buf, bufsz, "%s", n > 0 ? desc->choices[idx] : "");
            break;
        }
        case HOST_UI_TYPE_BOOL:
            snprintf(buf, bufsz, "%s", st->i ? "on" : "off");
            break;
        case HOST_UI_TYPE_INT:
            snprintf(buf, bufsz, "%d", st->i);
            break;
        case HOST_UI_TYPE_TEXT:
            if (st->text[0]) {
                snprintf(buf, bufsz, "%s", st->text);
            } else {
                switch (id) {
                    case HOST_UI_SET_ENHANCE: snprintf(buf, bufsz, "none"); break;
                    case HOST_UI_SET_EXE: snprintf(buf, bufsz, "(auto)"); break;
                    case HOST_UI_SET_GAME_DIR: snprintf(buf, bufsz, "(built-in)"); break;
                    case HOST_UI_SET_KEYMAP: snprintf(buf, bufsz, "(none)"); break;
                    default: snprintf(buf, bufsz, "(empty)"); break;
                }
            }
            break;
    }
}

/* Visible row label; the pass-through key is settings.<prefs key>. */
static const char *ui_label(const HostUiSettingDesc *desc)
{
    char key[64];
    snprintf(key, sizeof key, "settings.%s", desc->key);
    return host_text(key, desc->label);
}

/* ---- initialization / value accessors ---------------------------------- */

static void ui_pages_init(HostUi *ui);

void host_ui_init(HostUi *ui, const HostUiHost *host)
{
    if (!ui) return;
    memset(ui, 0, sizeof *ui);
    if (host) ui->host = *host;
    ui->mode = HOST_UI_MODE_LIST;
    ui->edit_setting = -1;
    ui->confirm_choice = HOST_UI_CONFIRM_CANCEL;
    ui->hover_row = -1;
    ui->hover_button = -1;
    ui_pages_init(ui);
    ui->initialized = 1;
    /* Built-in defaults (mirroring main.c with no CLI/env/prefs). */
    host_ui_set_initial(ui, HOST_UI_SET_SCALE, "auto", HOST_UI_SRC_DEFAULT);
    host_ui_set_initial(ui, HOST_UI_SET_FULLSCREEN, "0", HOST_UI_SRC_DEFAULT);
    host_ui_set_initial(ui, HOST_UI_SET_VOLUME, "100", HOST_UI_SRC_DEFAULT);
    host_ui_set_initial(ui, HOST_UI_SET_MUTE, "0", HOST_UI_SRC_DEFAULT);
    host_ui_set_initial(ui, HOST_UI_SET_SAVE_BACKUPS, "1", HOST_UI_SRC_DEFAULT);
    host_ui_set_initial(ui, HOST_UI_SET_SOUND, "auto", HOST_UI_SRC_DEFAULT);
    host_ui_set_initial(ui, HOST_UI_SET_SUBSTITUTE_RESOURCES, "0",
                        HOST_UI_SRC_DEFAULT);
    host_ui_set_initial(ui, HOST_UI_SET_ENHANCE, "", HOST_UI_SRC_DEFAULT);
    host_ui_set_initial(ui, HOST_UI_SET_GAME_DIR, "", HOST_UI_SRC_DEFAULT);
    host_ui_set_initial(ui, HOST_UI_SET_EXE, "", HOST_UI_SRC_DEFAULT);
    host_ui_set_initial(ui, HOST_UI_SET_KEYMAP, "", HOST_UI_SRC_DEFAULT);
}

int host_ui_set_initial(HostUi *ui, HostUiSettingId id, const char *text,
                        HostUiSource source)
{
    if (!ui || !ui->initialized) return -1;
    const HostUiSettingDesc *desc = host_ui_setting_desc((int)id);
    if (!desc) return -1;
    HostUiSettingState st;
    memset(&st, 0, sizeof st);
    if (source < HOST_UI_SRC_DEFAULT || source > HOST_UI_SRC_CLI)
        source = HOST_UI_SRC_DEFAULT;
    st.source = source;
    const char *s = text ? text : "";
    switch (desc->type) {
        case HOST_UI_TYPE_ENUM: {
            int idx = (*s) ? ui_choice_index(desc, s) : 0;
            if (idx < 0) return -1;
            st.i = idx;
            break;
        }
        case HOST_UI_TYPE_BOOL: {
            int v = 0;
            if (!*s) v = 0;
            else if (ui_parse_bool_text(s, &v) != 0) return -1;
            st.i = v ? 1 : 0;
            break;
        }
        case HOST_UI_TYPE_INT: {
            if (!*s) return -1;
            errno = 0;
            char *end = NULL;
            long v = strtol(s, &end, 10);
            if (end == s || errno == ERANGE) return -1;
            while (end && *end && isspace((unsigned char)*end)) end++;
            if (!end || *end) return -1;
            if (v < desc->min) v = desc->min;
            if (v > desc->max) v = desc->max;
            st.i = (int)v;
            break;
        }
        case HOST_UI_TYPE_TEXT:
            if (strlen(s) >= sizeof st.text) return -1;
            snprintf(st.text, sizeof st.text, "%s", s);
            break;
    }
    ui->s[id] = st;
    return 0;
}

int host_ui_restart_needed(const HostUi *ui)
{
    if (!ui || !ui->initialized) return 0;
    for (int i = 0; i < HOST_UI_SET_COUNT; i++)
        if (ui->s[i].pending_restart) return 1;
    return 0;
}

int host_ui_take_restart_request(HostUi *ui)
{
    if (!ui || !ui->restart_requested) return 0;
    ui->restart_requested = 0;
    return 1;
}

int host_ui_setting_locked(const HostUi *ui, HostUiSettingId id)
{
    if (!ui || id < 0 || id >= HOST_UI_SET_COUNT) return 0;
    HostUiSource src = ui->s[id].source;
    return src == HOST_UI_SRC_CLI || src == HOST_UI_SRC_ENV;
}

const char *host_ui_setting_persist_text(const HostUi *ui, HostUiSettingId id,
                                         char *buf, size_t bufsz)
{
    if (!buf || !bufsz) return "";
    buf[0] = '\0';
    if (!ui || id < 0 || id >= HOST_UI_SET_COUNT) return buf;
    ui_persist_text_from_state((int)id, &ui->s[id], buf, bufsz);
    return buf;
}

const char *host_ui_setting_value_text(const HostUi *ui, HostUiSettingId id,
                                       char *buf, size_t bufsz)
{
    if (!buf || !bufsz) return "";
    buf[0] = '\0';
    if (!ui || id < 0 || id >= HOST_UI_SET_COUNT) return buf;
    ui_value_text_from_state((int)id, &ui->s[id], buf, bufsz);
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

static int ui_line_matches_key(const char *line, size_t len, const char *key)
{
    if (len >= 1024) return 0;
    char buf[1024];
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
    return ui_str_eq_ci(s, key);
}

static int host_prefs_rewrite(const char *path, const char *key,
                              const char *value, int remove_key,
                              char *err, size_t errsz)
{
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

    char *src = NULL;
    size_t src_len = 0;
    errno = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno != ENOENT && errno != ENOTDIR) {
            if (err && errsz)
                snprintf(err, errsz, "cannot read prefs file '%s': %s",
                         path, strerror(errno));
            return -1;
        }
    } else {
        size_t cap = 4096;
        src = (char *)malloc(cap + 1);
        if (!src) {
            fclose(f);
            if (err && errsz) snprintf(err, errsz, "out of memory reading prefs");
            return -1;
        }
        for (;;) {
            if (src_len + 4096 > cap) {
                if (cap > (1u << 22)) {
                    free(src);
                    fclose(f);
                    if (err && errsz) snprintf(err, errsz, "prefs file too large");
                    return -1;
                }
                cap *= 2;
                char *np = (char *)realloc(src, cap + 1);
                if (!np) {
                    free(src);
                    fclose(f);
                    if (err && errsz) snprintf(err, errsz, "out of memory reading prefs");
                    return -1;
                }
                src = np;
            }
            size_t got = fread(src + src_len, 1, 4096, f);
            src_len += got;
            if (got < 4096) {
                if (ferror(f)) {
                    free(src);
                    fclose(f);
                    if (err && errsz)
                        snprintf(err, errsz, "cannot read prefs file '%s'", path);
                    return -1;
                }
                break;
            }
        }
        fclose(f);
        if (src) src[src_len] = '\0';
    }

    struct UiBuf out = {0};
    int replaced = 0;
    if (src && src_len) {
        const char *p = src;
        const char *end = src + src_len;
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
    if (out.failed || (out.len && !out.data)) {
        free(out.data);
        if (err && errsz) snprintf(err, errsz, "out of memory updating prefs");
        return -1;
    }
    FILE *wf = fopen(path, "wb");
    if (!wf) {
        if (err && errsz)
            snprintf(err, errsz, "cannot write prefs file '%s': %s",
                     path, strerror(errno));
        free(out.data);
        return -1;
    }
    size_t wr = out.len ? fwrite(out.data, 1, out.len, wf) : 0;
    int ok = (wr == out.len) && (fflush(wf) == 0);
    if (fclose(wf) != 0) ok = 0;
    free(out.data);
    if (!ok) {
        if (err && errsz)
            snprintf(err, errsz, "cannot write prefs file '%s'", path);
        return -1;
    }
    return 0;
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

/* ---- commit / edit helpers ---------------------------------------------- */

static void ui_locked_message(HostUi *ui, HostUiSettingId id)
{
    const HostUiSettingDesc *desc = host_ui_setting_desc((int)id);
    const char *src = host_ui_source_name(ui->s[id].source);
    if (desc) {
        ui_status(ui, 1, host_text("settings.status.locked",
                                   "%s is fixed by %s this session"),
                  ui_label(desc), ui->s[id].source == HOST_UI_SRC_CLI ? "CLI" : "env");
        ui_log(ui, "[UI] locked id=%s source=%s", desc->key, src);
    }
}

static int ui_commit_state(HostUi *ui, HostUiSettingId id,
                           const HostUiSettingState *cand, int *changed)
{
    const HostUiSettingDesc *desc = host_ui_setting_desc((int)id);
    if (!desc || !cand) return -1;
    if (changed) *changed = 0;
    char persist[1024];
    ui_persist_text_from_state((int)id, cand, persist, sizeof persist);
    char err[256];
    err[0] = '\0';
    if (ui->host.validate &&
        ui->host.validate(ui->host.user, id, persist, err, sizeof err) != 0) {
        if (!err[0]) snprintf(err, sizeof err, "invalid value");
        ui_status(ui, 1, "%s: %s", ui_label(desc), err);
        ui_log(ui, "[UI] error id=%s value=%s: %s", desc->key, persist, err);
        return -1;
    }
    if (!ui->host.prefs_path || !*ui->host.prefs_path) {
        ui_status(ui, 1, host_text("settings.status.no_prefs",
                                   "%s: no host prefs file configured"),
                  ui_label(desc));
        ui_log(ui, "[UI] error id=%s: no prefs file", desc->key);
        return -1;
    }
    int clear_optional = !persist[0] &&
        (id == HOST_UI_SET_GAME_DIR || id == HOST_UI_SET_EXE ||
         id == HOST_UI_SET_KEYMAP);
    int wrc = clear_optional ?
        host_prefs_remove_key(ui->host.prefs_path, desc->key, err, sizeof err) :
        host_prefs_update_file(ui->host.prefs_path, desc->key, persist,
                               err, sizeof err);
    if (wrc != 0) {
        if (!err[0]) snprintf(err, sizeof err, "cannot update prefs");
        ui_status(ui, 1, "%s: %s", ui_label(desc), err);
        ui_log(ui, "[UI] error id=%s value=%s: %s", desc->key, persist, err);
        return -1;
    }
    if (!desc->restart_required && ui->host.apply) {
        char aerr[256];
        aerr[0] = '\0';
        if (ui->host.apply(ui->host.user, id, persist, aerr, sizeof aerr) != 0) {
            if (!aerr[0]) snprintf(aerr, sizeof aerr, "apply failed");
            ui_status(ui, 1, "%s: %s", ui_label(desc), aerr);
            ui_log(ui, "[UI] error id=%s apply failed: %s", desc->key, aerr);
            return -1;
        }
    }
    ui->s[id] = *cand;
    ui->s[id].source = clear_optional ? HOST_UI_SRC_DEFAULT : HOST_UI_SRC_PREFS;
    ui->s[id].pending_restart = desc->restart_required ? 1 : 0;
    if (changed) *changed = 1;
    if (clear_optional) {
        ui_status(ui, 0, host_text("settings.status.cleared",
                                   "Cleared %s (restart required)"), desc->key);
        ui_log(ui, "[UI] cleared %s source=prefs mode=restart-required",
               desc->key);
        ui_log(ui, "[UI] pending_restart id=%s value=", desc->key);
    } else if (desc->restart_required) {
        ui_status(ui, 0, host_text("settings.status.saved_restart",
                                   "Saved %s = %s (restart required)"),
                  desc->key, persist);
        ui_log(ui, "[UI] set %s=%s source=prefs mode=restart-required",
               desc->key, persist);
        ui_log(ui, "[UI] pending_restart id=%s value=%s", desc->key, persist);
    } else {
        ui_status(ui, 0, host_text("settings.status.saved_live",
                                   "Saved %s = %s (applied)"),
                  desc->key, persist);
        ui_log(ui, "[UI] set %s=%s source=prefs mode=live",
               desc->key, persist);
    }
    return 0;
}

static int ui_adjust_selected(HostUi *ui, int delta)
{
    if (ui->selected < 0 || ui->selected >= HOST_UI_SET_COUNT) return 0;
    HostUiSettingId id = (HostUiSettingId)ui->selected;
    const HostUiSettingDesc *desc = host_ui_setting_desc((int)id);
    if (!desc) return 0;
    if (host_ui_setting_locked(ui, id)) {
        ui_locked_message(ui, id);
        return HOST_UI_EVENT_HANDLED;
    }
    HostUiSettingState cand = ui->s[id];
    int changed_val = 0;
    switch (desc->type) {
        case HOST_UI_TYPE_ENUM: {
            int n = ui_choice_count(desc);
            if (n <= 1) return HOST_UI_EVENT_HANDLED;
            int nv = (cand.i + delta) % n;
            if (nv < 0) nv += n;
            if (nv == cand.i) return HOST_UI_EVENT_HANDLED;
            cand.i = nv;
            changed_val = 1;
            break;
        }
        case HOST_UI_TYPE_BOOL:
            cand.i = cand.i ? 0 : 1;
            changed_val = 1;
            break;
        case HOST_UI_TYPE_INT: {
            int nv = cand.i + delta * (desc->step > 0 ? desc->step : 1);
            if (nv < desc->min) nv = desc->min;
            if (nv > desc->max) nv = desc->max;
            if (nv == cand.i) return HOST_UI_EVENT_HANDLED;
            cand.i = nv;
            changed_val = 1;
            break;
        }
        case HOST_UI_TYPE_TEXT:
        default:
            return HOST_UI_EVENT_HANDLED;
    }
    if (!changed_val) return HOST_UI_EVENT_HANDLED;
    int changed = 0;
    if (ui_commit_state(ui, id, &cand, &changed) == 0 && changed)
        return HOST_UI_EVENT_CHANGED | HOST_UI_EVENT_HANDLED;
    return HOST_UI_EVENT_HANDLED;
}

static int ui_start_edit(HostUi *ui, int setting)
{
    if (setting < 0 || setting >= HOST_UI_SET_COUNT) return 0;
    const HostUiSettingDesc *desc = host_ui_setting_desc(setting);
    if (!desc || desc->type != HOST_UI_TYPE_TEXT) return 0;
    ui->mode = HOST_UI_MODE_EDIT;
    ui->edit_setting = setting;
    snprintf(ui->edit_buf, sizeof ui->edit_buf, "%s", ui->s[setting].text);
    /* Editing an off enhancement list starts empty so the user can type the
     * new feature list directly; an empty commit normalizes back to "none". */
    if (setting == HOST_UI_SET_ENHANCE &&
        (ui_str_eq_ci(ui->edit_buf, "none") || ui_str_eq_ci(ui->edit_buf, "off") ||
         !strcmp(ui->edit_buf, "0")))
        ui->edit_buf[0] = '\0';
    hw_field_init(&ui->field, ui->edit_buf, sizeof ui->edit_buf, 1);
    ui->edit_len = ui->field.len;
    ui->hover_button = -1;
    ui_clear_status(ui);
    ui_log(ui, "[UI] edit id=%s", desc->key);
    return 1;
}

static void ui_cancel_edit(HostUi *ui)
{
    const HostUiSettingDesc *desc =
        ui->edit_setting >= 0 && ui->edit_setting < HOST_UI_SET_COUNT ?
        host_ui_setting_desc(ui->edit_setting) : NULL;
    int setting = ui->edit_setting;
    ui->mode = HOST_UI_MODE_LIST;
    ui->edit_setting = -1;
    ui->edit_buf[0] = '\0';
    ui->edit_len = 0;
    if (desc) {
        ui_status(ui, 0, "%s",
              host_text("settings.status.edit_cancelled", "Edit cancelled"));
        ui_log(ui, "[UI] edit_cancel id=%s", desc->key);
    }
    if (setting >= 0 && setting < HOST_UI_SET_COUNT)
        ui->selected = setting;
}

static int ui_commit_edit(HostUi *ui)
{
    if (ui->edit_setting < 0 || ui->edit_setting >= HOST_UI_SET_COUNT) {
        ui_cancel_edit(ui);
        return HOST_UI_EVENT_HANDLED;
    }
    HostUiSettingId id = (HostUiSettingId)ui->edit_setting;
    const HostUiSettingDesc *desc = host_ui_setting_desc((int)id);
    if (!desc) return HOST_UI_EVENT_HANDLED;
    char tmp[sizeof ui->edit_buf];
    snprintf(tmp, sizeof tmp, "%s", ui->edit_buf);
    ui->field.note = HW_FIELD_NOTE_NONE;        /* show the validation result */
    char *s = tmp;
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
    if (id == HOST_UI_SET_ENHANCE && !*s) snprintf(tmp, sizeof tmp, "none");
    else memmove(tmp, s, n + 1);
    HostUiSettingState cand = ui->s[id];
    memset(cand.text, 0, sizeof cand.text);
    snprintf(cand.text, sizeof cand.text, "%s", tmp);
    int changed = 0;
    if (ui_commit_state(ui, id, &cand, &changed) != 0) {
        /* Stay in edit mode so the user can fix the value. */
        return HOST_UI_EVENT_HANDLED;
    }
    ui->mode = HOST_UI_MODE_LIST;
    ui->edit_setting = -1;
    ui->edit_buf[0] = '\0';
    ui->edit_len = 0;
    return (changed ? HOST_UI_EVENT_CHANGED : 0) | HOST_UI_EVENT_HANDLED;
}

static void ui_open_confirm(HostUi *ui)
{
    ui->mode = HOST_UI_MODE_CONFIRM;
    ui->confirm_choice = HOST_UI_CONFIRM_CANCEL;
    ui->hover_button = -1;
    ui_clear_status(ui);
    ui_log(ui, "[UI] restart_confirm");
}

static int ui_confirm_restart(HostUi *ui)
{
    ui->restart_requested = 1;
    ui->mode = HOST_UI_MODE_LIST;
    ui_status(ui, 0, "%s",
              host_text("settings.status.restarting", "Restarting game..."));
    ui_log(ui, "[UI] restart_requested");
    return HOST_UI_EVENT_RESTART_REQUESTED | HOST_UI_EVENT_HANDLED;
}

static int ui_cancel_confirm(HostUi *ui)
{
    ui->mode = HOST_UI_MODE_LIST;
    ui->confirm_choice = HOST_UI_CONFIRM_CANCEL;
    ui_status(ui, 0, "%s",
              host_text("settings.status.restart_cancelled", "Restart cancelled"));
    ui_log(ui, "[UI] restart_cancelled");
    return HOST_UI_EVENT_HANDLED;
}

static int ui_close_overlay(HostUi *ui)
{
    return host_pages_close(&ui->pages, HOST_UI_PAGE_SETTINGS);
}

static int ui_activate_selected(HostUi *ui)
{
    if (ui->selected == HOST_UI_ROW_RESTART) {
        ui_open_confirm(ui);
        return HOST_UI_EVENT_HANDLED;
    }
    if (ui->selected == HOST_UI_ROW_CLOSE)
        return ui_close_overlay(ui);
    if (ui->selected < 0 || ui->selected >= HOST_UI_SET_COUNT)
        return HOST_UI_EVENT_HANDLED;
    HostUiSettingId id = (HostUiSettingId)ui->selected;
    const HostUiSettingDesc *desc = host_ui_setting_desc((int)id);
    if (!desc) return HOST_UI_EVENT_HANDLED;
    if (host_ui_setting_locked(ui, id)) {
        ui_locked_message(ui, id);
        return HOST_UI_EVENT_HANDLED;
    }
    if (desc->type == HOST_UI_TYPE_TEXT) {
        ui_start_edit(ui, ui->selected);
        return HOST_UI_EVENT_HANDLED;
    }
    return ui_adjust_selected(ui, 1);
}

static void ui_page_open(void *user)
{
    HostUi *ui = (HostUi *)user;
    ui->mode = HOST_UI_MODE_LIST;
    ui->selected = 0;
    ui->hover_row = -1;
    ui->list.scroll.offset = 0;
    ui->list.scroll.dragging = 0;
    ui->confirm_choice = HOST_UI_CONFIRM_CANCEL;
    ui->edit_setting = -1;
    ui_clear_status(ui);
    ui_log(ui, "[UI] open");
}

static void ui_page_close(void *user)
{
    HostUi *ui = (HostUi *)user;
    ui->mode = HOST_UI_MODE_LIST;
    ui->edit_setting = -1;
    ui->edit_buf[0] = '\0';
    ui->edit_len = 0;
    ui_log(ui, "[UI] close");
}

/* ---- layout (logical px) ------------------------------------------------ */

struct UiListLayout {
    HwRect panel;
    HwRect title;
    HwRect footer;
    HwFont font;                /* title and footer */
};

/* Small canvases (320x200-class) use tighter margins and the 8 px font. */
static int ui_compact(HwView v) { return v.w < 380 || v.h < 240; }

/* Lays the rows out in *list, keeping its scroll position. */
static void ui_layout_list(HwView v, HwList *list, struct UiListLayout *lo)
{
    enum { ROW_H = 18, ROW_H_MIN = 10, TOP = 22, FOOT = 20, PAD = 8 };
    int compact = ui_compact(v);
    int margin = compact ? 4 : 10;
    memset(lo, 0, sizeof *lo);
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    int pw = v.w - 2 * margin;
    if (pw > 560) pw = 560;
    if (pw < 80) pw = 80;
    int max_h = v.h - 2 * margin;
    if (max_h < 60) max_h = 60;
    int row_h = (max_h - TOP - FOOT - PAD) / HOST_UI_ROW_COUNT;
    if (row_h > ROW_H) row_h = ROW_H;
    if (row_h < ROW_H_MIN) row_h = ROW_H_MIN;   /* the list scrolls instead */
    int rows_h = HOST_UI_ROW_COUNT * row_h;
    if (rows_h > max_h - TOP - FOOT - PAD) rows_h = max_h - TOP - FOOT - PAD;
    int ph = TOP + FOOT + PAD + rows_h;
    HwRect p = { (v.w - pw) / 2, (v.h - ph) / 2, pw, ph };
    lo->panel = p;
    HwRect title = { p.x + 8, p.y + (compact ? 7 : 4), p.w - 16, (int)lo->font };
    lo->title = title;
    HwRect rows = { p.x + 8, p.y + TOP, p.w - 16, rows_h };
    hw_list_layout(list, rows, HOST_UI_ROW_COUNT, row_h);
    HwRect foot = { p.x + 8, p.y + p.h - (compact ? 14 : 18), p.w - 16,
                    (int)lo->font };
    lo->footer = foot;
}

struct UiModalLayout {
    HwRect panel;
    HwRect title;
    HwRect line1, line2, hint;
    HwRect input;
    HwRect buttons[2];
    HwFont font;
};

static void ui_layout_modal(HwView v, int mode, struct UiModalLayout *ml)
{
    int confirm = mode == HOST_UI_MODE_CONFIRM;
    int compact = ui_compact(v);
    int margin = compact ? 4 : 10;
    memset(ml, 0, sizeof *ml);
    ml->font = compact ? HW_FONT_8 : HW_FONT_14;
    int pw = v.w - 2 * margin;
    int max_w = confirm ? 420 : 520;
    if (pw > max_w) pw = max_w;
    if (pw < 100) pw = 100;
    int ph = confirm ? 146 : 132;
    if (ph > v.h - 2 * margin) ph = v.h - 2 * margin;
    if (ph < 60) ph = 60;
    HwRect p = { (v.w - pw) / 2, (v.h - ph) / 2, pw, ph };
    ml->panel = p;
    HwRect title = { p.x + 10, p.y + 9, p.w - 20, (int)ml->font };
    ml->title = title;
    int bw = (pw - 36) / 2;
    if (bw > 120) bw = 120;
    if (bw < 32) bw = 32;
    int bh = 18;
    int by = p.y + p.h - bh - 10;
    HwRect left = { p.x + 12, by, bw, bh };
    HwRect right = { p.x + p.w - 12 - bw, by, bw, bh };
    ml->buttons[0] = left;
    ml->buttons[1] = right;
    int hint_y;
    if (confirm) {
        HwRect l1 = { p.x + 12, p.y + 32, p.w - 24, (int)ml->font };
        ml->line1 = l1;
        l1.y += 16;
        ml->line2 = l1;
        hint_y = p.y + 68;
    } else {
        HwRect in = { p.x + 10, p.y + 30, p.w - 20, 20 };
        ml->input = in;
        hint_y = p.y + 54;
    }
    HwRect hint = { p.x + 12, hint_y, p.w - 24, by - 2 - hint_y };
    if (hint.h < 0) hint.h = 0;
    ml->hint = hint;
}

static void ui_to_client(HwView v, HwRect *r)
{
    r->x *= v.scale;
    r->y *= v.scale;
    r->w *= v.scale;
    r->h *= v.scale;
}

int host_ui_row_rect(const HostUi *ui, int row, HostUiRect *out)
{
    if (!ui || !ui->initialized) return 0;
    HwView v = host_pages_view(&ui->pages);
    HwList list = ui->list;
    struct UiListLayout lo;
    HwRect r;
    ui_layout_list(v, &list, &lo);
    if (!hw_list_row(&list, row, &r)) return 0;
    r = hw_rect_intersect(r, list.rect);
    ui_to_client(v, &r);
    if (out) *out = r;
    return 1;
}

static int ui_modal_button(const HostUi *ui, int mode, int which,
                           HostUiRect *out)
{
    if (!ui || !ui->initialized || !out || which < 0 || which > 1) return 0;
    HwView v = host_pages_view(&ui->pages);
    struct UiModalLayout ml;
    ui_layout_modal(v, mode, &ml);
    *out = ml.buttons[which];
    ui_to_client(v, out);
    return 1;
}

int host_ui_confirm_button_rect(const HostUi *ui, int which, HostUiRect *out)
{
    return ui_modal_button(ui, HOST_UI_MODE_CONFIRM, which, out);
}

int host_ui_edit_button_rect(const HostUi *ui, int which, HostUiRect *out)
{
    return ui_modal_button(ui, HOST_UI_MODE_EDIT, which, out);
}

/* ---- settings page: input ----------------------------------------------- */

static int ui_page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    HostUi *ui = (HostUi *)user;
    if (ui->mode == HOST_UI_MODE_EDIT) {
        switch (key) {
            case HOST_UI_KEY_ESCAPE:
            case HOST_UI_KEY_F9:
                ui_cancel_edit(ui);
                return HOST_UI_EVENT_HANDLED;
            case HOST_UI_KEY_ENTER:
                return ui_commit_edit(ui);
            default:
                hw_field_key(&ui->field, key, mods, host_clipboard());
                ui->edit_len = ui->field.len;
                return HOST_UI_EVENT_HANDLED;
        }
    }
    if (ui->mode == HOST_UI_MODE_CONFIRM) {
        switch (key) {
            case HOST_UI_KEY_LEFT:
            case HOST_UI_KEY_RIGHT:
            case HOST_UI_KEY_TAB:
            case HOST_UI_KEY_BACKTAB:
                ui->confirm_choice = ui->confirm_choice == HOST_UI_CONFIRM_RESTART ?
                    HOST_UI_CONFIRM_CANCEL : HOST_UI_CONFIRM_RESTART;
                return HOST_UI_EVENT_HANDLED;
            case HOST_UI_KEY_ENTER:
            case HOST_UI_KEY_SPACE:
                if (ui->confirm_choice == HOST_UI_CONFIRM_RESTART)
                    return ui_confirm_restart(ui);
                return ui_cancel_confirm(ui);
            case HOST_UI_KEY_ESCAPE:
            case HOST_UI_KEY_F9:
                return ui_cancel_confirm(ui);
            default:
                return HOST_UI_EVENT_HANDLED;
        }
    }
    struct UiListLayout lo;
    ui_layout_list(view, &ui->list, &lo);
    if (hw_list_key(&ui->list, &ui->selected, key))
        return HOST_UI_EVENT_HANDLED;
    switch (key) {
        case HOST_UI_KEY_F9:
        case HOST_UI_KEY_ESCAPE:
            return ui_close_overlay(ui);
        case HOST_UI_KEY_LEFT:
            return ui_adjust_selected(ui, -1);
        case HOST_UI_KEY_RIGHT:
            return ui_adjust_selected(ui, 1);
        case HOST_UI_KEY_ENTER:
        case HOST_UI_KEY_SPACE:
            return ui_activate_selected(ui);
        default:
            return HOST_UI_EVENT_HANDLED;
    }
}

static int ui_page_char(void *user, uint32_t cp)
{
    HostUi *ui = (HostUi *)user;
    if (ui->mode == HOST_UI_MODE_EDIT) {
        hw_field_char(&ui->field, cp);
        ui->edit_len = ui->field.len;
    }
    return HOST_UI_EVENT_HANDLED;
}

static int ui_modal_mouse(HostUi *ui, const HwMouse *m, HwView view)
{
    struct UiModalLayout ml;
    HwItem store[2];
    HwItems items;
    ui_layout_modal(view, ui->mode, &ml);
    if (ui->mode == HOST_UI_MODE_EDIT && hw_field_mouse(&ui->field, ml.input, m)) {
        ui->hover_button = -1;
        return HOST_UI_EVENT_HANDLED;
    }
    hw_items_init(&items, store, 2);
    hw_items_add(&items, 0, ml.buttons[0], 0);
    hw_items_add(&items, 1, ml.buttons[1], 0);
    int hit = hw_items_hit(&items, m->x, m->y);
    ui->hover_button = hit;
    if (m->type != HW_MOUSE_DOWN || m->button != 0 || hit < 0)
        return HOST_UI_EVENT_HANDLED;
    if (ui->mode == HOST_UI_MODE_EDIT) {
        if (hit == HOST_UI_EDIT_OK) return ui_commit_edit(ui);
        ui_cancel_edit(ui);
        return HOST_UI_EVENT_HANDLED;
    }
    if (hit == HOST_UI_CONFIRM_RESTART) {
        ui->confirm_choice = HOST_UI_CONFIRM_RESTART;
        return ui_confirm_restart(ui);
    }
    return ui_cancel_confirm(ui);
}

static int ui_page_mouse(void *user, const HwMouse *m, HwView view)
{
    HostUi *ui = (HostUi *)user;
    if (ui->mode != HOST_UI_MODE_LIST) return ui_modal_mouse(ui, m, view);
    struct UiListLayout lo;
    ui_layout_list(view, &ui->list, &lo);
    int scrolled = hw_list_mouse(&ui->list, m);
    int row = hw_list_hit(&ui->list, m->x, m->y);
    ui->hover_row = row;
    if (scrolled || m->type != HW_MOUSE_DOWN || m->button != 0 || row < 0)
        return HOST_UI_EVENT_HANDLED;
    ui->selected = row;
    if (row == HOST_UI_ROW_RESTART) {
        ui_open_confirm(ui);
        return HOST_UI_EVENT_HANDLED;
    }
    if (row == HOST_UI_ROW_CLOSE) return ui_close_overlay(ui);
    const HostUiSettingDesc *desc = host_ui_setting_desc(row);
    if (!desc) return HOST_UI_EVENT_HANDLED;
    if (host_ui_setting_locked(ui, (HostUiSettingId)row)) {
        ui_locked_message(ui, (HostUiSettingId)row);
        return HOST_UI_EVENT_HANDLED;
    }
    if (desc->type == HOST_UI_TYPE_TEXT) {
        ui_start_edit(ui, row);
        return HOST_UI_EVENT_HANDLED;
    }
    /* The left third steps back, the rest forward; booleans just toggle. */
    HwRect r;
    hw_list_row(&ui->list, row, &r);
    int back = desc->type != HOST_UI_TYPE_BOOL && m->x - r.x < r.w / 3;
    return ui_adjust_selected(ui, back ? -1 : 1);
}

/* ---- settings page: rendering ------------------------------------------- */

static void ui_build_label(const HostUi *ui, int row, char *out, size_t outsz)
{
    out[0] = '\0';
    if (row == HOST_UI_ROW_RESTART) {
        snprintf(out, outsz, "%s",
                 host_text("settings.restart", "Restart game..."));
        return;
    }
    if (row == HOST_UI_ROW_CLOSE) {
        snprintf(out, outsz, "%s",
                 host_text("settings.close", "Close overlay"));
        return;
    }
    const HostUiSettingDesc *desc = host_ui_setting_desc(row);
    if (!desc) return;
    const char *tag = "";
    if (ui->s[row].source == HOST_UI_SRC_CLI)
        tag = host_text("settings.tag.cli", " [CLI]");
    else if (ui->s[row].source == HOST_UI_SRC_ENV)
        tag = host_text("settings.tag.env", " [ENV]");
    else if (ui->s[row].pending_restart)
        tag = host_text("settings.tag.restart", " [restart]");
    snprintf(out, outsz, "%s%s", ui_label(desc), tag);
}

static void ui_render_list(HostUi *ui, HwCtx *c)
{
    struct UiListLayout lo;
    ui_layout_list(c->view, &ui->list, &lo);
    hw_panel(c, lo.panel);
    int title_cols = lo.title.w / HW_FONT_W;
    int used = hw_text(c, lo.title.x, lo.title.y, lo.font,
                       host_text("settings.title", "Lovelock Settings"),
                       title_cols, hw_color(c, HW_COL_TITLE));
    if (host_ui_restart_needed(ui)) {
        const char *msg = host_text("settings.restart_needed", "restart needed");
        int cols = hw_text_cols(msg);
        if (used + 1 + cols <= title_cols)
            hw_text(c, lo.title.x + lo.title.w - cols * HW_FONT_W, lo.title.y,
                    lo.font, msg, -1, hw_color(c, HW_COL_TEXT_WARN));
    }

    char labels[HOST_UI_ROW_COUNT][96];
    int label_cols = 8;
    for (int i = 0; i < HOST_UI_ROW_COUNT; i++) {
        ui_build_label(ui, i, labels[i], sizeof labels[i]);
        int n = hw_text_cols(labels[i]);
        if (n > label_cols) label_cols = n;
    }
    HwRect row0 = { 0, 0, 0, 0 };
    hw_list_row(&ui->list, 0, &row0);
    int total = (row0.w - 8) / HW_FONT_W;
    if (label_cols > 32) label_cols = 32;
    if (label_cols > total * 6 / 10) label_cols = total * 6 / 10;
    int value_cols = total - label_cols - 1;
    HwFont font = hw_font_for_height(ui->list.row_h - 1);

    hw_clip_push(c, ui->list.rect);
    for (int i = 0; i < HOST_UI_ROW_COUNT; i++) {
        HwRect r;
        if (!hw_list_row(&ui->list, i, &r)) continue;
        int sel = i == ui->selected;
        int locked = i < HOST_UI_SET_COUNT &&
                     host_ui_setting_locked(ui, (HostUiSettingId)i);
        hw_list_draw_row(c, r, (sel ? HW_SELECTED : 0) |
                               (i == ui->hover_row ? HW_HOVERED : 0));
        HwColor lc = HW_COL_TEXT, vc = HW_COL_TEXT_VALUE;
        if (i >= HOST_UI_SET_COUNT) {
            lc = HW_COL_TEXT_ACTION;
            vc = HW_COL_TEXT_MUTED;
        } else if (!locked && ui->s[i].pending_restart) {
            vc = HW_COL_TEXT_WARN;
        }
        if (sel) lc = HW_COL_TEXT_SELECTED;
        if (sel && vc == HW_COL_TEXT_MUTED) vc = HW_COL_TEXT_SELECTED_DISABLED;
        if (locked)
            lc = vc = sel ? HW_COL_TEXT_SELECTED_DISABLED : HW_COL_TEXT_DISABLED;
        int ty = r.y + (r.h - (int)font) / 2;
        hw_text(c, r.x + 4, ty, font, labels[i], label_cols, hw_color(c, lc));
        char val[1024];
        if (i == HOST_UI_ROW_RESTART)
            snprintf(val, sizeof val, "%s",
                     host_text("settings.restart.note",
                               "discard unsaved progress"));
        else if (i == HOST_UI_ROW_CLOSE)
            snprintf(val, sizeof val, "%s",
                     host_text("settings.close.note", "F9 / Esc"));
        else
            host_ui_setting_value_text(ui, (HostUiSettingId)i, val, sizeof val);
        int cols = hw_text_cols(val);
        if (cols > value_cols) cols = value_cols;
        if (cols > 0)
            hw_text(c, r.x + r.w - 4 - cols * HW_FONT_W, ty, font, val,
                    value_cols, hw_color(c, vc));
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &ui->list);

    const char *foot = ui->status[0] ? ui->status :
        host_text("settings.hint", "Up/Down select  Left/Right change  "
                                   "Enter activate  F9/Esc close");
    hw_text(c, lo.footer.x, lo.footer.y, lo.font, foot,
            lo.footer.w / HW_FONT_W,
            hw_color(c, !ui->status[0] ? HW_COL_TEXT_MUTED :
                     ui->status_is_error ? HW_COL_TEXT_ERROR : HW_COL_TEXT_OK));
}

static void ui_render_modal(HostUi *ui, HwCtx *c)
{
    struct UiModalLayout ml;
    int confirm = ui->mode == HOST_UI_MODE_CONFIRM;
    ui_layout_modal(c->view, ui->mode, &ml);
    hw_panel(c, ml.panel);
    const char *names[2];
    const char *hint;
    HwColor hint_col = HW_COL_TEXT_MUTED;
    char title[128];
    int cols = ml.title.w / HW_FONT_W;
    if (confirm) {
        snprintf(title, sizeof title, "%s",
                 host_text("settings.confirm.title", "Restart game?"));
        hw_text(c, ml.line1.x, ml.line1.y, ml.font,
                host_text("settings.confirm.warning",
                          "Unsaved progress will be lost."),
                ml.line1.w / HW_FONT_W, hw_color(c, HW_COL_TEXT_WARN));
        hw_text(c, ml.line2.x, ml.line2.y, ml.font,
                host_text("settings.confirm.question",
                          "Restart with saved settings?"),
                ml.line2.w / HW_FONT_W, hw_color(c, HW_COL_TEXT));
        hint = host_text("settings.confirm.hint",
                         "Left/Right choose  Enter confirm  Esc cancel");
        names[0] = host_text("settings.confirm.cancel", "Cancel");
        names[1] = host_text("settings.confirm.restart", "Restart");
    } else {
        const HostUiSettingDesc *desc = host_ui_setting_desc(ui->edit_setting);
        snprintf(title, sizeof title, host_text("settings.edit.title", "Edit %s"),
                 desc ? desc->key : "value");
        hw_field_draw(c, ml.input, &ui->field, HW_FOCUSED);
        hint = host_text("settings.edit.hint",
                         "Enter save  Esc cancel  "
                         "Ctrl+A/C/X/V select all, copy, cut, paste  (ASCII)");
        if (ui->field.note != HW_FIELD_NOTE_NONE) {
            hint = host_text_field_note(&ui->field);
            hint_col = HW_COL_TEXT_WARN;
        } else if (ui->status[0] && ui->status_is_error) {
            hint = ui->status;
            hint_col = HW_COL_TEXT_ERROR;
        }
        names[0] = host_text("settings.edit.ok", "OK");
        names[1] = host_text("settings.edit.cancel", "Cancel");
    }
    hw_text(c, ml.title.x, ml.title.y, ml.font, title, cols,
            hw_color(c, HW_COL_TITLE));
    hw_text_box(c, ml.hint, ml.font, hint, 1, hw_color(c, hint_col));
    for (int i = 0; i < 2; i++)
        hw_button(c, ml.buttons[i], names[i],
                  (confirm && i == ui->confirm_choice ? HW_FOCUSED : 0) |
                  (i == ui->hover_button ? HW_HOVERED : 0));
}

static void ui_page_render(void *user, HwCtx *c)
{
    HostUi *ui = (HostUi *)user;
    if (ui->mode == HOST_UI_MODE_LIST) ui_render_list(ui, c);
    else ui_render_modal(ui, c);
}

static const HostPageDef g_settings_page = {
    HOST_UI_PAGE_SETTINGS, HOST_PAGE_MODAL,
    ui_page_open, ui_page_close, ui_page_render,
    ui_page_key, ui_page_char, ui_page_mouse
};

/* ---- overlay entry points ----------------------------------------------- */

static void ui_capture(void *user, int on)
{
    HostUi *ui = (HostUi *)user;
    if (on && ui->host.opened) ui->host.opened(ui->host.user);
    if (!on && ui->host.closed) ui->host.closed(ui->host.user);
}

static void ui_pages_init(HostUi *ui)
{
    HostPagesHost host = { ui, ui_capture };
    host_pages_init(&ui->pages, &host);
    host_pages_register(&ui->pages, &g_settings_page, ui);
}

HostPages *host_ui_pages(HostUi *ui)
{
    return ui && ui->initialized ? &ui->pages : NULL;
}

int host_ui_is_open(const HostUi *ui)
{
    return ui && ui->initialized && host_pages_modal_open(&ui->pages);
}

int host_ui_key_event(HostUi *ui, HostUiKey key)
{
    return host_ui_key_event_mods(ui, key, 0);
}

int host_ui_key_event_mods(HostUi *ui, HostUiKey key, unsigned mods)
{
    if (!ui || !ui->initialized) return HOST_UI_EVENT_IGNORED;
    if (key == HOST_UI_KEY_F9 && !host_pages_modal_open(&ui->pages))
        return host_pages_open(&ui->pages, HOST_UI_PAGE_SETTINGS);
    return host_pages_key(&ui->pages, key, mods);
}

int host_ui_char_event(HostUi *ui, uint32_t cp)
{
    if (!ui || !ui->initialized) return HOST_UI_EVENT_IGNORED;
    return host_pages_char(&ui->pages, cp);
}

int host_ui_mouse_move(HostUi *ui, int x, int y)
{
    if (!ui || !ui->initialized) return HOST_UI_EVENT_IGNORED;
    return host_pages_mouse(&ui->pages, HW_MOUSE_MOVE, x, y, 0, 0);
}

int host_ui_mouse_button(HostUi *ui, int x, int y, int button, int down)
{
    if (!ui || !ui->initialized) return HOST_UI_EVENT_IGNORED;
    return host_pages_mouse(&ui->pages, down ? HW_MOUSE_DOWN : HW_MOUSE_UP,
                            x, y, button, 0);
}

int host_ui_mouse_wheel(HostUi *ui, int x, int y, int notches)
{
    if (!ui || !ui->initialized) return HOST_UI_EVENT_IGNORED;
    return host_pages_mouse(&ui->pages, HW_MOUSE_WHEEL, x, y, 0, notches);
}

void host_ui_set_client_size(HostUi *ui, int w, int h)
{
    if (ui && ui->initialized) host_pages_set_client(&ui->pages, w, h);
}

int host_ui_render_rgb(HostUi *ui, uint8_t *rgb, int w, int h)
{
    if (!ui || !ui->initialized || !rgb || w <= 0 || h <= 0) return 0;
    host_ui_set_client_size(ui, w, h);
    HwSurface s = { NULL, 0, 0, 0 };
    int drawn = host_pages_render(&ui->pages, &s);
    if (drawn) hw_surface_composite_rgb24(&s, rgb);
    hw_surface_free(&s);
    return drawn;
}

/* ---- headless test backend ---------------------------------------------- */

void host_ui_headless_init(HostUiHeadless *hb, HostUi *ui,
                           uint8_t *rgb, int w, int h)
{
    if (!hb) return;
    hb->ui = ui;
    hb->rgb = rgb;
    hb->w = w;
    hb->h = h;
    host_ui_set_client_size(ui, w, h);
}

int host_ui_headless_frame(HostUiHeadless *hb, const uint8_t *game_rgb)
{
    if (!hb || !hb->ui || !hb->rgb || hb->w <= 0 || hb->h <= 0) return 0;
    if (game_rgb && game_rgb != hb->rgb)
        memcpy(hb->rgb, game_rgb, (size_t)hb->w * (size_t)hb->h * 3);
    return host_ui_render_rgb(hb->ui, hb->rgb, hb->w, hb->h);
}

int host_ui_headless_key(HostUiHeadless *hb, HostUiKey key)
{
    return hb && hb->ui ? host_ui_key_event(hb->ui, key) : HOST_UI_EVENT_IGNORED;
}

int host_ui_headless_char(HostUiHeadless *hb, uint32_t cp)
{
    return hb && hb->ui ? host_ui_char_event(hb->ui, cp) : HOST_UI_EVENT_IGNORED;
}

int host_ui_headless_mouse(HostUiHeadless *hb, int x, int y, int button, int down)
{
    return hb && hb->ui ?
        host_ui_mouse_button(hb->ui, x, y, button, down) :
        HOST_UI_EVENT_IGNORED;
}
