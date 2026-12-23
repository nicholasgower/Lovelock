/* host_pages.c - overlay page registry.  See host_pages.h. */
#include "host_pages.h"
#include <string.h>

static int pages_find(const HostPages *p, const char *id)
{
    for (int i = 0; id && i < p->count; i++)
        if (!strcmp(p->page[i].def->id, id)) return i;
    return -1;
}

static int pages_stack_pos(const HostPages *p, int page)
{
    for (int i = 0; i < p->stack_n; i++)
        if (p->stack[i] == page) return i;
    return -1;
}

static int pages_is_modal(const HostPages *p, int page)
{
    return p->page[page].def->layer == HOST_PAGE_MODAL;
}

/* Registry index of the topmost open modal page, or -1. */
static int pages_top_modal(const HostPages *p)
{
    for (int i = p->stack_n - 1; i >= 0; i--)
        if (pages_is_modal(p, p->stack[i])) return p->stack[i];
    return -1;
}

void host_pages_init(HostPages *p, const HostPagesHost *host)
{
    memset(p, 0, sizeof *p);
    if (host) p->host = *host;
    p->theme = hw_theme_default();
    p->client_w = 640;
    p->client_h = 350;
    p->last_x = p->last_y = -1;
    p->dirty = 1;
}

int host_pages_register(HostPages *p, const HostPageDef *def, void *user)
{
    if (!def || !def->id || !*def->id || p->count >= HOST_PAGES_MAX ||
        pages_find(p, def->id) >= 0) return -1;
    p->page[p->count].def = def;
    p->page[p->count].user = user;
    p->count++;
    return 0;
}

int host_pages_open(HostPages *p, const char *id)
{
    int page = pages_find(p, id);
    if (page < 0) return HOST_UI_EVENT_IGNORED;
    if (pages_stack_pos(p, page) >= 0) return HOST_UI_EVENT_HANDLED;
    int first = pages_is_modal(p, page) && pages_top_modal(p) < 0;
    p->stack[p->stack_n++] = page;
    p->dirty = 1;
    p->last_x = p->last_y = -1;
    if (first) {
        p->hud_grab[0] = p->hud_grab[1] = 0;
        if (p->host.capture) p->host.capture(p->host.user, 1);
    }
    if (p->page[page].def->open) p->page[page].def->open(p->page[page].user);
    return HOST_UI_EVENT_OPENED | HOST_UI_EVENT_HANDLED;
}

int host_pages_close(HostPages *p, const char *id)
{
    int page = pages_find(p, id);
    if (page < 0) return HOST_UI_EVENT_IGNORED;
    int pos = pages_stack_pos(p, page);
    if (pos < 0) return HOST_UI_EVENT_HANDLED;
    p->stack_n--;
    /* With no page left nobody sees the release of a press that closed the last
     * one.  A grab kept here would take a later release from the guest. */
    if (!p->stack_n) p->hud_grab[0] = p->hud_grab[1] = 0;
    for (int i = pos; i < p->stack_n; i++) p->stack[i] = p->stack[i + 1];
    p->dirty = 1;
    if (pages_is_modal(p, page) && pages_top_modal(p) < 0 && p->host.capture)
        p->host.capture(p->host.user, 0);
    if (p->page[page].def->close) p->page[page].def->close(p->page[page].user);
    return HOST_UI_EVENT_CLOSED | HOST_UI_EVENT_HANDLED;
}

int host_pages_close_all(HostPages *p)
{
    int r = HOST_UI_EVENT_HANDLED;
    for (int page; (page = pages_top_modal(p)) >= 0; )
        r |= host_pages_close(p, p->page[page].def->id);
    return r;
}

int host_pages_has(const HostPages *p, const char *id)
{
    return pages_find(p, id) >= 0;
}

int host_pages_is_open(const HostPages *p, const char *id)
{
    int page = pages_find(p, id);
    return page >= 0 && pages_stack_pos(p, page) >= 0;
}

int host_pages_modal_open(const HostPages *p) { return pages_top_modal(p) >= 0; }

int host_pages_is_top(const HostPages *p, const char *id)
{
    int page = pages_find(p, id);
    return page >= 0 && page == pages_top_modal(p);
}

int host_pages_visible(const HostPages *p) { return p->stack_n > 0; }

void host_pages_set_client(HostPages *p, int w, int h)
{
    if (w <= 0 || h <= 0 || (w == p->client_w && h == p->client_h)) return;
    p->client_w = w;
    p->client_h = h;
    p->last_x = p->last_y = -1;
    p->dirty = 1;
}

HwView host_pages_view(const HostPages *p)
{
    return p->forced_scale ?
        hw_view_for_client(p->client_w, p->client_h, p->forced_scale) :
        hw_view_for_theme(p->theme, p->client_w, p->client_h);
}

void host_pages_set_scale(HostPages *p, int forced)
{
    p->forced_scale = forced > 0 ? forced : 0;
    p->dirty = 1;
}

void host_pages_set_theme(HostPages *p, const HwTheme *t)
{
    p->theme = t ? t : hw_theme_default();
    p->last_x = p->last_y = -1;     /* the same client px is another place now */
    p->dirty = 1;
}

/* ---- input -------------------------------------------------------------- */

/* Offer an event to the HUD pages, topmost first.  A handler may open or
 * close pages, so stop as soon as one takes the event. */
static int pages_hud_key(HostPages *p, HostUiKey key, unsigned mods,
                         uint32_t cp)
{
    for (int i = p->stack_n - 1; i >= 0; i--) {
        int page = p->stack[i], r = HOST_UI_EVENT_IGNORED;
        const HostPageDef *d = p->page[page].def;
        if (key != HOST_UI_KEY_NONE) {
            if (d->key)
                r = d->key(p->page[page].user, key, mods, host_pages_view(p));
        } else if (d->chr) {
            r = d->chr(p->page[page].user, cp);
        }
        if (r != HOST_UI_EVENT_IGNORED) { p->dirty = 1; return r; }
        if (i > p->stack_n) i = p->stack_n;
    }
    return HOST_UI_EVENT_IGNORED;
}

int host_pages_key_repeats(HostUiKey key)
{
    return key != HOST_UI_KEY_ENTER && key != HOST_UI_KEY_SPACE &&
           key != HOST_UI_KEY_ESCAPE && key != HOST_UI_KEY_F9;
}

int host_pages_key(HostPages *p, HostUiKey key, unsigned mods)
{
    if (key == HOST_UI_KEY_NONE) return HOST_UI_EVENT_IGNORED;
    p->inputs++;
    int page = pages_top_modal(p);
    if (page < 0) return pages_hud_key(p, key, mods, 0);
    const HostPageDef *d = p->page[page].def;
    int r = d->key ? d->key(p->page[page].user, key, mods, host_pages_view(p))
                   : HOST_UI_EVENT_IGNORED;
    if (r == HOST_UI_EVENT_IGNORED &&
        (key == HOST_UI_KEY_ESCAPE || key == HOST_UI_KEY_F9))
        r = host_pages_close(p, d->id);
    if (key == HOST_UI_KEY_F9 && (r & HOST_UI_EVENT_CLOSED))
        r |= host_pages_close_all(p);
    p->dirty = 1;
    return r | HOST_UI_EVENT_HANDLED;
}

int host_pages_char(HostPages *p, uint32_t cp)
{
    if (!cp) return HOST_UI_EVENT_IGNORED;
    p->inputs++;
    int page = pages_top_modal(p);
    if (page < 0) return pages_hud_key(p, HOST_UI_KEY_NONE, 0, cp);
    const HostPageDef *d = p->page[page].def;
    p->dirty = 1;
    return (d->chr ? d->chr(p->page[page].user, cp) : 0) |
           HOST_UI_EVENT_HANDLED;
}

static int pages_mouse(HostPages *p, HwMouseType type, int client_x,
                       int client_y, int button, int wheel)
{
    if (!p->stack_n) return HOST_UI_EVENT_IGNORED;
    HwView v = host_pages_view(p);
    HwMouse m;
    m.type = type;
    /* Floor, so a point left of/above the client stays outside. */
    m.x = client_x >= 0 ? client_x / v.scale : -1;
    m.y = client_y >= 0 ? client_y / v.scale : -1;
    m.button = button;
    m.wheel = wheel;
    int page = pages_top_modal(p);
    if (page >= 0) {
        const HostPageDef *d = p->page[page].def;
        /* Some backends report the pointer on every poll; an unmoved one must
         * not cost a redraw. */
        if (type == HW_MOUSE_MOVE && client_x == p->last_x &&
            client_y == p->last_y) return HOST_UI_EVENT_HANDLED;
        p->last_x = client_x;
        p->last_y = client_y;
        p->inputs++;
        p->dirty = 1;
        return (d->mouse ? d->mouse(p->page[page].user, &m, v) : 0) |
               HOST_UI_EVENT_HANDLED;
    }
    int b = button == 1;
    if (type == HW_MOUSE_UP) {
        /* The page that took the press gets the release, and the guest does
         * not see half a click; other releases belong to the guest. */
        int owner = p->hud_grab[b] - 1;
        p->hud_grab[b] = 0;
        if (owner < 0) return HOST_UI_EVENT_IGNORED;
        if (pages_stack_pos(p, owner) >= 0 && p->page[owner].def->mouse)
            p->page[owner].def->mouse(p->page[owner].user, &m, v);
        p->dirty = 1;
        return HOST_UI_EVENT_HANDLED;
    }
    for (int i = p->stack_n - 1; i >= 0; i--) {
        page = p->stack[i];
        const HostPageDef *d = p->page[page].def;
        int r = d->mouse ? d->mouse(p->page[page].user, &m, v) : 0;
        if (r != HOST_UI_EVENT_IGNORED) {
            if (type == HW_MOUSE_DOWN && p->stack_n && pages_top_modal(p) < 0)
                p->hud_grab[b] = page + 1;
            p->dirty = 1;
            return r;
        }
        if (i > p->stack_n) i = p->stack_n;
    }
    return HOST_UI_EVENT_IGNORED;
}

void host_pages_question(HostPages *p)
{
    p->question = p->now_ms != 0;
    p->question_ms = p->now_ms;
}

void host_pages_tick(HostPages *p, unsigned long now_ms)
{
    p->now_ms = now_ms;
    if (p->question && now_ms - p->question_ms >= HOST_PAGES_QUESTION_MS)
        p->question = 0;
}

int host_pages_mouse(HostPages *p, HwMouseType type, int client_x,
                     int client_y, int button, int wheel)
{
    if (type == HW_MOUSE_DOWN && p->question && host_pages_modal_open(p))
        return HOST_UI_EVENT_HANDLED;
    unsigned bit = button == 1 ? 2u : 1u;
    p->held_x = client_x;
    p->held_y = client_y;
    if (type == HW_MOUSE_UP) p->held &= ~bit;
    int r = pages_mouse(p, type, client_x, client_y, button, wheel);
    if (type == HW_MOUSE_DOWN && r != HOST_UI_EVENT_IGNORED) p->held |= bit;
    return r;
}

void host_pages_release_buttons(HostPages *p)
{
    for (int b = 0; b < 2; b++)
        if (p->held >> b & 1)
            host_pages_mouse(p, HW_MOUSE_UP, p->held_x, p->held_y, b, 0);
}

/* ---- drawing ------------------------------------------------------------ */

void host_pages_invalidate(HostPages *p) { p->dirty = 1; }

int host_pages_render(HostPages *p, HwSurface *s)
{
    if (!p->stack_n) return 0;
    if (hw_surface_resize(s, p->client_w, p->client_h) != 0) return 0;
    hw_surface_clear(s, 0);
    int top = pages_top_modal(p);
    p->dirty = 0;       /* first, so a page may invalidate while drawing */
    for (int layer = HOST_PAGE_HUD; layer >= HOST_PAGE_MODAL; layer--) {
        for (int i = 0; i < p->stack_n; i++) {
            int page = p->stack[i];
            const HostPageDef *d = p->page[page].def;
            if ((int)d->layer != layer) continue;
            HwCtx ctx;
            hw_ctx_init(&ctx, s, p->theme, host_pages_view(p));
            ctx.audit = p->audit;
            if (page == top && !p->undimmed) hw_dim(&ctx);
            if (d->render) d->render(p->page[page].user, &ctx);
        }
    }
    p->frame++;
    return 1;
}

int host_pages_update(HostPages *p, HwSurface *s)
{
    if (!p->stack_n) return 0;
    if (!p->dirty && s->px && s->w == p->client_w && s->h == p->client_h)
        return 1;
    return host_pages_render(p, s);
}

const char *host_pages_read(HostPages *p, const char *id, const HwSay *say)
{
    int page = id ? pages_find(p, id) : pages_top_modal(p);
    if (page < 0 || pages_stack_pos(p, page) < 0) return NULL;
    const HostPageDef *d = p->page[page].def;
    HwCtx ctx;
    int dirty = p->dirty;
    hw_ctx_init(&ctx, NULL, p->theme, host_pages_view(p));
    ctx.say = say;
    if (d->render) d->render(p->page[page].user, &ctx);
    p->dirty = dirty;       /* the picture did not change */
    return d->id;
}
