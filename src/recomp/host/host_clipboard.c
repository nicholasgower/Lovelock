/* host_clipboard.c - text clipboard providers.  See host_clipboard.h. */
#include "host_clipboard.h"
#include <stdlib.h>
#include <string.h>

#ifdef SIMEARTH_USE_SDL2
#include <SDL.h>
#elif defined(_WIN32)
#include <windows.h>
#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#endif
#endif

static const HostClipboard *g_clipboard;

const HostClipboard *host_clipboard(void) { return g_clipboard; }
void host_clipboard_use(const HostClipboard *c) { g_clipboard = c; }

static char *clip_copy(const char *text, size_t len)
{
    char *p = (char *)malloc(len + 1);
    if (!p) return NULL;
    if (len) memcpy(p, text, len);
    p[len] = '\0';
    return p;
}

/* ---- in-memory provider ------------------------------------------------- */

static HostClipResult memory_get(void *user, char **text, size_t *len)
{
    HostClipboardMemory *m = (HostClipboardMemory *)user;
    *text = NULL;
    *len = 0;
    m->gets++;
    if (m->fail) return HOST_CLIP_FAILED;
    if (!m->text || !m->len) return HOST_CLIP_EMPTY;
    *text = clip_copy(m->text, m->len);
    if (!*text) return HOST_CLIP_FAILED;
    *len = m->len;
    return HOST_CLIP_OK;
}

HostClipResult host_clipboard_memory_set(HostClipboardMemory *m,
                                         const char *text, size_t len)
{
    char *p = text ? clip_copy(text, len) : NULL;
    if (text && !p) return HOST_CLIP_FAILED;
    free(m->text);
    m->text = p;
    m->len = p ? len : 0;
    return HOST_CLIP_OK;
}

static HostClipResult memory_set(void *user, const char *text, size_t len)
{
    HostClipboardMemory *m = (HostClipboardMemory *)user;
    m->sets++;
    return m->fail ? HOST_CLIP_FAILED : host_clipboard_memory_set(m, text, len);
}

HostClipboard host_clipboard_memory(HostClipboardMemory *m)
{
    HostClipboard c = { memory_get, memory_set, m };
    return c;
}

/* ---- desktop providers -------------------------------------------------- */

#if defined(SIMEARTH_USE_SDL2)

static HostClipResult desktop_get(void *user, char **text, size_t *len)
{
    (void)user;
    *text = NULL;
    *len = 0;
    if (!SDL_HasClipboardText()) return HOST_CLIP_EMPTY;
    char *s = SDL_GetClipboardText();       /* "" on failure */
    if (!s || !*s) {
        SDL_free(s);
        return HOST_CLIP_FAILED;
    }
    size_t n = strlen(s);
    *text = clip_copy(s, n);
    SDL_free(s);
    if (!*text) return HOST_CLIP_FAILED;
    *len = n;
    return HOST_CLIP_OK;
}

static HostClipResult desktop_set(void *user, const char *text, size_t len)
{
    (void)user;
    char *s = clip_copy(text, len);
    int ok = s && SDL_SetClipboardText(s) == 0;
    free(s);
    return ok ? HOST_CLIP_OK : HOST_CLIP_FAILED;
}

#elif defined(_WIN32)

/* Far more than any field holds; bounds the conversion of a huge clipboard. */
#define CLIP_MAX_UNITS (1u << 20)

static int clip_open(HWND owner)
{
    /* Another program can hold the clipboard for a moment. */
    for (int i = 0; i < 10; i++) {
        if (OpenClipboard(owner)) return 1;
        Sleep(10);
    }
    return 0;
}

static HostClipResult desktop_get(void *user, char **text, size_t *len)
{
    *text = NULL;
    *len = 0;
    /* Windows converts CF_TEXT and CF_OEMTEXT to this format by itself. */
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return HOST_CLIP_EMPTY;
    if (!clip_open((HWND)user)) return HOST_CLIP_FAILED;
    HostClipResult r = HOST_CLIP_FAILED;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const WCHAR *w = h ? (const WCHAR *)GlobalLock(h) : NULL;
    if (w) {
        /* Do not trust the owner to have terminated it. */
        size_t max = GlobalSize(h) / sizeof *w, n = 0;
        if (max > CLIP_MAX_UNITS) max = CLIP_MAX_UNITS;
        while (n < max && w[n]) n++;
        /* Unpaired surrogates become U+FFFD, which fields reject. */
        int bytes = n ? WideCharToMultiByte(CP_UTF8, 0, w, (int)n, NULL, 0,
                                            NULL, NULL) : 0;
        char *p = bytes > 0 ? (char *)malloc((size_t)bytes + 1) : NULL;
        if (!n) {
            r = HOST_CLIP_EMPTY;
        } else if (p && WideCharToMultiByte(CP_UTF8, 0, w, (int)n, p, bytes,
                                            NULL, NULL) == bytes) {
            p[bytes] = '\0';
            *text = p;
            *len = (size_t)bytes;
            r = HOST_CLIP_OK;
        } else {
            free(p);
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
    return r;
}

static HostClipResult desktop_set(void *user, const char *text, size_t len)
{
    if (!len || len > CLIP_MAX_UNITS) return HOST_CLIP_FAILED;
    int n = MultiByteToWideChar(CP_UTF8, 0, text, (int)len, NULL, 0);
    if (n <= 0) return HOST_CLIP_FAILED;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, ((size_t)n + 1) * sizeof(WCHAR));
    WCHAR *w = mem ? (WCHAR *)GlobalLock(mem) : NULL;
    if (!w) {
        if (mem) GlobalFree(mem);
        return HOST_CLIP_FAILED;
    }
    MultiByteToWideChar(CP_UTF8, 0, text, (int)len, w, n);
    w[n] = 0;
    GlobalUnlock(mem);
    int ok = 0;
    if (clip_open((HWND)user)) {
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem);
        CloseClipboard();
    }
    if (!ok) GlobalFree(mem);   /* the system only owns it after success */
    return ok ? HOST_CLIP_OK : HOST_CLIP_FAILED;
}

#endif

const HostClipboard *host_clipboard_platform(void *window)
{
#if defined(SIMEARTH_USE_SDL2) || defined(_WIN32)
    static HostClipboard c = { desktop_get, desktop_set, NULL };
    c.user = window;
    return &c;
#else
    (void)window;
    return NULL;
#endif
}
