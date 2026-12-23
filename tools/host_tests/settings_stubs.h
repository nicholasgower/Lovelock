/*
 * settings_stubs.h - test versions of the callbacks named in host_settings.c.
 *
 * Include it from exactly one file of any test that links host_settings.c.  Each
 * callback NAME gets a NAME_call record: how often it ran, the last value, and
 * switches that make it fail.  New callbacks are picked up automatically.
 */
#ifndef LOVELOCK_SETTINGS_STUBS_H
#define LOVELOCK_SETTINGS_STUBS_H

#include "recomp/host/host_settings.h"
#include <stdio.h>
#include <string.h>

struct SettingCall {
    int count;
    int i;                      /* apply: last value */
    char text[1024];            /* validate: last text */
    int resets;                 /* validate: calls with NULL */
    const char *reject;         /* validate: fail if text contains this */
    void (*then)(void);         /* apply: called afterwards */
    int fail, fail_reset;       /* fail every call / every NULL call */
};

static int setting_fail(char *err, size_t errsz)
{
    snprintf(err, errsz, "rejected by test");
    return -1;
}

#define DEFINE_APPLY_STUB(name) \
    static struct SettingCall name##_call; \
    int name(const HostSettingValue *v, char *err, size_t errsz) \
    { \
        if (name##_call.fail) return setting_fail(err, errsz); \
        name##_call.count++; \
        name##_call.i = v->i; \
        if (name##_call.then) name##_call.then(); \
        return 0; \
    }
#define DEFINE_VALIDATE_STUB(name) \
    static struct SettingCall name##_call; \
    int name(const char *text, char *err, size_t errsz) \
    { \
        struct SettingCall *c = &name##_call; \
        c->count++; \
        if (!text) { \
            c->resets++; \
            return c->fail_reset ? setting_fail(err, errsz) : 0; \
        } \
        snprintf(c->text, sizeof c->text, "%s", text); \
        if (c->fail || (c->reject && strstr(text, c->reject))) \
            return setting_fail(err, errsz); \
        return 0; \
    }
HOST_SETTING_APPLY_LIST(DEFINE_APPLY_STUB)
HOST_SETTING_VALIDATE_LIST(DEFINE_VALIDATE_STUB)

#define CLEAR_STUB(name) memset(&name##_call, 0, sizeof name##_call);
static inline void settings_stubs_reset(void)
{
    HOST_SETTING_APPLY_LIST(CLEAR_STUB)
    HOST_SETTING_VALIDATE_LIST(CLEAR_STUB)
}

#ifdef SIMEARTH_HOST_UI_H
/* Reach a row of the open settings page with the keyboard only.  Returns 0 if
 * that is impossible. */
static inline int settings_goto(HostUi *ui, int row)
{
    const HostSetting *s = host_setting(row);
    int tab = s ? (int)s->tab :
              row == HOST_UI_ROW_TEST_TONE ||
              row == HOST_UI_ROW_SPEAKER_TONE ? HOST_TAB_AUDIO : ui->tab;
    for (int k = 0; ui->tab != tab; k++) {
        if (k > HOST_TAB_COUNT) return 0;
        host_ui_key_event(ui, HOST_UI_KEY_TAB);
    }
    host_ui_key_event(ui, HOST_UI_KEY_HOME);
    for (int k = 0; ui->selected != row; k++) {
        if (k > HOST_UI_ROW_COUNT) return 0;
        host_ui_key_event(ui, HOST_UI_KEY_DOWN);
    }
    return 1;
}
#endif

#endif /* LOVELOCK_SETTINGS_STUBS_H */
