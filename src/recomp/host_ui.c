/*
 * host_ui.c - overlay root, settings page and headless test backend
 * (issues #4, #40 and #41).  See host_ui.h and docs/OVERLAY.md.  The settings
 * themselves are rows in host/host_settings.c.
 */
#include "host_ui.h"
#include "audio_output.h"
#include "host/host_palette.h"
#include "host/device_volumes.h"
#include "host/page_hub.h"
#include "host/host_clipboard.h"
#include "host/host_text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

/* ---- small helpers ------------------------------------------------------ */

#define HOST_UI_MODE_LIST 0
#define HOST_UI_MODE_EDIT 1
#define HOST_UI_MODE_CONFIRM 2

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

static void ui_persist_text(int id, const HostUiSettingState *st,
                            char *buf, size_t bufsz)
{
    host_setting_format(host_setting(id), st->i, st->text, buf, bufsz);
}

static void ui_value_text(int id, const HostUiSettingState *st,
                          char *buf, size_t bufsz)
{
    const HostSetting *s = host_setting(id);
    if (s->type == HOST_TYPE_BOOL)
        snprintf(buf, bufsz, "%s", st->i ? "on" : "off");
    else if (s->type == HOST_TYPE_PATH && !st->text[0])
        snprintf(buf, bufsz, "%s", s->empty_text);
    else if (id == HOST_UI_SET_AUDIO_DEVICE)
        snprintf(buf, bufsz, "%s", audio_output_text_name(st->text));
    else
        ui_persist_text(id, st, buf, bufsz);
}

/* Visible row label; the pass-through key is settings.<prefs key>. */
static const char *ui_label(const HostSetting *desc)
{
    char key[64];
    snprintf(key, sizeof key, "settings.%s", desc->key);
    return host_text(key, desc->label);
}

static const char *ui_tab_label(int tab)
{
    char key[64];
    snprintf(key, sizeof key, "settings.tab.%s", host_tab_name(tab));
    return host_text(key, host_tab_label(tab));
}

/* ---- rows of the current tab -------------------------------------------- */

/* Row ids are setting ids followed by HOST_UI_ROW_*; a tab lists its own
 * visible settings and then every action. */
static int ui_tab_rows(const HostUi *ui, int tab, int rows[HOST_UI_ROW_COUNT])
{
    int n = 0;
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        if ((int)host_setting(id)->tab == tab &&
            !(host_setting(id)->flags & HOST_SET_HIDDEN)) rows[n++] = id;
    if (tab == HOST_TAB_AUDIO) {
        rows[n++] = HOST_UI_ROW_SPEAKER_TONE;
        rows[n++] = HOST_UI_ROW_TEST_TONE;
    }
    if (tab == HOST_TAB_INPUT)
        for (int i = 0; i < ui->pages.count; i++)
            if (!strcmp(ui->pages.page[i].def->id, HOST_UI_PAGE_SHORTCUTS))
                rows[n++] = HOST_UI_ROW_SHORTCUTS;
    for (int row = HOST_UI_SET_COUNT; row <= HOST_UI_ROW_CLOSE; row++)
        rows[n++] = row;
    return n;
}

/* The panel keeps one size: that of the fullest tab. */
static int ui_max_rows(const HostUi *ui)
{
    int rows[HOST_UI_ROW_COUNT], most = 0;
    for (int tab = 0; tab < HOST_TAB_COUNT; tab++) {
        int n = ui_tab_rows(ui, tab, rows);
        if (n > most) most = n;
    }
    return most;
}

/* Position of a row in the current tab, -1 if it is on another one. */
static int ui_row_pos(const HostUi *ui, int row)
{
    int rows[HOST_UI_ROW_COUNT];
    int n = ui_tab_rows(ui, ui->tab, rows);
    for (int i = 0; i < n; i++)
        if (rows[i] == row) return i;
    return -1;
}

static void ui_set_tab(HostUi *ui, int tab, int focus_strip)
{
    int rows[HOST_UI_ROW_COUNT];
    ui->tab = tab;
    /* That tab changes how the game looks. */
    ui->pages.undimmed = tab == HOST_TAB_PICTURE;
    ui_tab_rows(ui, tab, rows);
    ui->selected = focus_strip ? HOST_UI_ROW_TABS : rows[0];
    ui->hover_row = -1;
    ui->list.scroll.offset = 0;
    ui->list.scroll.dragging = 0;
    memset(&ui->meters, 0, sizeof ui->meters);
    ui->meters_live = ui->clip_hold = 0;
    ui_clear_status(ui);
    ui_log(ui, "[UI] tab id=%s", host_tab_name(tab));
}

/* ---- initialization / value accessors ---------------------------------- */

static void ui_pages_init(HostUi *ui);

static void ui_default_state(int id, HostUiSettingState *st)
{
    const HostSetting *s = host_setting(id);
    memset(st, 0, sizeof *st);
    st->source = HOST_UI_SRC_DEFAULT;
    if (s->type == HOST_TYPE_LIST || s->type == HOST_TYPE_PATH)
        snprintf(st->text, sizeof st->text, "%s", s->def);
    else
        (void)host_setting_parse(s, s->def, &st->i);
}

static void ui_main_volume(HostUi *ui)
{
    ui->main_volume = ui->s[HOST_UI_SET_VOLUME].i;
    ui->main_volume_source = ui->s[HOST_UI_SET_VOLUME].source;
}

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
    ui->hover_tab = -1;
    ui_pages_init(ui);
    ui->initialized = 1;
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        ui_default_state(id, &ui->s[id]);
    ui_main_volume(ui);
}

int host_ui_set_initial(HostUi *ui, HostUiSettingId id, const char *text,
                        HostUiSource source)
{
    const HostSetting *s = host_setting((int)id);
    if (!ui || !ui->initialized || !s) return -1;
    HostUiSettingState st;
    memset(&st, 0, sizeof st);
    if (host_setting_parse(s, text, &st.i) != 0) return -1;
    if (s->type == HOST_TYPE_LIST || s->type == HOST_TYPE_PATH)
        snprintf(st.text, sizeof st.text, "%s", text ? text : "");
    st.source = source;
    ui->s[id] = st;
    if (id == HOST_UI_SET_VOLUME) ui_main_volume(ui);
    return 0;
}

void host_ui_set_safe_mode(HostUi *ui, const HostSettings *hs)
{
    if (!ui || !ui->initialized || !hs || !hs->safe_mode) return;
    ui->safe_mode = 1;
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        HostUiSettingState *st = &ui->s[id], def;
        char now[1024], usual[1024];
        if (st->source != HOST_UI_SRC_DEFAULT) continue;
        ui_default_state(id, &def);
        ui_persist_text(id, st, now, sizeof now);
        ui_persist_text(id, &def, usual, sizeof usual);
        /* A game file row holds its resolved path here, not its default. */
        st->session = hs->saved[id] ||
                      (!(host_setting(id)->flags & HOST_SET_SAFE_KEEP) &&
                       strcmp(now, usual) != 0);
        if (hs->saved[id]) st->source = HOST_UI_SRC_PREFS;
    }
}

int host_ui_safe_mode_done(const HostUi *ui)
{
    return ui && ui->safe_mode_done;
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
    ui_persist_text((int)id, &ui->s[id], buf, bufsz);
    return buf;
}

const char *host_ui_setting_value_text(const HostUi *ui, HostUiSettingId id,
                                       char *buf, size_t bufsz)
{
    if (!buf || !bufsz) return "";
    buf[0] = '\0';
    if (!ui || id < 0 || id >= HOST_UI_SET_COUNT) return buf;
    ui_value_text((int)id, &ui->s[id], buf, bufsz);
    return buf;
}

/* ---- commit / edit helpers ---------------------------------------------- */

static void ui_locked_message(HostUi *ui, HostUiSettingId id)
{
    const HostSetting *desc = host_setting((int)id);
    const char *src = host_ui_source_name(ui->s[id].source);
    if (desc) {
        ui_status(ui, 1, host_text("settings.status.locked",
                                   "%s is fixed by %s this session"),
                  ui_label(desc), ui->s[id].source == HOST_UI_SRC_CLI ? "CLI" : "env");
        ui_log(ui, "[UI] locked id=%s source=%s", desc->key, src);
    }
}

/* 1, with a message, if this row cannot be changed now. */
static int ui_refuse_change(HostUi *ui, HostUiSettingId id)
{
    const HostSetting *s = host_setting((int)id);
    if (host_ui_setting_locked(ui, id)) {
        ui_locked_message(ui, id);
        return 1;
    }
    if (!ui->safe_mode || !s->restart_required) return 0;
    ui_status(ui, 1, host_text("settings.status.safe_locked",
                               "%s cannot change in safe mode"), ui_label(s));
    ui_log(ui, "[UI] locked id=%s source=safe-mode", s->key);
    return 1;
}

static int ui_apply_live(HostUi *ui, HostUiSettingId id,
                         const HostUiSettingState *st, char *err, size_t errsz)
{
    const HostSetting *s = host_setting((int)id);
    HostSettingValue v = { st->i, st->text, HOST_UI_SRC_PREFS };
    err[0] = '\0';
    if (host_setting_apply(s, &v, err, errsz) != 0) {
        if (!err[0]) snprintf(err, errsz, "%s", host_text("settings.error.apply", "apply failed"));
        ui_log(ui, "[UI] error id=%s apply failed: %s", s->key, err);
        return -1;
    }
    char text[1024];
    if ((s->flags & HOST_SET_EXPORT) && s->type == HOST_TYPE_BOOL)
        snprintf(text, sizeof text, "%d", st->i);       /* as exported */
    else
        ui_persist_text((int)id, st, text, sizeof text);
    ui_log(ui, "[UI] apply id=%s value=%s", s->key, text);
    return 0;
}

static int ui_commit_state(HostUi *ui, HostUiSettingId id,
                           const HostUiSettingState *cand, int *changed)
{
    const HostSetting *desc = host_setting((int)id);
    if (!desc || !cand) return -1;
    if (changed) *changed = 0;
    char persist[1024];
    ui_persist_text((int)id, cand, persist, sizeof persist);
    /* For messages: a device without its id. */
    const char *shown = id == HOST_UI_SET_AUDIO_DEVICE ?
                        audio_output_text_name(persist) : persist;
    char err[256];
    err[0] = '\0';
    if (desc->validate && desc->validate(persist, err, sizeof err) != 0) {
        if (!err[0]) snprintf(err, sizeof err, "%s", host_text("settings.error.value", "invalid value"));
        ui_status(ui, 1, "%s: %s", ui_label(desc), err);
        ui_log(ui, "[UI] error id=%s value=%s: %s", desc->key, persist, err);
        return -1;
    }
    if (ui->safe_mode) {
        if (ui_apply_live(ui, id, cand, err, sizeof err) != 0) {
            ui_status(ui, 1, "%s: %s", ui_label(desc), err);
            return -1;
        }
        HostUiSource source = ui->s[id].source;
        ui->s[id] = *cand;
        ui->s[id].source = source;
        ui->s[id].session = 1;
        if (changed) *changed = 1;
        ui_status(ui, 0, host_text("settings.status.session",
                                   "%s = %s for this session (safe mode)"),
                  desc->key, shown);
        ui_log(ui, "[UI] set %s=%s source=session mode=live", desc->key, persist);
        return 0;
    }
    if (!ui->host.prefs_path || !*ui->host.prefs_path) {
        ui_status(ui, 1, host_text("settings.status.no_prefs",
                                   "%s: no host prefs file configured"),
                  ui_label(desc));
        ui_log(ui, "[UI] error id=%s: no prefs file", desc->key);
        return -1;
    }
    /* A chosen output device has its own volume; the main one stays. */
    int own = id == HOST_UI_SET_VOLUME && ui->volume_device[0];
    char volumes[DEVICE_VOLUMES_MAX];
    HostUiSettingState *all = &ui->s[HOST_UI_SET_DEVICE_VOLUMES];
    if (own && !device_volumes_set(all->text, ui->volume_device, cand->i, volumes,
                                   sizeof volumes))
        own = 0;
    int clear_optional = desc->type == HOST_TYPE_PATH && !persist[0];
    int wrc = clear_optional ?
        host_prefs_remove_key(ui->host.prefs_path, desc->key, err, sizeof err) :
        host_prefs_update_file(ui->host.prefs_path,
                               own ? host_setting(HOST_UI_SET_DEVICE_VOLUMES)->key :
                                     desc->key, own ? volumes : persist,
                               err, sizeof err);
    if (wrc != 0) {
        if (!err[0]) snprintf(err, sizeof err, "%s", host_text("settings.error.prefs", "cannot update prefs"));
        ui_status(ui, 1, "%s: %s", ui_label(desc), err);
        ui_log(ui, "[UI] error id=%s value=%s: %s", desc->key, persist, err);
        return -1;
    }
    if (!desc->restart_required &&
        ui_apply_live(ui, id, cand, err, sizeof err) != 0) {
        ui_status(ui, 1, "%s: %s", ui_label(desc), err);
        return -1;
    }
    ui->s[id] = *cand;
    ui->s[id].source = clear_optional ? HOST_UI_SRC_DEFAULT : HOST_UI_SRC_PREFS;
    ui->s[id].pending_restart = desc->restart_required ? 1 : 0;
    ui->s[id].session = 0;
    if (own) {
        snprintf(all->text, sizeof all->text, "%s", volumes);
        all->source = HOST_UI_SRC_PREFS;
        all->session = 0;
    } else if (id == HOST_UI_SET_VOLUME) {
        ui_main_volume(ui);
    }
    if (changed) *changed = 1;
    if (own) {
        ui_status(ui, 0, host_text("settings.status.saved_device",
                                   "Saved %s = %s for %s"), desc->key, persist,
                  audio_output_text_name(ui->volume_device));
        ui_log(ui, "[UI] set %s=%s source=prefs mode=live scope=device",
               desc->key, persist);
    } else if (clear_optional) {
        int later = desc->restart_required;
        ui_status(ui, 0, later ?
                  host_text("settings.status.cleared",
                            "Cleared %s (restart required)") :
                  host_text("settings.status.cleared_live",
                            "Cleared %s (applied)"), desc->key);
        ui_log(ui, "[UI] cleared %s source=prefs mode=%s", desc->key,
               later ? "restart-required" : "live");
        if (later) ui_log(ui, "[UI] pending_restart id=%s value=", desc->key);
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
                  desc->key, shown);
        ui_log(ui, "[UI] set %s=%s source=prefs mode=live",
               desc->key, persist);
    }
    return 0;
}

static int ui_adjust(HostUi *ui, int row, int delta)
{
    if (row < 0 || row >= HOST_UI_SET_COUNT) return 0;
    HostUiSettingId id = (HostUiSettingId)row;
    const HostSetting *desc = host_setting((int)id);
    if (!desc) return 0;
    if (ui_refuse_change(ui, id)) return HOST_UI_EVENT_HANDLED;
    HostUiSettingState cand = ui->s[id];
    int changed_val = 0;
    switch (desc->type) {
        case HOST_TYPE_ENUM: {
            int n = host_choice_count(desc);
            if (n <= 1) return HOST_UI_EVENT_HANDLED;
            int nv = (cand.i + delta) % n;
            if (nv < 0) nv += n;
            if (nv == cand.i) return HOST_UI_EVENT_HANDLED;
            cand.i = nv;
            changed_val = 1;
            break;
        }
        case HOST_TYPE_BOOL:
            cand.i = cand.i ? 0 : 1;
            changed_val = 1;
            break;
        case HOST_TYPE_INT: {
            int nv = cand.i + delta * (desc->step > 0 ? desc->step : 1);
            if (nv < desc->min) nv = desc->min;
            if (nv > desc->max) nv = desc->max;
            if (nv == cand.i) return HOST_UI_EVENT_HANDLED;
            cand.i = nv;
            changed_val = 1;
            break;
        }
        default:
            return HOST_UI_EVENT_HANDLED;
    }
    if (!changed_val) return HOST_UI_EVENT_HANDLED;
    int changed = 0;
    if (ui_commit_state(ui, id, &cand, &changed) == 0 && changed)
        return HOST_UI_EVENT_CHANGED | HOST_UI_EVENT_HANDLED;
    return HOST_UI_EVENT_HANDLED;
}

static int ui_adjust_selected(HostUi *ui, int delta)
{
    return ui_adjust(ui, ui->selected, delta);
}

int host_ui_step_setting(HostUi *ui, HostUiSettingId id, int steps)
{
    if (!ui || !ui->initialized || !steps) return HOST_UI_EVENT_IGNORED;
    ui_clear_status(ui);
    int r = ui_adjust(ui, (int)id, steps);
    host_pages_invalidate(&ui->pages);      /* F9 may be showing the row */
    return r;
}

int host_ui_set_text(HostUi *ui, HostUiSettingId id, const char *text)
{
    const HostSetting *s = host_setting((int)id);
    if (!ui || !ui->initialized || !s ||
        (s->type != HOST_TYPE_LIST && s->type != HOST_TYPE_PATH))
        return HOST_UI_EVENT_IGNORED;
    ui_clear_status(ui);
    int r = HOST_UI_EVENT_HANDLED, changed = 0;
    if (!ui_refuse_change(ui, id)) {
        HostUiSettingState cand = ui->s[id];
        snprintf(cand.text, sizeof cand.text, "%s", text);
        if (ui_commit_state(ui, id, &cand, &changed) == 0 && changed)
            r |= HOST_UI_EVENT_CHANGED;
    }
    host_pages_invalidate(&ui->pages);
    return r;
}

void host_ui_set_output_device(HostUi *ui, const char *device)
{
    if (!ui || !ui->initialized) return;
    snprintf(ui->volume_device, sizeof ui->volume_device, "%s", device);
    /* Safe mode uses nothing that was saved. */
    if (ui->safe_mode || host_ui_setting_locked(ui, HOST_UI_SET_VOLUME)) return;
    const HostUiSettingState *all = &ui->s[HOST_UI_SET_DEVICE_VOLUMES];
    HostUiSettingState *st = &ui->s[HOST_UI_SET_VOLUME], next = *st;
    next.i = ui->main_volume;
    next.source = ui->main_volume_source;
    /* After a reset for this session they are saved, but not in use. */
    if (*device && !all->session &&
        device_volumes_get(all->text, device, &next.i))
        next.source = HOST_UI_SRC_PREFS;
    char err[256];
    if (next.i != st->i &&
        ui_apply_live(ui, HOST_UI_SET_VOLUME, &next, err, sizeof err) != 0)
        return;
    *st = next;
    host_pages_invalidate(&ui->pages);
}

void host_ui_clear_message(HostUi *ui)
{
    ui_clear_status(ui);
}

/* Some settings have a page instead of a text field.  Returns 0 if this one
 * does not, or if the page is not there. */
static int ui_open_setting_page(HostUi *ui, int row)
{
    if (row != HOST_UI_SET_AUDIO_DEVICE) return 0;
    return host_pages_open(&ui->pages, HOST_UI_PAGE_AUDIO) != HOST_UI_EVENT_IGNORED;
}

static int ui_start_edit(HostUi *ui, int setting)
{
    if (setting < 0 || setting >= HOST_UI_SET_COUNT) return 0;
    const HostSetting *desc = host_setting(setting);
    if (!desc || (desc->type != HOST_TYPE_LIST && desc->type != HOST_TYPE_PATH))
        return 0;
    ui->mode = HOST_UI_MODE_EDIT;
    ui->edit_setting = setting;
    snprintf(ui->edit_buf, sizeof ui->edit_buf, "%s", ui->s[setting].text);
    /* Editing an off enhancement list starts empty so the user can type the
     * new feature list directly; an empty commit normalizes back to "none". */
    if (desc->type == HOST_TYPE_LIST &&
        (!strcmp(ui->edit_buf, desc->empty_text) ||
         !strcmp(ui->edit_buf, "off") || !strcmp(ui->edit_buf, "0")))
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
    const HostSetting *desc =
        ui->edit_setting >= 0 && ui->edit_setting < HOST_UI_SET_COUNT ?
        host_setting(ui->edit_setting) : NULL;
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
    const HostSetting *desc = host_setting((int)id);
    if (!desc) return HOST_UI_EVENT_HANDLED;
    char tmp[sizeof ui->edit_buf];
    snprintf(tmp, sizeof tmp, "%s", ui->edit_buf);
    ui->field.note = HW_FIELD_NOTE_NONE;        /* show the validation result */
    char *s = tmp;
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
    if (desc->type == HOST_TYPE_LIST && !*s)
        snprintf(tmp, sizeof tmp, "%s", desc->empty_text);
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

/* What a reset of one tab, or of all (tab < 0), would touch.  Hidden rows are
 * not counted, as the user cannot see them; *hidden says if one is saved. */
static void ui_reset_count(const HostUi *ui, int tab, int *resettable,
                           int *locked, int *hidden)
{
    *resettable = *locked = *hidden = 0;
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        if (tab >= 0 && (int)host_setting(id)->tab != tab) continue;
        if (host_ui_setting_locked(ui, (HostUiSettingId)id)) ++*locked;
        else if (ui->s[id].source == HOST_UI_SRC_DEFAULT && !ui->s[id].session)
            continue;
        else if (host_setting(id)->flags & HOST_SET_HIDDEN) *hidden = 1;
        else ++*resettable;
    }
}

static int ui_reset_tab(const HostUi *ui)       /* -1 = all */
{
    return ui->confirm_row == HOST_UI_ROW_RESET_TAB ? ui->tab : -1;
}

static int ui_confirm_restart(HostUi *ui);
/* A hidden row also stands for something this session would save when it ends,
 * so a reset has to reach it even if nothing is saved yet. */
static void ui_reset_unsaved(HostUi *ui, int tab)
{
    char err[256];
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = host_setting(id);
        if ((s->flags & HOST_SET_HIDDEN) && (tab < 0 || (int)s->tab == tab) &&
            ui->s[id].source == HOST_UI_SRC_DEFAULT)
            (void)ui_apply_live(ui, (HostUiSettingId)id, &ui->s[id], err, sizeof err);
    }
}

static void ui_open_confirm(HostUi *ui, int row)
{
    ui->confirm_row = row;
    if (row == HOST_UI_ROW_RESTART && ui->host.asks_restart &&
        ui->host.asks_restart(ui->host.user)) {
        ui_confirm_restart(ui);
        return;
    }
    if (row != HOST_UI_ROW_RESTART) {
        int n, locked, hidden, tab = ui_reset_tab(ui);
        ui_reset_count(ui, tab, &n, &locked, &hidden);
        /* Safe mode always asks: the file may have lines no row stands for,
         * and saving a reset is the way out. */
        if (!n && !hidden && !ui->safe_mode) {
            ui_reset_unsaved(ui, tab);
            if (locked)
                ui_status(ui, 1, host_text("settings.status.reset_locked",
                          "Nothing to reset; %d fixed by CLI/env this session"),
                          locked);
            else
                ui_status(ui, 0, "%s", host_text("settings.status.reset_none",
                          "Already at the defaults"));
            ui_log(ui, "[UI] reset scope=%s changed=0 locked=%d failed=0",
                   tab < 0 ? "all" : host_tab_name(tab), locked);
            return;
        }
    }
    ui->mode = HOST_UI_MODE_CONFIRM;
    host_pages_question(&ui->pages);
    ui->confirm_choice = HOST_UI_CONFIRM_CANCEL;
    ui->hover_button = -1;
    ui_clear_status(ui);
    ui_log(ui, row == HOST_UI_ROW_RESTART ? "[UI] restart_confirm" :
                                            "[UI] reset_confirm");
}

/* Drop the saved value and go back to the default.  Returns 0 on success, -1 if
 * the saved value is still there, or -2 if only the live change failed. */
static int ui_reset_setting(HostUi *ui, HostUiSettingId id, char *err,
                            size_t errsz)
{
    const HostSetting *s = host_setting((int)id);
    HostUiSettingState def;
    char was[1024], now[1024];
    ui_default_state((int)id, &def);
    ui_persist_text((int)id, &ui->s[id], was, sizeof was);
    ui_persist_text((int)id, &def, now, sizeof now);
    int differs = strcmp(was, now) != 0;
    err[0] = '\0';
    /* With no prefs file (SIMEARTH_PREFS=""), nothing is saved that could come
     * back, so a reset in safe mode has only the live part to do. */
    int no_file = !ui->host.prefs_path || !*ui->host.prefs_path;
    if (no_file && !ui->safe_mode) {
        snprintf(err, errsz, "%s", host_text("settings.error.no_prefs", "no host prefs file configured"));
        return -1;
    }
    if ((s->validate && s->validate(NULL, err, errsz) != 0) ||
        (!no_file && host_prefs_remove_key(ui->host.prefs_path, s->key, err, errsz) != 0))
        return -1;
    /* A hidden row is applied even if its saved text was empty. */
    if ((differs || (s->flags & HOST_SET_HIDDEN)) && !s->restart_required &&
        ui_apply_live(ui, id, &def, err, errsz) != 0)
        return -2;
    def.pending_restart = s->restart_required &&
                          (differs || ui->s[id].pending_restart);
    ui->s[id] = def;
    ui_log(ui, "[UI] reset id=%s value=%s mode=%s", s->key, now,
           s->restart_required ? "restart-required" : "live");
    if (id == HOST_UI_SET_VOLUME) ui_main_volume(ui);
    return 0;
}

/* Go back to the defaults without saving.  A default that needs a restart cannot
 * be used that way, so those rows stay as they are. */
static int ui_reset_session(HostUi *ui)
{
    int tab = ui_reset_tab(ui), changed = 0, waiting = 0, failed = 0;
    int hidden = 0;
    char err[256], first_err[400];
    ui->mode = HOST_UI_MODE_LIST;
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = host_setting(id);
        HostUiSettingState def, *st = &ui->s[id];
        char was[1024], now[1024];
        if ((tab >= 0 && (int)s->tab != tab) ||
            host_ui_setting_locked(ui, (HostUiSettingId)id))
            continue;
        ui_default_state(id, &def);
        ui_persist_text(id, st, was, sizeof was);
        ui_persist_text(id, &def, now, sizeof now);
        if (s->restart_required) {
            waiting += st->source == HOST_UI_SRC_PREFS && !st->session &&
                       strcmp(was, now) != 0;
            continue;
        }
        int is_hidden = (s->flags & HOST_SET_HIDDEN) != 0;
        /* A device's own volume can hide a main one that is not the default. */
        int main_differs = id == HOST_UI_SET_VOLUME && ui->main_volume != def.i;
        if (strcmp(was, now) == 0 && !is_hidden && !main_differs) continue;
        if (ui_apply_live(ui, (HostUiSettingId)id, &def, err, sizeof err) != 0) {
            if (!failed++)
                snprintf(first_err, sizeof first_err, "%s: %s", ui_label(s), err);
            continue;
        }
        def.source = st->source;
        def.session = st->source == HOST_UI_SRC_PREFS;
        /* Kept, so that a change of one device does not lose the others. */
        if (id == HOST_UI_SET_DEVICE_VOLUMES)
            snprintf(def.text, sizeof def.text, "%s", st->text);
        *st = def;
        if (id == HOST_UI_SET_VOLUME) ui_main_volume(ui);
        if (is_hidden) hidden = 1 + id;
        else changed++;
        ui_log(ui, "[UI] reset id=%s value=%s mode=session", s->key, now);
    }
    ui_log(ui, "[UI] reset_session scope=%s changed=%d waiting=%d failed=%d",
           tab < 0 ? "all" : host_tab_name(tab), changed, waiting, failed);
    if (failed) {
        ui_status(ui, 1, "%s", first_err);
    } else if (hidden && !changed && !waiting) {
        ui_status(ui, 0, "%s", hidden == 1 + HOST_UI_SET_DEVICE_VOLUMES ?
                  host_text("settings.status.reset_volumes_session",
                  "Device volumes not used this session, but still saved") :
                  host_text("settings.status.reset_window_session",
                  "Window position not used this session, but still saved"));
    } else {
        char kept[64];
        kept[0] = '\0';
        if (waiting)
            snprintf(kept, sizeof kept, host_text("settings.status.reset_waiting",
                     "; %d need Save reset"), waiting);
        ui_status(ui, 0, host_text("settings.status.reset_session",
                                   "Reset %d for this session, not saved%s"),
                  changed, kept);
    }
    return HOST_UI_EVENT_HANDLED | (changed || hidden ? HOST_UI_EVENT_CHANGED : 0);
}

/* Does the prefs file still hold values that safe mode was ignoring? */
static int ui_saved_elsewhere(const HostUi *ui)
{
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        if (ui->s[id].source == HOST_UI_SRC_PREFS &&
            !(host_setting(id)->flags & HOST_SET_SAFE_KEEP)) return 1;
    return 0;
}

static int ui_confirm_reset(HostUi *ui)
{
    int tab = ui_reset_tab(ui), changed = 0, locked = 0, failed = 0, restart = 0;
    int unsaved = 0, hidden = 0;
    char err[256], first_err[256];
    const char *failed_label = "";
    first_err[0] = '\0';
    ui->mode = HOST_UI_MODE_LIST;
    int forget = 1;
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = host_setting(id);
        if (tab >= 0 && (int)s->tab != tab) continue;
        if ((s->flags & HOST_SET_HIDDEN) && ui->s[id].source != HOST_UI_SRC_DEFAULT)
            forget = 0;
        if (host_ui_setting_locked(ui, (HostUiSettingId)id)) {
            locked++;
            ui_log(ui, "[UI] locked id=%s source=%s", s->key,
                   host_ui_source_name(ui->s[id].source));
        } else if (ui->s[id].source != HOST_UI_SRC_DEFAULT || ui->s[id].session) {
            int rc = ui_reset_setting(ui, (HostUiSettingId)id, err, sizeof err);
            if (rc == 0) {
                if (s->flags & HOST_SET_HIDDEN) hidden = 1 + id;
                else changed++;
                restart |= ui->s[id].pending_restart;
                continue;
            }
            ui_log(ui, "[UI] error id=%s reset: %s", s->key, err);
            /* A game file may be kept on purpose, and safe mode runs with it. */
            int kept = rc == -1 && !(s->flags & HOST_SET_SAFE_KEEP);
            if (!failed++ || (kept && !unsaved)) {
                failed_label = ui_label(s);
                snprintf(first_err, sizeof first_err, "%s", err);
            }
            unsaved += kept;
        }
    }
    if (forget) ui_reset_unsaved(ui, tab);     /* after the visible rows */
    ui_log(ui, "[UI] reset scope=%s changed=%d locked=%d failed=%d",
           tab < 0 ? "all" : host_tab_name(tab), changed, locked, failed);
    int repaired = 0;
    if (ui->safe_mode) {
        /* What is left must not stop the normal start that comes next. */
        repaired = host_prefs_repair(ui->host.prefs_path, err, sizeof err);
        ui->safe_mode_done = repaired >= 0 && !unsaved;
        if (repaired < 0) ui_log(ui, "[UI] error repair: %s", err);
        else if (unsaved) ui_log(ui, "[UI] safe_mode_kept unsaved=%d", unsaved);
        else ui_log(ui, "[UI] safe_mode_done repaired=%d", repaired);
    }
    if (repaired < 0) {
        ui_status(ui, 1, "%s", err);
    } else if (failed) {
        ui_status(ui, 1, host_text("settings.status.reset_failed",
                                   "%s kept: %s"), failed_label, first_err);
    } else if (ui->safe_mode && ui_saved_elsewhere(ui)) {
        /* A bad value on another tab would come back. */
        ui_status(ui, 0, "%s", host_text("settings.status.reset_safe_tab",
                  "Tab reset; Restart game leaves safe mode.  Still bad?  Reset all."));
    } else if (ui->safe_mode) {
        ui_status(ui, 0, "%s", host_text("settings.status.reset_safe",
                  "Reset saved.  Restart game now leaves safe mode."));
    } else if (hidden && !changed) {
        ui_status(ui, 0, "%s", hidden == 1 + HOST_UI_SET_DEVICE_VOLUMES ?
                  host_text("settings.status.reset_volumes",
                            "Device volumes forgotten") :
                  host_text("settings.status.reset_window",
                            "Window position forgotten"));
    } else {
        char kept[64];
        kept[0] = '\0';
        if (locked)
            snprintf(kept, sizeof kept, host_text("settings.status.reset_kept",
                     "; %d fixed by CLI/env kept"), locked);
        ui_status(ui, 0, host_text("settings.status.reset", "Reset %d%s%s"),
                  changed, restart ? host_text("settings.status.reset_restart",
                                               " (restart required)") : "", kept);
    }
    return HOST_UI_EVENT_HANDLED |
           (changed || hidden ? HOST_UI_EVENT_CHANGED : 0);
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

static int ui_accept_confirm(HostUi *ui)
{
    if (ui->confirm_row == HOST_UI_ROW_RESTART) return ui_confirm_restart(ui);
    return ui->confirm_choice == HOST_UI_CONFIRM_SESSION ? ui_reset_session(ui)
                                                         : ui_confirm_reset(ui);
}

/* Resetting can be saved or not; restarting has nothing to choose. */
static int ui_confirm_buttons(const HostUi *ui)
{
    return ui->confirm_row == HOST_UI_ROW_RESTART ? 2 : 3;
}

static int ui_cancel_confirm(HostUi *ui)
{
    ui->mode = HOST_UI_MODE_LIST;
    ui->confirm_choice = HOST_UI_CONFIRM_CANCEL;
    if (ui->confirm_row == HOST_UI_ROW_RESTART) {
        ui_status(ui, 0, "%s",
                  host_text("settings.status.restart_cancelled", "Restart cancelled"));
        ui_log(ui, "[UI] restart_cancelled");
    } else {
        ui_status(ui, 0, "%s",
                  host_text("settings.status.reset_cancelled", "Reset cancelled"));
        ui_log(ui, "[UI] reset_cancelled");
    }
    if (ui->confirm_only) host_pages_close(&ui->pages, HOST_UI_PAGE_SETTINGS);
    return HOST_UI_EVENT_HANDLED;
}

/* Why there is no sound although Mute is off, or 0. */
static unsigned ui_silent_source(const HostUi *ui)
{
    unsigned m = ui->host.mute_sources && !ui->s[HOST_UI_SET_MUTE].i ?
                 ui->host.mute_sources(ui->host.user) : 0;
    return m & AUDIO_MUTE_MINIMIZED ? AUDIO_MUTE_MINIMIZED : m & AUDIO_MUTE_FOCUS;
}

static const char *ui_silent_text(unsigned source)
{
    return source == AUDIO_MUTE_MINIMIZED ?
        host_text("settings.silent.minimized",
                  "Silent now: the window is minimized") :
        host_text("settings.silent.focus",
                  "Silent now: the window is not active");
}

static int ui_test_tone(HostUi *ui, int speaker)
{
    const char *id = speaker ? "speaker_tone" : "test_tone";
    const char *reason = NULL, *msg = "";
    unsigned silent = ui_silent_source(ui);
    if (ui->s[HOST_UI_SET_MUTE].i) {
        reason = "mute";
        msg = host_text("settings.status.tone_muted",
                        "Sound is muted; turn Mute off to hear the tone");
    } else if (ui->s[HOST_UI_SET_VOLUME].i == 0) {
        reason = "volume";
        msg = host_text("settings.status.tone_volume",
                        "Volume is 0; turn it up to hear the tone");
    } else if (speaker && ui->s[HOST_UI_SET_GAIN_SPEAKER].i == 0) {
        reason = "gain_speaker";
        msg = host_text("settings.status.tone_speaker_level",
                        "Speaker level is 0; turn it up to hear the tone");
    } else if (silent) {
        reason = silent == AUDIO_MUTE_MINIMIZED ? "minimized" : "focus";
        msg = ui_silent_text(silent);
    }
    if (reason) {
        ui_status(ui, 1, "%s", msg);
        ui_log(ui, "[UI] %s played=0 reason=%s", id, reason);
        return HOST_UI_EVENT_HANDLED;
    }
    int ok = ui->host.test_tone && ui->host.test_tone(ui->host.user, speaker);
    if (ok)
        ui_status(ui, 0, "%s", speaker ?
                  host_text("settings.status.speaker_tone",
                            "Playing a PC speaker tone") :
                  host_text("settings.status.tone", "Playing a test tone"));
    else
        ui_status(ui, 1, "%s", host_text("settings.status.tone_none",
                                         "No sound device is open"));
    ui_log(ui, "[UI] %s played=%d", id, ok);
    return HOST_UI_EVENT_HANDLED;
}

int host_ui_play_test_tone(HostUi *ui)
{
    int r = ui_test_tone(ui, 0);
    host_pages_invalidate(&ui->pages);
    return r;
}

static int ui_activate_selected(HostUi *ui)
{
    if (ui->selected == HOST_UI_ROW_TEST_TONE) return ui_test_tone(ui, 0);
    if (ui->selected == HOST_UI_ROW_SPEAKER_TONE) return ui_test_tone(ui, 1);
    if (ui->selected == HOST_UI_ROW_RESET_TAB ||
        ui->selected == HOST_UI_ROW_RESET_ALL ||
        ui->selected == HOST_UI_ROW_RESTART) {
        ui_open_confirm(ui, ui->selected);
        return HOST_UI_EVENT_HANDLED;
    }
    if (ui->selected == HOST_UI_ROW_SHORTCUTS)
        return host_pages_open(&ui->pages, HOST_UI_PAGE_SHORTCUTS);
    if (ui->selected == HOST_UI_ROW_CLOSE)
        return host_pages_close_all(&ui->pages);
    if (ui->selected < 0 || ui->selected >= HOST_UI_SET_COUNT)
        return HOST_UI_EVENT_HANDLED;
    HostUiSettingId id = (HostUiSettingId)ui->selected;
    const HostSetting *desc = host_setting((int)id);
    if (!desc || ui_open_setting_page(ui, (int)id)) return HOST_UI_EVENT_HANDLED;
    if (ui_refuse_change(ui, id)) return HOST_UI_EVENT_HANDLED;
    if (desc->type == HOST_TYPE_LIST || desc->type == HOST_TYPE_PATH) {
        ui_start_edit(ui, ui->selected);
        return HOST_UI_EVENT_HANDLED;
    }
    return ui_adjust_selected(ui, 1);
}

static void ui_page_open(void *user)
{
    HostUi *ui = (HostUi *)user;
    ui->mode = HOST_UI_MODE_LIST;
    ui->hover_tab = -1;
    ui->confirm_choice = HOST_UI_CONFIRM_CANCEL;
    ui->edit_setting = -1;
    ui->confirm_only = 0;
    ui_log(ui, "[UI] open");
    ui_set_tab(ui, HOST_TAB_DISPLAY, 0);
}

static void ui_page_close(void *user)
{
    HostUi *ui = (HostUi *)user;
    ui->pages.undimmed = 0;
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
    HwRect tabs;
    HwRect help;                /* h == 0 when there is no room */
    HwRect footer;
    HwFont font;                /* everything but the rows */
};

/* Small canvases (320x200-class) use tighter margins and the 8 px font. */
static int ui_compact(HwView v) { return v.w < 380 || v.h < 240; }

/* Lays the current tab's rows out in *list, keeping its scroll position. */
static void ui_layout_list(const HostUi *ui, HwView v, HwList *list,
                           struct UiListLayout *lo)
{
    enum { ROW_H = 18, ROW_H_MIN = 10, FOOT = 20, PAD = 8 };
    int rows_here[HOST_UI_ROW_COUNT];
    int compact = ui_compact(v), min_rows = compact ? 4 : 6;
    int margin = compact ? 4 : 10;
    int top = compact ? 18 : 22;
    int tab_h = compact ? 12 : 18, tab_gap = compact ? 2 : 4;
    memset(lo, 0, sizeof *lo);
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    int pw = v.w - 2 * margin;
    if (pw > 560) pw = 560;
    if (pw < 80) pw = 80;
    int max_h = v.h - 2 * margin;
    if (max_h < 60) max_h = 60;

    int max_rows = ui_max_rows(ui);
    int room = max_h - top - tab_h - tab_gap - FOOT - PAD;
    int help_h = compact ? 7 * 9 + 4 : 4 * 16 + 8;
    if (room - help_h < (max_rows < min_rows ? max_rows : min_rows) * ROW_H_MIN)
        help_h = 0;
    int rows_h = max_rows * ROW_H;
    if (rows_h > room - help_h) rows_h = room - help_h;
    /* Only a tab with many rows gets lower ones. */
    int n = ui_tab_rows(ui, ui->tab, rows_here);
    int row_h = rows_h / n;
    if (row_h > ROW_H) row_h = ROW_H;
    if (row_h < ROW_H_MIN) row_h = ROW_H_MIN;   /* the list scrolls instead */

    int ph = max_h - room + rows_h + help_h;
    HwRect p = { (v.w - pw) / 2, (v.h - ph) / 2, pw, ph };
    lo->panel = p;
    HwRect title = { p.x + 8, p.y + (compact ? 6 : 4), p.w - 16, (int)lo->font };
    lo->title = title;
    HwRect tabs = { p.x + 8, p.y + top, p.w - 16, tab_h };
    lo->tabs = tabs;
    HwRect rows = { p.x + 8, tabs.y + tab_h + tab_gap, p.w - 16, rows_h };
    hw_list_layout_at(list, rows, n, row_h, ui_row_pos(ui, ui->selected));
    if (help_h) {
        HwRect help = { p.x + 8, rows.y + rows_h + 4, p.w - 16, help_h - 4 };
        lo->help = help;
    }
    HwRect foot = { p.x + 8, p.y + p.h - (compact ? 14 : 18), p.w - 16,
                    (int)lo->font };
    lo->footer = foot;
}

static void ui_tab_labels(const char *labels[HOST_TAB_COUNT])
{
    for (int i = 0; i < HOST_TAB_COUNT; i++) labels[i] = ui_tab_label(i);
}

/* The tab strip, shifted left when it is too narrow for every tab so that the
 * active one stays in the middle.  Clip drawing and hits to lo->tabs. */
static HwRect ui_tab_strip(const HostUi *ui, const struct UiListLayout *lo,
                           const char *const *labels)
{
    HwRect strip = { 0, lo->tabs.y, 4096, lo->tabs.h };
    HwRect last = hw_tab_rect(strip, labels, HOST_TAB_COUNT, HOST_TAB_COUNT - 1);
    HwRect cur = hw_tab_rect(strip, labels, HOST_TAB_COUNT, ui->tab);
    int over = last.x + last.w - lo->tabs.w;
    int shift = cur.x + cur.w / 2 - lo->tabs.w / 2;
    if (shift > over) shift = over;
    if (shift < 0) shift = 0;
    strip.x = lo->tabs.x - shift;
    return strip;
}

struct UiModalLayout {
    HwRect panel;
    HwRect title;
    HwRect line1, line2, hint;
    HwRect input;
    HwRect buttons[3];
    HwFont font;
};

static void ui_layout_modal(HwView v, int mode, int buttons,
                            struct UiModalLayout *ml)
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
    int bw = (pw - 12 * (buttons + 1)) / buttons;
    if (bw > 120) bw = 120;
    if (bw < 32) bw = buttons > 2 ? (pw - 16) / buttons : 32;
    int bh = 18;
    int by = p.y + p.h - bh - 10;
    int side = p.w - 24 >= buttons * bw ? 12 : 4;
    for (int i = 0; i < buttons; i++) {
        HwRect b = { p.x + side + (p.w - 2 * side - bw) * i / (buttons - 1), by,
                     bw, bh };
        ml->buttons[i] = b;
    }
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
    ui_layout_list(ui, v, &list, &lo);
    if (!hw_list_row(&list, ui_row_pos(ui, row), &r)) return 0;
    r = hw_rect_intersect(r, list.rect);
    ui_to_client(v, &r);
    if (out) *out = r;
    return 1;
}

int host_ui_tab_rect(const HostUi *ui, int tab, HostUiRect *out)
{
    if (!ui || !ui->initialized || tab < 0 || tab >= HOST_TAB_COUNT) return 0;
    HwView v = host_pages_view(&ui->pages);
    HwList list = ui->list;
    struct UiListLayout lo;
    const char *labels[HOST_TAB_COUNT];
    ui_layout_list(ui, v, &list, &lo);
    ui_tab_labels(labels);
    HwRect r = hw_rect_intersect(
        hw_tab_rect(ui_tab_strip(ui, &lo, labels), labels, HOST_TAB_COUNT, tab),
        lo.tabs);
    if (r.w <= 0) return 0;
    ui_to_client(v, &r);
    if (out) *out = r;
    return 1;
}

static int ui_modal_button(const HostUi *ui, int mode, int which,
                           HostUiRect *out)
{
    if (!ui || !ui->initialized || !out) return 0;
    int buttons = mode == HOST_UI_MODE_CONFIRM ? ui_confirm_buttons(ui) : 2;
    if (which < 0 || which >= buttons) return 0;
    HwView v = host_pages_view(&ui->pages);
    struct UiModalLayout ml;
    ui_layout_modal(v, mode, buttons, &ml);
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

/* Up from the first row, or Down from the last, reaches the tab strip, so the
 * arrow keys alone can use every tab.  Tab and Shift+Tab switch from any row. */
static int ui_list_key(HostUi *ui, HostUiKey key, HwView view)
{
    struct UiListLayout lo;
    int rows[HOST_UI_ROW_COUNT];
    int n = ui_tab_rows(ui, ui->tab, rows);
    int strip = ui->selected == HOST_UI_ROW_TABS;
    ui_layout_list(ui, view, &ui->list, &lo);
    ui->hover_row = -1;                 /* describe the selected row again */
    if (key == HOST_UI_KEY_TAB || key == HOST_UI_KEY_BACKTAB ||
        (strip && (key == HOST_UI_KEY_LEFT || key == HOST_UI_KEY_RIGHT))) {
        int back = key == HOST_UI_KEY_BACKTAB || key == HOST_UI_KEY_LEFT;
        ui_set_tab(ui, hw_tabs_step(ui->tab, HOST_TAB_COUNT, back ? -1 : 1), strip);
        return HOST_UI_EVENT_HANDLED;
    }
    int pos = ui_row_pos(ui, ui->selected);
    if (strip) {
        if (key == HOST_UI_KEY_ENTER || key == HOST_UI_KEY_SPACE)
            key = HOST_UI_KEY_DOWN;
        pos = key == HOST_UI_KEY_UP ? 0 : -1;   /* wraps to the last row */
    } else if ((key == HOST_UI_KEY_UP && pos == 0) ||
               (key == HOST_UI_KEY_DOWN && pos == n - 1)) {
        ui->selected = HOST_UI_ROW_TABS;
        return HOST_UI_EVENT_HANDLED;
    }
    if (hw_list_key(&ui->list, &pos, key)) {
        ui->selected = rows[pos];
        return HOST_UI_EVENT_HANDLED;
    }
    switch (key) {
        case HOST_UI_KEY_F9:
        case HOST_UI_KEY_ESCAPE:
            return HOST_UI_EVENT_IGNORED;       /* the page stack closes */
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
            case HOST_UI_KEY_BACKTAB:
                ui->confirm_choice = hw_tabs_step(ui->confirm_choice,
                                                  ui_confirm_buttons(ui), -1);
                return HOST_UI_EVENT_HANDLED;
            case HOST_UI_KEY_RIGHT:
            case HOST_UI_KEY_TAB:
                ui->confirm_choice = hw_tabs_step(ui->confirm_choice,
                                                  ui_confirm_buttons(ui), 1);
                return HOST_UI_EVENT_HANDLED;
            case HOST_UI_KEY_ENTER:
            case HOST_UI_KEY_SPACE:
                if (ui->confirm_choice != HOST_UI_CONFIRM_CANCEL)
                    return ui_accept_confirm(ui);
                return ui_cancel_confirm(ui);
            case HOST_UI_KEY_ESCAPE:
            case HOST_UI_KEY_F9:
                return ui_cancel_confirm(ui);
            default:
                return HOST_UI_EVENT_HANDLED;
        }
    }
    return ui_list_key(ui, key, view);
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
    HwItem store[3];
    HwItems items;
    int buttons = ui->mode == HOST_UI_MODE_CONFIRM ? ui_confirm_buttons(ui) : 2;
    ui_layout_modal(view, ui->mode, buttons, &ml);
    if (ui->mode == HOST_UI_MODE_EDIT && hw_field_mouse(&ui->field, ml.input, m)) {
        ui->hover_button = -1;
        return HOST_UI_EVENT_HANDLED;
    }
    hw_items_init(&items, store, 3);
    for (int i = 0; i < buttons; i++) hw_items_add(&items, i, ml.buttons[i], 0);
    int hit = hw_items_hit(&items, m->x, m->y);
    ui->hover_button = hit;
    if (m->type != HW_MOUSE_DOWN || m->button != 0 || hit < 0)
        return HOST_UI_EVENT_HANDLED;
    if (ui->mode == HOST_UI_MODE_EDIT) {
        if (hit == HOST_UI_EDIT_OK) return ui_commit_edit(ui);
        ui_cancel_edit(ui);
        return HOST_UI_EVENT_HANDLED;
    }
    if (hit != HOST_UI_CONFIRM_CANCEL) {
        ui->confirm_choice = hit;
        return ui_accept_confirm(ui);
    }
    return ui_cancel_confirm(ui);
}

static int ui_page_mouse(void *user, const HwMouse *m, HwView view)
{
    HostUi *ui = (HostUi *)user;
    if (ui->mode != HOST_UI_MODE_LIST) return ui_modal_mouse(ui, m, view);
    struct UiListLayout lo;
    const char *labels[HOST_TAB_COUNT];
    int rows[HOST_UI_ROW_COUNT];
    ui_layout_list(ui, view, &ui->list, &lo);
    ui_tab_labels(labels);
    ui->hover_tab = hw_rect_contains(&lo.tabs, m->x, m->y) ?
        hw_tabs_hit(ui_tab_strip(ui, &lo, labels), labels, HOST_TAB_COUNT,
                    m->x, m->y) : -1;
    int scrolled = hw_list_mouse(&ui->list, m);
    int pos = hw_list_hit(&ui->list, m->x, m->y);
    ui_tab_rows(ui, ui->tab, rows);
    int row = pos < 0 ? -1 : rows[pos];
    ui->hover_row = row;
    if (scrolled || m->type != HW_MOUSE_DOWN || m->button != 0)
        return HOST_UI_EVENT_HANDLED;
    if (ui->hover_tab >= 0) {
        if (ui->hover_tab != ui->tab) ui_set_tab(ui, ui->hover_tab, 0);
        return HOST_UI_EVENT_HANDLED;
    }
    if (row < 0) return HOST_UI_EVENT_HANDLED;
    ui->selected = row;
    if (row >= HOST_UI_SET_COUNT) return ui_activate_selected(ui);
    const HostSetting *desc = host_setting(row);
    if (!desc || ui_open_setting_page(ui, row)) return HOST_UI_EVENT_HANDLED;
    if (ui_refuse_change(ui, (HostUiSettingId)row)) return HOST_UI_EVENT_HANDLED;
    if (desc->type == HOST_TYPE_LIST || desc->type == HOST_TYPE_PATH) {
        ui_start_edit(ui, row);
        return HOST_UI_EVENT_HANDLED;
    }
    /* The left third steps back, the rest forward; booleans just toggle. */
    HwRect r;
    hw_list_row(&ui->list, pos, &r);
    int back = desc->type != HOST_TYPE_BOOL && m->x - r.x < r.w / 3;
    return ui_adjust_selected(ui, back ? -1 : 1);
}

/* ---- settings page: rendering ------------------------------------------- */

/* English texts of the action rows. */
#define ACTION(row) [HOST_UI_ROW_##row - HOST_UI_SET_COUNT]
static const struct { const char *key, *label, *note, *help; } g_actions[] = {
    ACTION(RESET_TAB) = { "reset_tab", "Reset this tab", "",
      "Go back to the defaults for this tab, saved or for this session only.  "
      "Settings fixed by the command line or environment stay as they are." },
    ACTION(RESET_ALL) = { "reset_all", "Reset all settings", "",
      "Go back to the defaults on every tab, saved or for this session only.  "
      "Settings fixed by the command line or environment stay as they are.  "
      "Keyboard shortcuts have their own reset." },
    ACTION(RESTART) = { "restart", "Restart game...", "discard unsaved progress",
      "Close the game and start it again with the saved settings.  Unsaved "
      "progress is lost." },
    /* The note is ui_close_keys(). */
    ACTION(CLOSE) = { "close", "Close overlay", "", "Go back to the game." },
    ACTION(TEST_TONE) = { "test_tone", "Play test tone", "",
      "Plays one short tone, so you can check volume, balance and speakers." },
    ACTION(SPEAKER_TONE) = { "speaker_tone_test", "Play speaker tone", "",
      "Plays a short buzz with the speaker tone and level set above, in any "
      "sound mode.  The game itself only uses them in PC speaker mode." },
    ACTION(SHORTCUTS) = { "shortcuts", "Keyboard shortcuts...", "",
      "Change the keys for fullscreen, screenshots and other Lovelock functions.  "
      "They have their own reset." },
};
#undef ACTION

/* "F9 / Esc", with the key that is in use now; without Esc where that only goes
 * back to the menu. */
static const char *ui_close_keys(const HostUi *ui, const char *sep, char *buf,
                                 size_t bufsz)
{
    char key[64] = "F9";
    if (ui->host.close_key) ui->host.close_key(ui->host.user, key, sizeof key);
    if (*key && host_pages_is_open(&ui->pages, HOST_PAGE_HUB))
        snprintf(buf, bufsz, "%s", key);
    else
        snprintf(buf, bufsz, "%s%sEsc", key, *key ? sep : "");
    return buf;
}

static const char *ui_action_text(int row, const char *part)
{
    int i = row - HOST_UI_SET_COUNT;
    char key[64];
    snprintf(key, sizeof key, "settings.%s%s", g_actions[i].key, part);
    return host_text(key, !*part ? g_actions[i].label :
                          !strcmp(part, ".note") ? g_actions[i].note :
                                                   g_actions[i].help);
}

static void ui_build_label(const HostUi *ui, int row, char *out, size_t outsz)
{
    if (row >= HOST_UI_SET_COUNT) {
        snprintf(out, outsz, "%s", ui_action_text(row, ""));
        return;
    }
    const char *tag = "";
    if (ui->s[row].source == HOST_UI_SRC_CLI)
        tag = host_text("settings.tag.cli", " [CLI]");
    else if (ui->s[row].source == HOST_UI_SRC_ENV)
        tag = host_text("settings.tag.env", " [ENV]");
    else if (ui->s[row].session)
        tag = host_text("settings.tag.session", " [session]");
    else if (ui->s[row].pending_restart)
        tag = host_text("settings.tag.restart", " [restart]");
    else if (ui->s[row].source == HOST_UI_SRC_PREFS)
        tag = host_text("settings.tag.saved", " [saved]");
    snprintf(out, outsz, "%s%s", ui_label(host_setting(row)), tag);
}

/* Description, where the value comes from and when a change takes effect. */
static void ui_build_help(const HostUi *ui, int row, char *out, size_t outsz)
{
    out[0] = '\0';
    if (row == HOST_UI_ROW_TABS) {
        snprintf(out, outsz, "%s", host_text("settings.tabs.help",
                 "Left and Right switch tabs, Down goes to the settings."));
        return;
    }
    if (row >= HOST_UI_SET_COUNT) {
        snprintf(out, outsz, "%s", ui_action_text(row, ".help"));
        return;
    }
    const HostSetting *s = host_setting(row);
    char key[64], from[128];
    snprintf(key, sizeof key, "settings.%s.help", s->key);
    const char *help = host_text(key, s->help);
    if (host_ui_setting_locked(ui, (HostUiSettingId)row)) {
        if (ui->s[row].source == HOST_UI_SRC_ENV)
            snprintf(from, sizeof from, "%s", s->env);
        else if (s->cli_value && s->cli_off)
            snprintf(from, sizeof from, "%s / %s", s->cli_value, s->cli_off);
        else if (s->cli_value)
            snprintf(from, sizeof from, "%s", s->cli_value);
        else
            snprintf(from, sizeof from, "%s / %s", s->cli_on, s->cli_off);
        snprintf(out, outsz, "%s\n%s", help,
                 ui->s[row].source == HOST_UI_SRC_ENV ?
                 host_text("settings.source.env",
                           "Fixed for this session by the environment: ") :
                 host_text("settings.source.cli",
                           "Fixed for this session by the command line: "));
        size_t n = strlen(out);
        snprintf(out + n, outsz - n, "%s", from);
        return;
    }
    HostUiSettingState def;
    char def_text[256];
    ui_default_state(row, &def);
    ui_value_text(row, &def, def_text, sizeof def_text);
    const char *source = ui->s[row].session ?
             host_text("settings.source.session", "This session only.") :
             ui->s[row].source == HOST_UI_SRC_PREFS ?
             host_text("settings.source.prefs", "From your settings file.") :
             host_text("settings.source.default", "Using the default.");
    const char *when = ui->safe_mode && s->restart_required ?
             host_text("settings.when.safe", "Fixed in safe mode.") :
             !s->restart_required ?
             host_text("settings.when.live", "Changes apply at once.") :
             ui->s[row].pending_restart ?
             host_text("settings.when.pending", "Waiting for Restart game.") :
             host_text("settings.when.restart", "Needs Restart game.");
    char state[512];
    snprintf(state, sizeof state, "%s%s.  %s",
             host_text("settings.default_is", "Default: "), def_text, when);
    /* A long translation: the default shows by itself that it is in use. */
    if (ui->s[row].source == HOST_UI_SRC_DEFAULT && !ui->s[row].session &&
        hw_text_cols(source) + 2 + hw_text_cols(state) > 68)       /* one line */
        snprintf(out, outsz, "%s\n%s", help, state);
    else if (!s->restart_required && hw_text_cols(source) + 2 + hw_text_cols(state) > 68)
        snprintf(out, outsz, "%s\n%s  %s%s", help, source,
                 host_text("settings.default_is", "Default: "), def_text);
    else
        snprintf(out, outsz, "%s\n%s  %s", help, source, state);
    if (row == HOST_UI_SET_MUTE && ui_silent_source(ui)) {
        size_t n = strlen(out);
        snprintf(out + n, outsz - n, "\n%s", ui_silent_text(ui_silent_source(ui)));
    }
    if (s->type == HOST_TYPE_PATH && ui->s[row].text[0]) {
        /* The row cuts long paths short. */
        size_t n = strlen(out);
        snprintf(out + n, outsz - n, "\n%s", row == HOST_UI_SET_AUDIO_DEVICE ?
                 audio_output_text_name(ui->s[row].text) : ui->s[row].text);
    }
}

/* ---- level meters -------------------------------------------------------- */

void host_ui_update_meters(HostUi *ui)
{
    AudioMeters m;
    if (!ui || !ui->initialized || !ui->host.meters) return;
    if (ui->still || !host_pages_is_top(&ui->pages, HOST_UI_PAGE_SETTINGS) ||
        ui->mode != HOST_UI_MODE_LIST || ui->tab != HOST_TAB_AUDIO) {
        ui->meters_live = 0;
        return;
    }
    memset(&m, 0, sizeof m);
    ui->host.meters(ui->host.user, &m);
    if (!ui->meters_live) {     /* clipping while nobody looked is old news */
        ui->meters_live = 1;
        ui->meters.clipped = m.clipped;
    }
    int hold = m.clipped != ui->meters.clipped ? 20 :
               ui->clip_hold ? ui->clip_hold - 1 : 0;
    if (hold == ui->clip_hold && !memcmp(&m, &ui->meters, sizeof m)) return;
    ui->meters = m;
    ui->clip_hold = hold;
    host_pages_invalidate(&ui->pages);
}

void host_ui_set_still(HostUi *ui, int on)
{
    if (ui->still == on) return;
    ui->still = on;
    host_pages_invalidate(&ui->pages);
}

/* Bar length for a peak: 6 dB per eighth of the width, full at 0 dBFS. */
static int ui_level_px(int peak, int w)
{
    int eighths = 7;
    if (peak > 32767) return w;
    while (peak > 0 && peak < 16384 && eighths > 0) { peak *= 2; eighths--; }
    if (peak < 16384) return 0;
    return (eighths * 16384 + (peak - 16384)) * w / (8 * 16384);
}

/* The meter that belongs to a row, drawn in r. */
static void ui_draw_meter(const HostUi *ui, HwCtx *c, int row, HwRect r)
{
    const AudioMeters *m = &ui->meters;
    HwColor col = HW_COL_TEXT_OK;
    int len[2], bars = 1;
    if (row == HOST_UI_SET_VOLUME) {
        bars = 2;
        len[0] = ui_level_px(m->left, r.w);
        len[1] = ui_level_px(m->right, r.w);
        if (ui->clip_hold) col = HW_COL_TEXT_ERROR;
    } else if (row >= HOST_UI_SET_GAIN_SPEAKER && row <= HOST_UI_SET_GAIN_TANDY) {
        len[0] = ui_level_px(m->source[row - HOST_UI_SET_GAIN_SPEAKER], r.w);
    } else if (row == HOST_UI_SET_LIMITER) {
        /* An idle limiter, or one never polled, shows nothing. */
        len[0] = m->limiter_percent > 0 ? (100 - m->limiter_percent) * r.w / 100 : 0;
        col = HW_COL_TEXT_WARN;
    } else {
        return;
    }
    int h = (r.h - (bars - 1)) / bars;
    for (int i = 0; i < bars; i++) {
        HwRect bar = { r.x, r.y + i * (h + 1), r.w, h };
        hw_fill(c, bar, hw_color(c, HW_COL_SCROLL_TRACK));
        bar.w = len[i];
        if (bar.w > 0) hw_fill(c, bar, hw_color(c, col));
    }
}

/* What kind of control a row is, for speech. */
static const char *ui_role(int row)
{
    if (row >= HOST_UI_SET_COUNT) return host_text("speech.button", "button");
    switch (host_setting(row)->type) {
        case HOST_TYPE_BOOL: return host_text("speech.switch", "switch");
        case HOST_TYPE_ENUM: return host_text("speech.choice", "choice");
        case HOST_TYPE_INT:  return host_text("speech.number", "number");
        default:             return host_text("speech.edit", "edit");
    }
}

/* The game's 16 colors above those of the chosen set. */
static void ui_draw_palette(const HostUi *ui, HwCtx *c, HwRect r)
{
    const uint32_t *was = host_palette_colors(HOST_PALETTE_ORIGINAL);
    const uint32_t *now = host_palette_colors(ui->s[HOST_UI_SET_PALETTE].i);
    int w = r.w / 16 < 10 ? r.w / 16 : 10, h = r.h / 2;
    if (w < 3 || h < 2) return;
    for (int i = 0; i < 16; i++) {
        HwRect box = { r.x + r.w - (16 - i) * w, r.y, w, h };
        hw_fill(c, box, 0xFF000000u | was[i]);
        box.y += h;
        box.h = r.h - h;
        hw_fill(c, box, 0xFF000000u | now[i]);
    }
}

static void ui_render_list(HostUi *ui, HwCtx *c)
{
    struct UiListLayout lo;
    int rows[HOST_UI_ROW_COUNT];
    int n = ui_tab_rows(ui, ui->tab, rows);
    ui_layout_list(ui, c->view, &ui->list, &lo);
    hw_panel(c, lo.panel);
    int title_cols = lo.title.w / HW_FONT_W;
    int used = hw_text(c, lo.title.x, lo.title.y, lo.font,
                       ui->safe_mode ?
                       host_text("settings.title.safe",
                                 "Lovelock Settings (safe mode)") :
                       host_text("settings.title", "Lovelock Settings"),
                       title_cols, hw_color(c, HW_COL_TITLE));
    if (host_ui_restart_needed(ui)) {
        const char *msg = host_text("settings.restart_needed", "restart needed");
        int cols = hw_text_cols(msg);
        if (used + 1 + cols <= title_cols)
            hw_text(c, lo.title.x + lo.title.w - cols * HW_FONT_W, lo.title.y,
                    lo.font, msg, -1, hw_color(c, HW_COL_TEXT_WARN));
    }

    const char *tab_labels[HOST_TAB_COUNT];
    ui_tab_labels(tab_labels);
    hw_clip_push(c, lo.tabs);
    hw_tabs_draw(c, ui_tab_strip(ui, &lo, tab_labels), tab_labels, HOST_TAB_COUNT,
                 ui->tab, ui->hover_tab,
                 ui->selected == HOST_UI_ROW_TABS ? HW_FOCUSED : 0);
    hw_clip_pop(c);

    char labels[HOST_UI_ROW_COUNT][96];
    int label_cols = 8;
    for (int i = 0; i < n; i++) {
        ui_build_label(ui, rows[i], labels[i], sizeof labels[i]);
        int cols = hw_text_cols(labels[i]);
        if (cols > label_cols) label_cols = cols;
    }
    HwRect row0 = { 0, 0, 0, 0 };
    hw_list_row(&ui->list, 0, &row0);
    int total = (row0.w - 8) / HW_FONT_W;
    if (label_cols > 32) label_cols = 32;
    if (label_cols > total * 6 / 10) {      /* more only if the values are short */
        int longest = 0;
        for (int i = 0; i < n; i++) {
            char val[1024];
            if (rows[i] >= HOST_UI_SET_COUNT) continue;
            host_ui_setting_value_text(ui, (HostUiSettingId)rows[i], val, sizeof val);
            int cols = hw_text_cols(val);
            if (cols > longest) longest = cols;
        }
        int room = total - 1 - longest, least = total * 6 / 10;
        if (label_cols > room) label_cols = room > least ? room : least;
    }
    int value_cols = total - label_cols - 1;
    HwFont font = hw_font_for_height(ui->list.row_h - 1);

    hw_clip_push(c, ui->list.rect);
    for (int i = 0; i < n; i++) {
        HwRect r;
        int row = rows[i];
        if (!hw_list_row(&ui->list, i, &r)) continue;
        int sel = row == ui->selected;
        int action = row >= HOST_UI_SET_COUNT;
        int locked = !action &&
            (host_ui_setting_locked(ui, (HostUiSettingId)row) ||
             (ui->safe_mode && host_setting(row)->restart_required));
        hw_list_draw_row(c, r, (sel ? HW_SELECTED : 0) | (locked ? HW_DISABLED : 0) |
                               (row == ui->hover_row ? HW_HOVERED : 0));
        HwColor lc = HW_COL_TEXT, vc = HW_COL_TEXT_VALUE;
        if (action) {
            lc = HW_COL_TEXT_ACTION;
            vc = HW_COL_TEXT_MUTED;
        } else if (!locked && ui->s[row].pending_restart) {
            vc = HW_COL_TEXT_WARN;
        }
        if (sel) lc = HW_COL_TEXT_SELECTED;
        if (sel && vc == HW_COL_TEXT_MUTED) vc = HW_COL_TEXT_SELECTED_DISABLED;
        if (locked)
            lc = vc = sel ? HW_COL_TEXT_SELECTED_DISABLED : HW_COL_TEXT_DISABLED;
        int ty = r.y + (r.h - (int)font) / 2;
        hw_text(c, r.x + 4, ty, font, labels[i], label_cols, hw_color(c, lc));
        hw_say(c, HW_SAY_DETAIL, ui_role(row));
        char val[1024];
        if (row == HOST_UI_ROW_CLOSE)
            ui_close_keys(ui, " / ", val, sizeof val);
        else if (action)
            snprintf(val, sizeof val, "%s", ui_action_text(row, ".note"));
        else
            host_ui_setting_value_text(ui, (HostUiSettingId)row, val, sizeof val);
        unsigned silent = row == HOST_UI_SET_MUTE ? ui_silent_source(ui) : 0;
        if (silent) {
            size_t used = strlen(val);
            snprintf(val + used, sizeof val - used, "%s",
                     silent == AUDIO_MUTE_MINIMIZED ?
                     host_text("settings.mute.minimized", " (silent: minimized)") :
                     host_text("settings.mute.focus", " (silent: not active)"));
            if (!sel && !locked) vc = HW_COL_TEXT_WARN;
        }
        int cols = hw_text_cols(val);
        if (cols > value_cols) cols = value_cols;
        if (cols > 0)
            hw_text(c, r.x + r.w - 4 - cols * HW_FONT_W, ty, font, val,
                    value_cols, hw_color(c, vc));
        if (row == HOST_UI_SET_PALETTE) {
            int left = r.x + 4 + (hw_text_cols(labels[i]) + 1) * HW_FONT_W;
            HwRect bar = { left, r.y + 2,       /* clear of "high-contrast" */
                           r.x + r.w - 4 - 14 * HW_FONT_W - left, r.h - 4 };
            ui_draw_palette(ui, c, bar);
        }
        if (ui->host.meters && !ui->still && !action) {
            int left = r.x + 4 + (label_cols + 1) * HW_FONT_W;
            int right = r.x + r.w - 4 - 6 * HW_FONT_W;  /* clear of "false" */
            HwRect bar = { left, r.y + 3, right - left, r.h - 6 };
            if (bar.w > 120) { bar.x = right - 120; bar.w = 120; }
            if (bar.w >= 16 && bar.h >= 3) ui_draw_meter(ui, c, row, bar);
        }
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &ui->list);

    /* A message that is too long for the last line takes the help's place. */
    int foot_cols = lo.footer.w / HW_FONT_W;
    int in_help = lo.help.h > 0 && lo.font == HW_FONT_8 &&
                  hw_text_cols(ui->status) > foot_cols;
    HwColor foot_col = !ui->status[0] ? HW_COL_TEXT_MUTED :
                       ui->status_is_error ? HW_COL_TEXT_ERROR : HW_COL_TEXT_OK;
    if (lo.help.h > 0) {
        char help[640];
        HwRect line = { lo.help.x, lo.help.y, lo.help.w, 1 };
        HwRect body = { lo.help.x, lo.help.y + 4, lo.help.w, lo.help.h - 4 };
        hw_fill(c, line, hw_color(c, HW_COL_PANEL_BORDER));
        ui_build_help(ui, ui->hover_row >= 0 ? ui->hover_row : ui->selected,
                      help, sizeof help);
        hw_text_lines(c, body, lo.font, in_help ? ui->status : help,
                      lo.font == HW_FONT_8 ? 1 : 2,
                      hw_color(c, in_help ? foot_col : HW_COL_TEXT));
    }

    char hint[160], keys[80];
    ui_close_keys(ui, "/", keys, sizeof keys);
    snprintf(hint, sizeof hint, host_text("settings.hint", "Tab next tab  "
             "Up/Down select  Left/Right change  %s close"), keys);
    if (hw_text_cols(hint) > foot_cols)
        snprintf(hint, sizeof hint, host_text("settings.hint.short",
                 "Tab tabs  Left/Right change  %s"), keys);
    const char *foot = ui->status[0] && !in_help ? ui->status : hint;
    hw_text(c, lo.footer.x, lo.footer.y, lo.font, foot,
            foot_cols, hw_color(c, in_help ? HW_COL_TEXT_MUTED : foot_col));
}

static void ui_render_modal(HostUi *ui, HwCtx *c)
{
    struct UiModalLayout ml;
    int confirm = ui->mode == HOST_UI_MODE_CONFIRM;
    int buttons = confirm ? ui_confirm_buttons(ui) : 2;
    ui_layout_modal(c->view, ui->mode, buttons, &ml);
    hw_panel(c, ml.panel);
    const char *names[3];
    const char *hint;
    HwColor hint_col = HW_COL_TEXT_MUTED;
    char title[128];
    int cols = ml.title.w / HW_FONT_W;
    if (confirm) {
        const char *warn, *ask;
        char kept[64];
        if (ui->confirm_row == HOST_UI_ROW_RESTART) {
            snprintf(title, sizeof title, "%s",
                     host_text("settings.confirm.title", "Restart game?"));
            warn = host_text("settings.confirm.warning",
                             "Unsaved progress will be lost.");
            ask = ui->safe_mode && !ui->safe_mode_done ?
                host_text("settings.confirm.question_safe",
                          "Restart in safe mode again?") :
                host_text("settings.confirm.question",
                          "Restart with saved settings?");
            names[1] = host_text("settings.confirm.restart", "Restart");
            hint = host_text("settings.confirm.hint",
                             "Left/Right choose  Enter confirm  Esc cancel");
        } else {
            int n, locked, hidden, tab = ui_reset_tab(ui);
            ui_reset_count(ui, tab, &n, &locked, &hidden);
            if (tab < 0)
                snprintf(title, sizeof title, "%s",
                         host_text("settings.confirm.reset_all",
                                   "Reset all settings?"));
            else
                snprintf(title, sizeof title,
                         host_text("settings.confirm.reset_tab",
                                   "Reset %s settings?"), ui_tab_label(tab));
            warn = host_text("settings.confirm.reset_warning",
                             "Saving removes old values for good.");
            snprintf(kept, sizeof kept, locked ?
                     host_text("settings.confirm.reset_kept",
                               "To reset: %d.  Fixed by CLI/env, kept: %d.") :
                     host_text("settings.confirm.reset_count", "To reset: %d."),
                     n, locked);
            ask = n || !hidden ? kept :
                  host_text("settings.confirm.reset_window",
                            "Forgets where the window was.");
            names[1] = host_text("settings.confirm.reset_save", "Save reset");
            names[2] = host_text("settings.confirm.reset_session", "Don't save");
            hint = host_text("settings.confirm.reset_hint",
                             "Don't save: only until the game closes.\n"
                             "Left/Right choose  Enter confirm  Esc cancel");
        }
        hw_text(c, ml.line1.x, ml.line1.y, ml.font, warn,
                ml.line1.w / HW_FONT_W, hw_color(c, HW_COL_TEXT_WARN));
        hw_text(c, ml.line2.x, ml.line2.y, ml.font, ask,
                ml.line2.w / HW_FONT_W, hw_color(c, HW_COL_TEXT));
        names[0] = host_text("settings.confirm.cancel", "Cancel");
    } else {
        const HostSetting *desc = host_setting(ui->edit_setting);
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
    for (int i = 0; i < buttons; i++)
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
        return host_pages_open(&ui->pages, host_pages_has(&ui->pages, HOST_PAGE_HUB) ?
                               HOST_PAGE_HUB : HOST_UI_PAGE_SETTINGS);
    return host_pages_key(&ui->pages, key, mods);
}

int host_ui_ask_restart(HostUi *ui)
{
    if (!ui || !ui->initialized) return HOST_UI_EVENT_IGNORED;
    int r = host_pages_open(&ui->pages, HOST_UI_PAGE_SETTINGS);
    if (!(r & HOST_UI_EVENT_OPENED)) return r;
    ui_open_confirm(ui, HOST_UI_ROW_RESTART);
    ui->confirm_only = 1;
    return r;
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
