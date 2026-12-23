/* Remember where the game window was; see window_state.h. */
#include "window_state.h"
#include "host_dpi.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Far beyond any real desktop, small enough that sums cannot overflow. */
#define COORD_MAX 1000000

void window_monitor_set_name(char out[WINDOW_MONITOR_NAME_MAX], const char *name)
{
    size_t n = 0;
    if (!name) name = "";
    while (*name == ' ') name++;
    for (; name[n] && n + 1 < WINDOW_MONITOR_NAME_MAX; n++)
        out[n] = name[n] >= ' ' && name[n] <= '~' ? name[n] : '?';
    while (n > 0 && out[n - 1] == ' ') n--;     /* prefs values are trimmed */
    out[n] = '\0';
}

/* ---- text ---------------------------------------------------------------- */

int window_state_format(const WindowState *s, char *out, size_t outsz)
{
    char dpi[16] = "";
    if (s->dpi > 0) snprintf(dpi, sizeof dpi, "dpi=%d ", s->dpi);
    int n = snprintf(out, outsz,
                     "at=%d,%d size=%dx%d max=%d full=%d screen=%d,%d,%d,%d "
                     "mode=%dx%d set=%s/%d %sname=%s",
                     s->client.x, s->client.y, s->client.w, s->client.h,
                     s->maximized != 0, s->fullscreen != 0,
                     s->monitor.x, s->monitor.y, s->monitor.w, s->monitor.h,
                     s->native_w, s->native_h, s->set_size,
                     s->set_fullscreen != 0, dpi, s->monitor_name);
    return n > 0 && (size_t)n < outsz;
}

/* "12,-5" with seps "," into v[]; the whole text must match. */
static int numbers(const char *text, const char *seps, int *v)
{
    for (size_t i = 0;; i++) {
        char *end;
        if (*text != '-' && (*text < '0' || *text > '9')) return 0;
        errno = 0;
        long n = strtol(text, &end, 10);
        if (end == text || errno || n < -COORD_MAX || n > COORD_MAX) return 0;
        v[i] = (int)n;
        if (*end != seps[i]) return 0;
        if (!seps[i]) return 1;
        text = end + 1;
    }
}

static int flag(const char *text, int *v)
{
    return numbers(text, "", v) && (*v == 0 || *v == 1);
}

static int in_range(int v, int lo, int hi) { return v >= lo && v <= hi; }

static int plausible_size(int w, int h)
{
    return in_range(w, WINDOW_CLIENT_MIN, WINDOW_CLIENT_MAX) &&
           in_range(h, WINDOW_CLIENT_MIN, WINDOW_CLIENT_MAX);
}

int window_state_parse(const char *text, WindowState *s)
{
    enum { AT = 1, SIZE = 2, MAX = 4, FULL = 8, SCREEN = 16, MODE = 32,
           SET = 64, NAME = 128, ALL = 255, DPI = 256 };
    char buf[WINDOW_STATE_TEXT_MAX];
    int seen = 0, ok = 1, v[4];
    memset(s, 0, sizeof *s);
    if (!text || strlen(text) >= sizeof buf) return 0;
    strcpy(buf, text);
    for (char *p = buf; ok && *p;) {
        char *end, *val;
        int bit = 0;
        if (*p == ' ') { p++; continue; }
        if (!strncmp(p, "name=", 5)) {          /* the rest of the line */
            window_monitor_set_name(s->monitor_name, p + 5);
            seen |= NAME;
            break;
        }
        end = p + strcspn(p, " ");
        if (*end) *end++ = '\0';
        val = strchr(p, '=');
        if (!val) { ok = 0; break; }
        *val++ = '\0';
        if (!strcmp(p, "at")) {
            bit = AT;
            ok = numbers(val, ",", v);
            if (ok) { s->client.x = v[0]; s->client.y = v[1]; }
        } else if (!strcmp(p, "size")) {
            bit = SIZE;
            ok = numbers(val, "x", v) &&
                 (plausible_size(v[0], v[1]) || (v[0] == 0 && v[1] == 0));
            if (ok) { s->client.w = v[0]; s->client.h = v[1]; }
        } else if (!strcmp(p, "max")) {
            bit = MAX;
            ok = flag(val, &s->maximized);
        } else if (!strcmp(p, "full")) {
            bit = FULL;
            ok = flag(val, &s->fullscreen);
        } else if (!strcmp(p, "screen")) {
            bit = SCREEN;
            ok = numbers(val, ",,,", v) && v[2] > 0 && v[3] > 0;
            if (ok) {
                WinRect r = { v[0], v[1], v[2], v[3] };
                s->monitor = r;
            }
        } else if (!strcmp(p, "mode")) {
            bit = MODE;
            ok = numbers(val, "x", v) && v[0] > 0 && v[1] > 0;
            if (ok) { s->native_w = v[0]; s->native_h = v[1]; }
        } else if (!strcmp(p, "set")) {
            char *slash = strchr(val, '/');
            bit = SET;
            ok = slash && slash > val &&
                 (size_t)(slash - val) < sizeof s->set_size &&
                 flag(slash + 1, &s->set_fullscreen);
            if (ok) memcpy(s->set_size, val, (size_t)(slash - val));
        } else if (!strcmp(p, "dpi")) {
            bit = DPI;
            ok = numbers(val, "", v) && in_range(v[0], 48, 480);
            if (ok) s->dpi = v[0];
        }                       /* other words: written by a newer version */
        if (seen & bit) ok = 0;
        seen |= bit;
        p = end;
    }
    if (ok && (seen & ALL) == ALL) return 1;
    memset(s, 0, sizeof *s);
    return 0;
}

int window_state_enabled(int remember, int headless, int safe_mode)
{
    return remember && !headless && !safe_mode;
}

/* ---- restore ------------------------------------------------------------- */

static int same_rect(WinRect a, WinRect b)
{
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

static long long overlap(WinRect a, WinRect b)
{
    int x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
    int x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w;
    int y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
    return x1 > x0 && y1 > y0 ? (long long)(x1 - x0) * (y1 - y0) : 0;
}

static int most_overlapped(const WindowRestoreInput *in, WinRect r)
{
    int best = -1;
    long long most = 0;
    for (int i = 0; i < in->monitor_count; i++) {
        long long a = overlap(in->monitors[i].bounds, r);
        if (a > most) { most = a; best = i; }
    }
    return best;
}

/* The monitor the window (c) was on, or the best stand-in.  *moved is set when
 * it is that monitor at another place, so the window should move with it. */
static int find_monitor(const WindowRestoreInput *in, WinRect c, int *moved)
{
    const WindowState *s = in->saved;
    int by_bounds = -1, by_name = -1, names = 0, primary = 0;
    *moved = 0;
    for (int i = 0; i < in->monitor_count; i++) {
        const WindowMonitor *m = &in->monitors[i];
        int name = s->monitor_name[0] && !strcmp(m->name, s->monitor_name);
        int bounds = same_rect(m->bounds, s->monitor);
        if (name && bounds) return i;
        if (bounds) by_bounds = i;
        if (name) { by_name = i; names++; }
        if (m->primary) primary = i;
    }
    /* Two equal monitors can share a name; then it says nothing.  The backends
     * also name monitors differently, so equal bounds are good enough. */
    if (by_bounds >= 0) return by_bounds;
    if (names == 1) { *moved = 1; return by_name; }
    int i = most_overlapped(in, c);
    return i >= 0 ? i : primary;
}

static int clamp(int v, int lo, int hi)
{
    if (v > hi) v = hi;
    return v < lo ? lo : v;                     /* lo wins if they cross */
}

/* Title bar and client area.  Side and bottom borders do not count: Windows
 * lets snapped windows overhang by them, and they would creep every launch. */
static WinRect with_title(WinRect c, int title_h)
{
    c.y -= title_h;
    c.h += title_h;
    return c;
}

static void place(const WindowRestoreInput *in, int keep_size,
                  WindowRestorePlan *plan)
{
    const WindowState *s = in->saved;
    int moved;
    WinRect c = s->client;
    if (!keep_size) { c.w = in->default_w; c.h = in->default_h; }
    int mi = find_monitor(in, c, &moved);
    const WindowMonitor *m = &in->monitors[mi];
    int title = m->title_h > 0 ? m->title_h : in->title_h > 0 ? in->title_h : 0;
    if (keep_size)
        host_dpi_resize(&c.w, &c.h, in->scale, s->dpi, m->dpi, in->points);
    if (moved) {
        c.x += m->bounds.x - s->monitor.x;
        c.y += m->bounds.y - s->monitor.y;
    }

    /* A window across two monitors stays there if all of it is visible. */
    WinRect outer = with_title(c, title);
    long long visible = 0;
    for (int i = 0; i < in->monitor_count; i++)
        visible += overlap(in->monitors[i].work, outer);
    if (visible < (long long)outer.w * outer.h || most_overlapped(in, c) != mi) {
        WinRect w = m->work.w > 0 && m->work.h > 0 ? m->work : m->bounds;
        /* The first launch does not shrink the default size either, and a
         * picture of 697 rows instead of 700 would look uneven. */
        int by_default = c.w == in->default_w && c.h == in->default_h;
        if (!in->cli_size && !by_default) {
            c.w = clamp(c.w, 1, w.w);
            c.h = clamp(c.h, 1, w.h - title);
        }
        c.x = clamp(c.x, w.x, w.x + w.w - c.w);
        c.y = clamp(c.y, w.y + title, w.y + w.h - c.h);
    }
    plan->placed = 1;
    plan->client = c;
    plan->monitor = mi;
    plan->sized = keep_size;
    plan->dpi = m->dpi ? m->dpi : keep_size ? s->dpi : 0;
}

int window_restore_monitor(const WindowRestoreInput *in)
{
    int moved;
    if (!in->monitors || in->monitor_count <= 0) return -1;
    if (in->saved && window_state_enabled(in->remember, in->headless, in->safe_mode))
        return find_monitor(in, in->saved->client, &moved);
    for (int i = 0; i < in->monitor_count; i++)
        if (in->monitors[i].primary) return i;
    return 0;
}

void window_restore_decide(const WindowRestoreInput *in, WindowRestorePlan *plan)
{
    const WindowState *s = in->saved;
    memset(plan, 0, sizeof *plan);
    plan->monitor = -1;
    plan->fullscreen = in->safe_mode ? 0 : in->set_fullscreen != 0;
    if (s && window_state_enabled(in->remember, in->headless, in->safe_mode)) {
        int same_set = in->set_size && !strcmp(s->set_size, in->set_size);
        int keep_size = same_set && !in->cli_size && s->client.w > 0;
        plan->have_keep = 1;
        plan->keep = *s;
        if (!same_set)
            plan->keep.client.w = plan->keep.client.h = plan->keep.maximized = 0;
        if ((s->set_fullscreen != 0) == (in->set_fullscreen != 0))
            plan->fullscreen = s->fullscreen;
        if (in->monitors && in->monitor_count > 0) {
            place(in, keep_size, plan);
            plan->maximized = same_set && !in->cli_size && s->maximized;
        }
    }
    plan->keep.fullscreen = plan->fullscreen;
    plan->one_off_size = in->cli_size != 0;
    plan->one_off = in->cli_size || in->cli_fullscreen >= 0;
    if (in->cli_fullscreen >= 0) plan->fullscreen = in->cli_fullscreen != 0;
}

/* ---- tracking ------------------------------------------------------------ */

void window_tracker_init(WindowTracker *t, const WindowRestorePlan *plan)
{
    memset(t, 0, sizeof *t);
    t->one_off = plan->one_off;
    t->one_off_size = plan->one_off_size;
    t->have_keep = plan->have_keep;
    t->keep = plan->keep;
    t->touched_pos = t->touched_size = t->touched_max = t->touched_full =
        !plan->one_off;
    t->base_max = plan->maximized;
    t->base_full = plan->fullscreen;
    if (!plan->placed) return;
    t->state = plan->keep;
    t->state.client = plan->client;
    t->state.maximized = plan->maximized;
    t->state.dpi = plan->dpi;
    t->have_client = 1;
    if (plan->sized) {
        t->mode_pending = 1;
        t->mode_client_w = plan->client.w;
        t->mode_client_h = plan->client.h;
        t->mode_native_w = plan->keep.native_w;
        t->mode_native_h = plan->keep.native_h;
    }
}

/* Startup passes through other states before it reaches the planned one, so a
 * change only counts once the planned value has been seen. */
static void touch_flag(int now, int *base, int *armed, int *touched)
{
    if (*base < 0) *base = now;         /* after window_tracker_forget() */
    if (now == *base) *armed = 1;
    else if (*armed) *touched = 1;
}

void window_tracker_observe(WindowTracker *t, const WindowObservation *o)
{
    WindowState *s = &t->state;
    s->fullscreen = o->fullscreen != 0;
    touch_flag(s->fullscreen, &t->base_full, &t->armed_full, &t->touched_full);
    if (o->native_w > 0 && o->native_h > 0) {
        s->native_w = o->native_w;
        s->native_h = o->native_h;
    }
    if (o->minimized) return;   /* its rectangle and monitor mean nothing */
    if (o->monitor.w > 0 && o->monitor.h > 0) {
        s->monitor = o->monitor;
        window_monitor_set_name(s->monitor_name, o->monitor_name);
        t->seen = 1;
        if (o->settling || !t->have_base) t->base_monitor = o->monitor;
        else if (!same_rect(o->monitor, t->base_monitor)) t->touched_pos = 1;
    }
    if (o->fullscreen) return;  /* keep what the window returns to */
    s->maximized = o->maximized != 0;
    touch_flag(s->maximized, &t->base_max, &t->armed_max, &t->touched_max);
    if (!plausible_size(o->client.w, o->client.h)) return;
    if (o->maximized) {
        if (t->undo && o->client.w == s->client.w &&
            o->client.h == s->client.h) {
            s->client = t->undo_client;
            t->base_client = t->undo_base;
            t->have_base = t->undo_have_base;
            t->touched_pos = t->undo_pos;
            t->touched_size = t->undo_size;
        }
        t->undo = 0;
        t->max_w = o->client.w;
        t->max_h = o->client.h;
        return;
    }
    t->undo = t->have_client && (o->client.w != s->client.w ||
                                 o->client.h != s->client.h);
    t->undo_client = s->client;
    t->undo_base = t->base_client;
    t->undo_have_base = t->have_base;
    t->undo_pos = t->touched_pos;
    t->undo_size = t->touched_size;
    s->client = o->client;
    if (o->dpi > 0) s->dpi = o->dpi;
    t->have_client = 1;
    if (o->settling || !t->have_base) {
        t->base_client = o->client;
        t->have_base = 1;
        return;
    }
    if (o->client.x != t->base_client.x || o->client.y != t->base_client.y)
        t->touched_pos = 1;
    if (o->client.w != t->base_client.w || o->client.h != t->base_client.h) {
        t->touched_size = 1;
        t->size_by_settings = 0;
    }
}

void window_tracker_set_size(WindowTracker *t, int w, int h, int by_player)
{
    if (!plausible_size(w, h)) return;
    t->state.client.w = t->base_client.w = w;
    t->state.client.h = t->base_client.h = h;
    if (by_player) {
        t->touched_size = 1;
        t->size_by_settings = t->one_off_size;
    }
}

void window_tracker_set_dpi(WindowTracker *t, int w, int h, int dpi)
{
    window_tracker_set_size(t, w, h, 0);
    t->state.dpi = dpi;
}

void window_tracker_forget(WindowTracker *t)
{
    memset(&t->keep, 0, sizeof t->keep);
    t->have_keep = t->have_base = t->mode_pending = t->size_by_settings = 0;
    t->one_off = t->one_off_size = 1;
    t->touched_pos = t->touched_size = t->touched_max = t->touched_full = 0;
    /* The reset itself may have just left fullscreen, so the last look at the
     * window can be out of date: compare with the next one. */
    t->base_max = t->base_full = -1;
    t->armed_max = t->armed_full = 0;
}

int window_tracker_state(const WindowTracker *t, const char *set_size,
                         int set_fullscreen, WindowState *out)
{
    const WindowState *k = &t->keep;
    if (!t->seen || !t->have_client) return 0;
    if (!t->touched_pos && !t->touched_size && !t->touched_max &&
        !t->touched_full)
        return 0;
    *out = t->state;
    if (!t->touched_full) out->fullscreen = k->fullscreen;
    if (!t->touched_max) out->maximized = k->maximized;
    if (!t->touched_pos && t->have_keep) {
        out->client.x = k->client.x;
        out->client.y = k->client.y;
        out->monitor = k->monitor;
        memcpy(out->monitor_name, k->monitor_name, sizeof out->monitor_name);
    }
    if (!t->touched_size) {
        if (t->have_keep) {
            out->client.w = k->client.w;
            out->client.h = k->client.h;
            out->native_w = k->native_w;
            out->native_h = k->native_h;
            out->dpi = k->dpi;
        } else if (t->one_off_size) {
            out->client.w = out->client.h = 0;
        }
    } else if (t->size_by_settings) {
        out->client.w = out->client.h = 0;
    }
    snprintf(out->set_size, sizeof out->set_size, "%s", set_size);
    out->set_fullscreen = set_fullscreen != 0;
    return 1;
}

int window_tracker_mode_size(WindowTracker *t, int native_w, int native_h,
                             int *w, int *h)
{
    if (!t->mode_pending || native_w != t->mode_native_w ||
        native_h != t->mode_native_h)
        return 0;
    t->mode_pending = 0;
    *w = t->mode_client_w;
    *h = t->mode_client_h;
    if (t->state.maximized && !t->state.fullscreen && t->max_w > 0) {
        *w = t->max_w;          /* stay maximized */
        *h = t->max_h;
    }
    return 1;
}
