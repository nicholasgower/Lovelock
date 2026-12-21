/*
 * host_ui.c - host-owned settings overlay, prefs writer and headless test
 * backend (issue #4).  See host_ui.h and docs/OVERLAY.md.
 */
#include "host_ui.h"
#include "bios_font.h"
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
        "Opt-in enhancement list (guest-trace, mute-focus); hooks set at boot"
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

/* ---- initialization / value accessors ---------------------------------- */

void host_ui_init(HostUi *ui, const HostUiHost *host)
{
    if (!ui) return;
    memset(ui, 0, sizeof *ui);
    if (host) ui->host = *host;
    ui->mode = HOST_UI_MODE_LIST;
    ui->edit_setting = -1;
    ui->confirm_choice = HOST_UI_CONFIRM_CANCEL;
    ui->frame_w = 640;
    ui->frame_h = 350;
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

int host_ui_is_open(const HostUi *ui)
{
    return ui && ui->initialized && ui->open ? 1 : 0;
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
        ui_status(ui, 1, "%s is fixed by %s this session",
                  desc->label, ui->s[id].source == HOST_UI_SRC_CLI ? "CLI" : "env");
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
        ui_status(ui, 1, "%s: %s", desc->label, err);
        ui_log(ui, "[UI] error id=%s value=%s: %s", desc->key, persist, err);
        return -1;
    }
    if (!ui->host.prefs_path || !*ui->host.prefs_path) {
        ui_status(ui, 1, "%s: no host prefs file configured", desc->label);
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
        ui_status(ui, 1, "%s: %s", desc->label, err);
        ui_log(ui, "[UI] error id=%s value=%s: %s", desc->key, persist, err);
        return -1;
    }
    if (!desc->restart_required && ui->host.apply) {
        char aerr[256];
        aerr[0] = '\0';
        if (ui->host.apply(ui->host.user, id, persist, aerr, sizeof aerr) != 0) {
            if (!aerr[0]) snprintf(aerr, sizeof aerr, "apply failed");
            ui_status(ui, 1, "%s: %s", desc->label, aerr);
            ui_log(ui, "[UI] error id=%s apply failed: %s", desc->key, aerr);
            return -1;
        }
    }
    ui->s[id] = *cand;
    ui->s[id].source = clear_optional ? HOST_UI_SRC_DEFAULT : HOST_UI_SRC_PREFS;
    ui->s[id].pending_restart = desc->restart_required ? 1 : 0;
    if (changed) *changed = 1;
    if (clear_optional) {
        ui_status(ui, 0, "Cleared %s (restart required)", desc->key);
        ui_log(ui, "[UI] cleared %s source=prefs mode=restart-required",
               desc->key);
        ui_log(ui, "[UI] pending_restart id=%s value=", desc->key);
    } else if (desc->restart_required) {
        ui_status(ui, 0, "Saved %s = %s (restart required)", desc->key, persist);
        ui_log(ui, "[UI] set %s=%s source=prefs mode=restart-required",
               desc->key, persist);
        ui_log(ui, "[UI] pending_restart id=%s value=%s", desc->key, persist);
    } else {
        ui_status(ui, 0, "Saved %s = %s (applied)", desc->key, persist);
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
    ui->edit_len = strlen(ui->edit_buf);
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
        ui_status(ui, 0, "Edit cancelled");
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
    char *s = tmp;
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
    if (id == HOST_UI_SET_ENHANCE && !*s) snprintf(tmp, sizeof tmp, "none");
    else snprintf(tmp, sizeof tmp, "%s", s);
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
    ui_clear_status(ui);
    ui_log(ui, "[UI] restart_confirm");
}

static int ui_confirm_restart(HostUi *ui)
{
    ui->restart_requested = 1;
    ui->mode = HOST_UI_MODE_LIST;
    ui_status(ui, 0, "Restarting game...");
    ui_log(ui, "[UI] restart_requested");
    return HOST_UI_EVENT_RESTART_REQUESTED | HOST_UI_EVENT_HANDLED;
}

static int ui_cancel_confirm(HostUi *ui)
{
    ui->mode = HOST_UI_MODE_LIST;
    ui->confirm_choice = HOST_UI_CONFIRM_CANCEL;
    ui_status(ui, 0, "Restart cancelled");
    ui_log(ui, "[UI] restart_cancelled");
    return HOST_UI_EVENT_HANDLED;
}

static int ui_open_overlay(HostUi *ui);
static int ui_close_overlay(HostUi *ui);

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

static int ui_open_overlay(HostUi *ui)
{
    if (!ui || !ui->initialized || ui->open) return HOST_UI_EVENT_HANDLED;
    ui->open = 1;
    ui->mode = HOST_UI_MODE_LIST;
    ui->selected = 0;
    ui->confirm_choice = HOST_UI_CONFIRM_CANCEL;
    ui->edit_setting = -1;
    ui_clear_status(ui);
    if (ui->host.opened) ui->host.opened(ui->host.user);
    ui_log(ui, "[UI] open");
    return HOST_UI_EVENT_OPENED | HOST_UI_EVENT_HANDLED;
}

static int ui_close_overlay(HostUi *ui)
{
    if (!ui || !ui->initialized || !ui->open) return HOST_UI_EVENT_HANDLED;
    ui->open = 0;
    ui->mode = HOST_UI_MODE_LIST;
    ui->edit_setting = -1;
    ui->edit_buf[0] = '\0';
    ui->edit_len = 0;
    if (ui->host.closed) ui->host.closed(ui->host.user);
    ui_log(ui, "[UI] close");
    return HOST_UI_EVENT_CLOSED | HOST_UI_EVENT_HANDLED;
}

/* ---- input handling ----------------------------------------------------- */

int host_ui_key_event(HostUi *ui, HostUiKey key)
{
    if (!ui || !ui->initialized) return HOST_UI_EVENT_IGNORED;
    if (!ui->open) {
        if (key == HOST_UI_KEY_F9) return ui_open_overlay(ui);
        return HOST_UI_EVENT_IGNORED;
    }
    if (ui->mode == HOST_UI_MODE_EDIT) {
        switch (key) {
            case HOST_UI_KEY_ESCAPE:
            case HOST_UI_KEY_F9:
                ui_cancel_edit(ui);
                return HOST_UI_EVENT_HANDLED;
            case HOST_UI_KEY_ENTER:
                return ui_commit_edit(ui);
            case HOST_UI_KEY_BACKSPACE:
                if (ui->edit_len > 0) {
                    ui->edit_buf[--ui->edit_len] = '\0';
                }
                return HOST_UI_EVENT_HANDLED;
            default:
                return HOST_UI_EVENT_HANDLED;
        }
    }
    if (ui->mode == HOST_UI_MODE_CONFIRM) {
        switch (key) {
            case HOST_UI_KEY_LEFT:
            case HOST_UI_KEY_RIGHT:
            case HOST_UI_KEY_TAB:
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
    switch (key) {
        case HOST_UI_KEY_F9:
        case HOST_UI_KEY_ESCAPE:
            return ui_close_overlay(ui);
        case HOST_UI_KEY_UP:
            ui->selected = (ui->selected - 1 + HOST_UI_ROW_COUNT) % HOST_UI_ROW_COUNT;
            return HOST_UI_EVENT_HANDLED;
        case HOST_UI_KEY_DOWN:
            ui->selected = (ui->selected + 1) % HOST_UI_ROW_COUNT;
            return HOST_UI_EVENT_HANDLED;
        case HOST_UI_KEY_HOME:
            ui->selected = 0;
            return HOST_UI_EVENT_HANDLED;
        case HOST_UI_KEY_END:
            ui->selected = HOST_UI_ROW_COUNT - 1;
            return HOST_UI_EVENT_HANDLED;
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

int host_ui_char_event(HostUi *ui, uint32_t cp)
{
    if (!ui || !ui->initialized) return HOST_UI_EVENT_IGNORED;
    if (!ui->open) return HOST_UI_EVENT_IGNORED;
    if (ui->mode == HOST_UI_MODE_EDIT) {
        if (cp >= 0x20 && cp <= 0x7E &&
            ui->edit_len + 1 < sizeof ui->edit_buf) {
            ui->edit_buf[ui->edit_len++] = (char)cp;
            ui->edit_buf[ui->edit_len] = '\0';
        }
    }
    return HOST_UI_EVENT_HANDLED;
}

/* ---- layout ------------------------------------------------------------- */

struct UiListLayout {
    HostUiRect panel;
    HostUiRect title;
    HostUiRect footer;
    HostUiRect rows[HOST_UI_ROW_COUNT];
    int row_h;
};

static void ui_compute_list_layout(int w, int h, struct UiListLayout *lo)
{
    if (w <= 0) w = 640;
    if (h <= 0) h = 350;
    memset(lo, 0, sizeof *lo);
    int margin = (w < 380 || h < 240) ? 4 : 10;
    int panel_w = w - 2 * margin;
    if (panel_w > 560) panel_w = 560;
    if (panel_w < 80) panel_w = 80;
    int desired_row_h = 18;
    int top_area = 22, footer_area = 20, pad = 8;
    int max_panel_h = h - 2 * margin;
    if (max_panel_h < 40) max_panel_h = 40;
    int panel_h = top_area + footer_area + HOST_UI_ROW_COUNT * desired_row_h + pad;
    if (panel_h > max_panel_h) {
        int avail_rows = max_panel_h - top_area - footer_area - pad;
        int rh = avail_rows / HOST_UI_ROW_COUNT;
        if (rh < 8) rh = 8;
        if (rh > desired_row_h) rh = desired_row_h;
        panel_h = top_area + footer_area + HOST_UI_ROW_COUNT * rh + pad;
        if (panel_h > max_panel_h) panel_h = max_panel_h;
    }
    int panel_x = (w - panel_w) / 2;
    int panel_y = (h - panel_h) / 2;
    lo->panel.x = panel_x; lo->panel.y = panel_y;
    lo->panel.w = panel_w; lo->panel.h = panel_h;
    lo->title.x = panel_x + 8; lo->title.y = panel_y + 7;
    lo->title.w = panel_w - 16; lo->title.h = 10;
    int row_y = panel_y + top_area;
    int row_h = desired_row_h;
    int avail = panel_y + panel_h - footer_area - row_y;
    if (HOST_UI_ROW_COUNT > 0) {
        row_h = avail / HOST_UI_ROW_COUNT;
        if (row_h > desired_row_h) row_h = desired_row_h;
        if (row_h < 8) row_h = 8;
        if (row_h * HOST_UI_ROW_COUNT > avail && avail > 0)
            row_h = avail / HOST_UI_ROW_COUNT;
        if (row_h < 1) row_h = 1;
    }
    lo->row_h = row_h;
    int row_x = panel_x + 8;
    int row_w = panel_w - 16;
    if (row_w < 8) row_w = 8;
    for (int i = 0; i < HOST_UI_ROW_COUNT; i++) {
        lo->rows[i].x = row_x;
        lo->rows[i].y = row_y + i * row_h;
        lo->rows[i].w = row_w;
        lo->rows[i].h = row_h > 1 ? row_h - 1 : 1;
    }
    lo->footer.x = panel_x + 8;
    lo->footer.y = panel_y + panel_h - footer_area + 2;
    lo->footer.w = panel_w - 16;
    lo->footer.h = 10;
}

struct UiModalLayout {
    HostUiRect panel;
    HostUiRect title;
    HostUiRect line1, line2, hint;
    HostUiRect input;
    HostUiRect buttons[2];
};

static void ui_compute_modal_layout(int w, int h, int kind, struct UiModalLayout *ml)
{
    /* kind: 0 confirm, 1 edit */
    if (w <= 0) w = 640;
    if (h <= 0) h = 350;
    memset(ml, 0, sizeof *ml);
    int margin = (w < 380 || h < 240) ? 4 : 10;
    int panel_w = w - 2 * margin;
    if (kind == 0) {
        if (panel_w > 420) panel_w = 420;
    } else {
        if (panel_w > 520) panel_w = 520;
    }
    if (panel_w < 100) panel_w = 100;
    int panel_h = kind == 0 ? 146 : 132;
    if (panel_h > h - 2 * margin) panel_h = h - 2 * margin;
    if (panel_h < 60) panel_h = 60;
    int px = (w - panel_w) / 2;
    int py = (h - panel_h) / 2;
    ml->panel.x = px; ml->panel.y = py;
    ml->panel.w = panel_w; ml->panel.h = panel_h;
    ml->title.x = px + 10; ml->title.y = py + 9;
    ml->title.w = panel_w - 20; ml->title.h = 10;
    int bw = (panel_w - 36) / 2;
    if (bw > 120) bw = 120;
    if (bw < 32) bw = 32;
    int bh = 18;
    if (bh > panel_h - 8) bh = panel_h - 8;
    if (bh < 8) bh = 8;
    int by = py + panel_h - bh - 10;
    ml->buttons[0].x = px + 12; ml->buttons[0].y = by;
    ml->buttons[0].w = bw; ml->buttons[0].h = bh;
    ml->buttons[1].x = px + panel_w - 12 - bw; ml->buttons[1].y = by;
    ml->buttons[1].w = bw; ml->buttons[1].h = bh;
    if (kind == 0) {
        ml->line1.x = px + 12; ml->line1.y = py + 32;
        ml->line1.w = panel_w - 24; ml->line1.h = 10;
        ml->line2.x = px + 12; ml->line2.y = py + 48;
        ml->line2.w = panel_w - 24; ml->line2.h = 10;
        ml->hint.x = px + 12; ml->hint.y = py + 68;
        ml->hint.w = panel_w - 24; ml->hint.h = 10;
    } else {
        ml->input.x = px + 10; ml->input.y = py + 30;
        ml->input.w = panel_w - 20; ml->input.h = 20;
        ml->hint.x = px + 12; ml->hint.y = py + 56;
        ml->hint.w = panel_w - 24; ml->hint.h = 10;
    }
}

int host_ui_row_rect(const HostUi *ui, int row, HostUiRect *out)
{
    if (!ui || !ui->initialized || row < 0 || row >= HOST_UI_ROW_COUNT) return 0;
    struct UiListLayout lo;
    ui_compute_list_layout(ui->frame_w, ui->frame_h, &lo);
    if (out) *out = lo.rows[row];
    return 1;
}

static int ui_modal_rect(const HostUi *ui, int kind, int which, HostUiRect *out)
{
    if (!ui || !ui->initialized) return 0;
    struct UiModalLayout ml;
    ui_compute_modal_layout(ui->frame_w, ui->frame_h, kind, &ml);
    if (which == 0) *out = ml.buttons[0];
    else if (which == 1) *out = ml.buttons[1];
    else return 0;
    return 1;
}

int host_ui_confirm_button_rect(const HostUi *ui, int which, HostUiRect *out)
{
    if (!out || (which != HOST_UI_CONFIRM_CANCEL &&
                 which != HOST_UI_CONFIRM_RESTART)) return 0;
    return ui_modal_rect(ui, 0, which, out);
}

int host_ui_edit_button_rect(const HostUi *ui, int which, HostUiRect *out)
{
    if (!out || (which != HOST_UI_EDIT_OK && which != HOST_UI_EDIT_CANCEL)) return 0;
    return ui_modal_rect(ui, 1, which, out);
}

static int ui_rect_contains(const HostUiRect *r, int x, int y)
{
    return r && x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h;
}

void host_ui_set_frame_size(HostUi *ui, int w, int h)
{
    if (!ui || w <= 0 || h <= 0) return;
    ui->frame_w = w;
    ui->frame_h = h;
}

int host_ui_mouse_move(HostUi *ui, int x, int y)
{
    if (!ui || !ui->initialized) return HOST_UI_EVENT_IGNORED;
    if (!ui->open) return HOST_UI_EVENT_IGNORED;
    ui->mouse_x = x;
    ui->mouse_y = y;
    int hover = -1;
    struct UiListLayout lo;
    ui_compute_list_layout(ui->frame_w, ui->frame_h, &lo);
    for (int i = 0; i < HOST_UI_ROW_COUNT; i++)
        if (ui_rect_contains(&lo.rows[i], x, y)) { hover = i; break; }
    ui->hover_row = hover;
    return HOST_UI_EVENT_HANDLED;
}

int host_ui_mouse_button(HostUi *ui, int x, int y, int button, int down)
{
    if (!ui || !ui->initialized) return HOST_UI_EVENT_IGNORED;
    if (!ui->open) return HOST_UI_EVENT_IGNORED;
    ui->mouse_x = x;
    ui->mouse_y = y;
    if (button != 0 || !down) return HOST_UI_EVENT_HANDLED;
    if (ui->mode == HOST_UI_MODE_EDIT) {
        HostUiRect r;
        if (host_ui_edit_button_rect(ui, HOST_UI_EDIT_OK, &r) &&
            ui_rect_contains(&r, x, y))
            return ui_commit_edit(ui);
        if (host_ui_edit_button_rect(ui, HOST_UI_EDIT_CANCEL, &r) &&
            ui_rect_contains(&r, x, y)) {
            ui_cancel_edit(ui);
            return HOST_UI_EVENT_HANDLED;
        }
        return HOST_UI_EVENT_HANDLED;
    }
    if (ui->mode == HOST_UI_MODE_CONFIRM) {
        HostUiRect r;
        if (host_ui_confirm_button_rect(ui, HOST_UI_CONFIRM_RESTART, &r) &&
            ui_rect_contains(&r, x, y)) {
            ui->confirm_choice = HOST_UI_CONFIRM_RESTART;
            return ui_confirm_restart(ui);
        }
        if (host_ui_confirm_button_rect(ui, HOST_UI_CONFIRM_CANCEL, &r) &&
            ui_rect_contains(&r, x, y))
            return ui_cancel_confirm(ui);
        return HOST_UI_EVENT_HANDLED;
    }
    struct UiListLayout lo;
    ui_compute_list_layout(ui->frame_w, ui->frame_h, &lo);
    int row = -1;
    for (int i = 0; i < HOST_UI_ROW_COUNT; i++)
        if (ui_rect_contains(&lo.rows[i], x, y)) { row = i; break; }
    if (row < 0) {
        /* Clicking the title/footer area keeps the overlay open. */
        if (ui_rect_contains(&lo.panel, x, y)) return HOST_UI_EVENT_HANDLED;
        return HOST_UI_EVENT_HANDLED;
    }
    ui->selected = row;
    if (row == HOST_UI_ROW_RESTART) {
        ui_open_confirm(ui);
        return HOST_UI_EVENT_HANDLED;
    }
    if (row == HOST_UI_ROW_CLOSE)
        return ui_close_overlay(ui);
    HostUiSettingId id = (HostUiSettingId)row;
    const HostUiSettingDesc *desc = host_ui_setting_desc(row);
    if (!desc) return HOST_UI_EVENT_HANDLED;
    if (host_ui_setting_locked(ui, id)) {
        ui_locked_message(ui, id);
        return HOST_UI_EVENT_HANDLED;
    }
    if (desc->type == HOST_UI_TYPE_TEXT) {
        ui_start_edit(ui, row);
        return HOST_UI_EVENT_HANDLED;
    }
    const HostUiRect *rr = &lo.rows[row];
    int third = rr->w / 3;
    int rel = x - rr->x;
    int delta = 1;
    if (rel < third) delta = -1;
    else if (rel >= 2 * third && desc->type != HOST_UI_TYPE_BOOL) delta = 1;
    if (desc->type == HOST_UI_TYPE_BOOL)
        return ui_adjust_selected(ui, 1);
    return ui_adjust_selected(ui, delta);
}

/* ---- rendering ---------------------------------------------------------- */

static void ui_blend_px(uint8_t *rgb, int w, int h, int x, int y,
                        uint8_t r, uint8_t g, uint8_t b, int a)
{
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    size_t i = ((size_t)y * (size_t)w + (size_t)x) * 3;
    if (a >= 255) {
        rgb[i] = r; rgb[i + 1] = g; rgb[i + 2] = b;
        return;
    }
    if (a <= 0) return;
    int ia = 255 - a;
    rgb[i]     = (uint8_t)((r * a + rgb[i] * ia) / 255);
    rgb[i + 1] = (uint8_t)((g * a + rgb[i + 1] * ia) / 255);
    rgb[i + 2] = (uint8_t)((b * a + rgb[i + 2] * ia) / 255);
}

static void ui_fill_rect(uint8_t *rgb, int w, int h, int x, int y, int rw, int rh,
                         uint8_t r, uint8_t g, uint8_t b, int a)
{
    if (rw <= 0 || rh <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + rw; if (x1 > w) x1 = w;
    int y1 = y + rh; if (y1 > h) y1 = h;
    for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++)
            ui_blend_px(rgb, w, h, xx, yy, r, g, b, a);
}

static void ui_frame_rect(uint8_t *rgb, int w, int h, const HostUiRect *r,
                          uint8_t cr, uint8_t cg, uint8_t cb)
{
    ui_fill_rect(rgb, w, h, r->x, r->y, r->w, 1, cr, cg, cb, 255);
    ui_fill_rect(rgb, w, h, r->x, r->y + r->h - 1, r->w, 1, cr, cg, cb, 255);
    ui_fill_rect(rgb, w, h, r->x, r->y, 1, r->h, cr, cg, cb, 255);
    ui_fill_rect(rgb, w, h, r->x + r->w - 1, r->y, 1, r->h, cr, cg, cb, 255);
}

static void ui_draw_text(uint8_t *rgb, int w, int h, int x, int y,
                         const char *text, int max_chars,
                         uint8_t cr, uint8_t cg, uint8_t cb)
{
    if (!text) return;
    int col = 0;
    for (const unsigned char *p = (const unsigned char *)text;
         *p && (max_chars < 0 || col < max_chars); p++, col++) {
        unsigned ch = *p;
        if (ch < 0x20 || ch > 0x7E) ch = '?';
        const uint8_t *glyph = &bios_font_8x8[ch * 8];
        int gx = x + col * 8;
        if (gx + 8 <= 0 || gx >= w) continue;
        for (int row = 0; row < 8; row++) {
            uint8_t bits = glyph[row];
            if (!bits) continue;
            for (int bit = 0; bit < 8; bit++) {
                if (bits & (0x80u >> bit))
                    ui_blend_px(rgb, w, h, gx + bit, y + row,
                                cr, cg, cb, 255);
            }
        }
    }
}

static int ui_text_chars(const char *s)
{
    return s ? (int)strlen(s) : 0;
}

static void ui_build_label(const HostUi *ui, int row, char *out, size_t outsz)
{
    out[0] = '\0';
    if (row == HOST_UI_ROW_RESTART) {
        snprintf(out, outsz, "Restart game...");
        return;
    }
    if (row == HOST_UI_ROW_CLOSE) {
        snprintf(out, outsz, "Close overlay");
        return;
    }
    const HostUiSettingDesc *desc = host_ui_setting_desc(row);
    if (!desc) return;
    const char *tag = "";
    if (ui->s[row].source == HOST_UI_SRC_CLI) tag = " [CLI]";
    else if (ui->s[row].source == HOST_UI_SRC_ENV) tag = " [ENV]";
    else if (ui->s[row].pending_restart) tag = " [restart]";
    snprintf(out, outsz, "%s%s", desc->label, tag);
}

static void ui_draw_panel(uint8_t *rgb, int w, int h, const HostUiRect *panel)
{
    ui_fill_rect(rgb, w, h, panel->x, panel->y, panel->w, panel->h,
                 18, 22, 40, 244);
    ui_frame_rect(rgb, w, h, panel, 120, 150, 210);
}

static void ui_render_list(HostUi *ui, uint8_t *rgb, int w, int h)
{
    struct UiListLayout lo;
    ui_compute_list_layout(w, h, &lo);
    ui_draw_panel(rgb, w, h, &lo.panel);
    ui_draw_text(rgb, w, h, lo.title.x, lo.title.y, "Lovelock Settings", -1,
                 255, 255, 255);
    if (host_ui_restart_needed(ui)) {
        const char *msg = "restart needed";
        int len = ui_text_chars(msg);
        int tx = lo.title.x + lo.title.w - len * 8;
        if (tx > lo.title.x + 16 * 8)
            ui_draw_text(rgb, w, h, tx, lo.title.y, msg, -1, 255, 215, 90);
    }

    char labels[HOST_UI_ROW_COUNT][96];
    int max_label = 0;
    for (int i = 0; i < HOST_UI_ROW_COUNT; i++) {
        ui_build_label(ui, i, labels[i], sizeof labels[i]);
        int l = ui_text_chars(labels[i]);
        if (l > max_label) max_label = l;
    }
    int row_w = lo.rows[0].w;
    int total_cols = row_w / 8;
    int label_cols = max_label;
    if (label_cols > 32) label_cols = 32;
    int max_by_width = total_cols * 6 / 10;
    if (max_by_width < 8) max_by_width = 8;
    if (label_cols > max_by_width) label_cols = max_by_width;
    if (label_cols < 8) label_cols = 8;
    int value_cols = total_cols - label_cols - 2;
    if (value_cols < 4) value_cols = 4;
    int value_right = lo.rows[0].x + row_w - 4;
    int value_min_x = lo.rows[0].x + 4 + (label_cols + 1) * 8;

    for (int i = 0; i < HOST_UI_ROW_COUNT; i++) {
        const HostUiRect *r = &lo.rows[i];
        int sel = (i == ui->selected);
        int hover = (i == ui->hover_row && !sel);
        if (sel) {
            ui_fill_rect(rgb, w, h, r->x, r->y, r->w, r->h,
                         45, 80, 150, 240);
            ui_frame_rect(rgb, w, h, r, 150, 190, 250);
        } else if (hover) {
            ui_fill_rect(rgb, w, h, r->x, r->y, r->w, r->h,
                         32, 46, 78, 180);
        }
        int ty = r->y + (r->h - 8) / 2;
        if (ty < r->y) ty = r->y;
        uint8_t lr = 215, lg = 225, lb = 240;
        uint8_t vr = 180, vg = 225, vb = 255;
        if (i >= HOST_UI_SET_COUNT) {
            lr = 160; lg = 235; lb = 255;
            vr = 150; vg = 190; vb = 210;
        } else if (ui->s[i].source == HOST_UI_SRC_CLI ||
                   ui->s[i].source == HOST_UI_SRC_ENV) {
            lr = 145; lg = 155; lb = 175;
            vr = 145; vg = 155; vb = 175;
        } else if (ui->s[i].pending_restart) {
            vr = 255; vg = 210; vb = 90;
        }
        if (sel) {
            if (i < HOST_UI_SET_COUNT &&
                (ui->s[i].source == HOST_UI_SRC_CLI ||
                 ui->s[i].source == HOST_UI_SRC_ENV)) {
                lr = 190; lg = 200; lb = 220;
                vr = 190; vg = 200; vb = 220;
            } else {
                lr = 255; lg = 255; lb = 255;
            }
        }
        ui_draw_text(rgb, w, h, r->x + 4, ty, labels[i], label_cols, lr, lg, lb);
        char val[1024];
        if (i == HOST_UI_ROW_RESTART) {
            snprintf(val, sizeof val, "discard unsaved progress");
        } else if (i == HOST_UI_ROW_CLOSE) {
            snprintf(val, sizeof val, "F9 / Esc");
        } else {
            host_ui_setting_value_text(ui, (HostUiSettingId)i, val, sizeof val);
        }
        int vlen = ui_text_chars(val);
        if (vlen > value_cols) vlen = value_cols;
        int vx = value_right - vlen * 8;
        if (vx < value_min_x) vx = value_min_x;
        ui_draw_text(rgb, w, h, vx, ty, val, value_cols, vr, vg, vb);
    }

    if (ui->status[0]) {
        if (ui->status_is_error)
            ui_draw_text(rgb, w, h, lo.footer.x, lo.footer.y, ui->status,
                         (lo.footer.w / 8), 255, 130, 130);
        else
            ui_draw_text(rgb, w, h, lo.footer.x, lo.footer.y, ui->status,
                         (lo.footer.w / 8), 130, 230, 150);
    } else {
        const char *hint = "Up/Down select  Left/Right change  Enter activate  F9/Esc close";
        ui_draw_text(rgb, w, h, lo.footer.x, lo.footer.y, hint,
                     (lo.footer.w / 8), 155, 170, 195);
    }
}

static void ui_render_confirm(HostUi *ui, uint8_t *rgb, int w, int h)
{
    struct UiModalLayout ml;
    ui_compute_modal_layout(w, h, 0, &ml);
    ui_draw_panel(rgb, w, h, &ml.panel);
    ui_draw_text(rgb, w, h, ml.title.x, ml.title.y, "Restart game?", -1,
                 255, 255, 255);
    ui_draw_text(rgb, w, h, ml.line1.x, ml.line1.y,
                 "Unsaved progress will be lost.", (ml.line1.w / 8),
                 255, 215, 120);
    ui_draw_text(rgb, w, h, ml.line2.x, ml.line2.y,
                 "Restart with saved settings?", (ml.line2.w / 8),
                 220, 230, 245);
    ui_draw_text(rgb, w, h, ml.hint.x, ml.hint.y,
                 "Left/Right choose  Enter confirm  Esc cancel",
                 (ml.hint.w / 8), 155, 170, 195);
    static const char *const names[2] = { "Cancel", "Restart" };
    for (int i = 0; i < 2; i++) {
        const HostUiRect *b = &ml.buttons[i];
        int selected = ((i == 0) == (ui->confirm_choice == HOST_UI_CONFIRM_CANCEL));
        uint8_t fr = selected ? 180 : 95, fg = selected ? 220 : 115, fb = selected ? 255 : 150;
        ui_fill_rect(rgb, w, h, b->x, b->y, b->w, b->h,
                     45, 80, 150, selected ? 235 : 170);
        ui_frame_rect(rgb, w, h, b, fr, fg, fb);
        int len = ui_text_chars(names[i]);
        int tx = b->x + (b->w - len * 8) / 2;
        int ty = b->y + (b->h - 8) / 2;
        ui_draw_text(rgb, w, h, tx, ty, names[i], -1, 255, 255, 255);
    }
}

static void ui_render_edit(HostUi *ui, uint8_t *rgb, int w, int h)
{
    struct UiModalLayout ml;
    ui_compute_modal_layout(w, h, 1, &ml);
    ui_draw_panel(rgb, w, h, &ml.panel);
    const HostUiSettingDesc *desc =
        (ui->edit_setting >= 0 && ui->edit_setting < HOST_UI_SET_COUNT) ?
        host_ui_setting_desc(ui->edit_setting) : NULL;
    char title[128];
    snprintf(title, sizeof title, "Edit %s", desc ? desc->key : "value");
    ui_draw_text(rgb, w, h, ml.title.x, ml.title.y, title, -1, 255, 255, 255);
    ui_fill_rect(rgb, w, h, ml.input.x, ml.input.y, ml.input.w, ml.input.h,
                 8, 10, 20, 255);
    ui_frame_rect(rgb, w, h, &ml.input, 130, 170, 230);
    int max_chars = (ml.input.w - 8) / 8;
    if (max_chars < 1) max_chars = 1;
    ui_draw_text(rgb, w, h, ml.input.x + 4, ml.input.y + (ml.input.h - 8) / 2,
                 ui->edit_buf, max_chars - 1, 255, 255, 255);
    int cur = (int)ui->edit_len;
    if (cur > max_chars - 1) cur = max_chars - 1;
    if (cur >= 0)
        ui_draw_text(rgb, w, h, ml.input.x + 4 + cur * 8,
                     ml.input.y + (ml.input.h - 8) / 2, "_", 1,
                     180, 230, 255);
    const char *hint = "Enter save  Esc cancel  Backspace delete  (ASCII)";
    ui_draw_text(rgb, w, h, ml.hint.x, ml.hint.y, hint, (ml.hint.w / 8),
                 155, 170, 195);
    static const char *const names[2] = { "OK", "Cancel" };
    for (int i = 0; i < 2; i++) {
        const HostUiRect *b = &ml.buttons[i];
        ui_fill_rect(rgb, w, h, b->x, b->y, b->w, b->h, 35, 55, 100, 220);
        ui_frame_rect(rgb, w, h, b, 110, 140, 200);
        int len = ui_text_chars(names[i]);
        int tx = b->x + (b->w - len * 8) / 2;
        int ty = b->y + (b->h - 8) / 2;
        ui_draw_text(rgb, w, h, tx, ty, names[i], -1, 230, 240, 255);
    }
}

int host_ui_render_rgb(HostUi *ui, uint8_t *rgb, int w, int h)
{
    if (!ui || !ui->initialized || !rgb || w <= 0 || h <= 0 ||
        w > 4096 || h > 4096) return 0;
    ui->frame_w = w;
    ui->frame_h = h;
    if (!ui->open) return 0;
    /* Dim the game frame, then draw the active overlay panel/modal. */
    ui_fill_rect(rgb, w, h, 0, 0, w, h, 0, 0, 0, 140);
    if (ui->mode == HOST_UI_MODE_EDIT) ui_render_edit(ui, rgb, w, h);
    else if (ui->mode == HOST_UI_MODE_CONFIRM) ui_render_confirm(ui, rgb, w, h);
    else ui_render_list(ui, rgb, w, h);
    return 1;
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
    if (ui && w > 0 && h > 0) host_ui_set_frame_size(ui, w, h);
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
