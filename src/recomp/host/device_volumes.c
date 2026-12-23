/* device_volumes.c - see device_volumes.h. */
#include "device_volumes.h"
#include "../audio_output.h"

#include <stdio.h>
#include <string.h>

typedef struct Entry {
    int percent;
    char key[AUDIO_DEVICE_ID_MAX];
} Entry;

static int hex(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Read the entry at *p and move past it.  1 = good, 0 = damaged, -1 = end. */
static int next_entry(const char **p, Entry *e)
{
    const char *s = *p;
    while (*s == ' ' || *s == '|') s++;
    const char *end = strchr(s, '|');
    if (!end) end = s + strlen(s);
    *p = end;
    if (s == end) return -1;
    int digits = 0;
    e->percent = 0;
    for (; s < end && *s >= '0' && *s <= '9' && digits < 4; s++, digits++)
        e->percent = e->percent * 10 + (*s - '0');
    if (!digits || e->percent > 100 || s == end || *s++ != ' ') return 0;
    while (end > s && end[-1] == ' ') end--;
    size_t n = 0;
    while (s < end) {
        char c = *s++;
        if (c == '%') {
            if (end - s < 2 || hex(s[0]) < 0 || hex(s[1]) < 0) return 0;
            c = (char)(hex(s[0]) * 16 + hex(s[1]));
            s += 2;
        }
        if (!c || n + 1 >= sizeof e->key) return 0;
        e->key[n++] = c;
    }
    e->key[n] = '\0';
    return n > 0;
}

static int put_entry(char *out, size_t outsz, const Entry *e)
{
    size_t at = strlen(out);
    int n = snprintf(out + at, outsz - at, "%s%d ", at ? " | " : "", e->percent);
    if (n < 0 || (size_t)n >= outsz - at) return 0;
    at += (size_t)n;
    for (const char *s = e->key; *s; s++) {
        unsigned char c = (unsigned char)*s;
        int edge = c == ' ' && (s == e->key || !s[1]);      /* would be trimmed */
        int esc = c < 0x20 || c == 0x7F || c == '%' || c == '|' || edge;
        if (at + (esc ? 3 : 1) >= outsz) return 0;
        if (esc) snprintf(out + at, outsz - at, "%%%02X", c);
        else { out[at] = (char)c; out[at + 1] = '\0'; }
        at += esc ? 3 : 1;
    }
    return 1;
}

static void key_of(const char *device, char *key, size_t keysz)
{
    size_t n = audio_output_id_len(device);
    snprintf(key, keysz, "%.*s", n ? (int)n : (int)keysz - 1, device);
}

int device_volumes_get(const char *text, const char *device, int *percent)
{
    char key[AUDIO_DEVICE_ID_MAX];
    Entry e;
    int r, near = 0, near_percent = 0;
    key_of(device, key, sizeof key);
    size_t len = audio_output_base_len(key);
    int named = key[0] && !audio_output_id_len(key);
    for (const char *p = text; (r = next_entry(&p, &e)) >= 0; ) {
        if (!r) continue;
        if (!strcmp(e.key, key)) {
            *percent = e.percent;
            return 1;
        }
        if (named && audio_output_base_len(e.key) == len && !memcmp(e.key, key, len)) {
            near++;
            near_percent = e.percent;
        }
    }
    if (near == 1) *percent = near_percent;
    return near == 1;
}

int device_volumes_set(const char *text, const char *device, int percent,
                       char *out, size_t outsz)
{
    Entry add, e;
    int r;
    add.percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    key_of(device, add.key, sizeof add.key);
    if (outsz > DEVICE_VOLUMES_MAX) outsz = DEVICE_VOLUMES_MAX;
    for (int skip = 0; ; skip++) {
        int i = 0, fits = 1;
        out[0] = '\0';
        for (const char *p = text; fits && (r = next_entry(&p, &e)) >= 0; )
            if (r && strcmp(e.key, add.key) && i++ >= skip) fits = put_entry(out, outsz, &e);
        if (fits && add.key[0] && put_entry(out, outsz, &add)) return 1;
        if (fits && i <= skip) {
            out[0] = '\0';
            return 0;
        }
    }
}
