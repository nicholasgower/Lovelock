/*
 * audio_output_test.c - choosing, losing and regaining the sound device
 * (src/recomp/audio.c, docs/AUDIO.md section 9).  Built and run by
 * tools/audio_mixer_test.py.
 *
 * The backend here has a list of devices and a clock that only this file moves.
 * "Playing" means calling audio_fill_stereo(), so the output can be compared
 * sample by sample.  No sound, no threads.
 */
#define AUDIO_TEST_BACKEND
#include "recomp/audio.c"
#include "host_test.h"

int trace_enabled(void) { return 0; }
void trace_log(const char *fmt, ...) { (void)fmt; }

#define A_ID "{0.0.0.00000000}.{aaaa} Headphones"
#define B_ID "{0.0.0.00000000}.{bbbb} Headphones"
#define C_ID "Speakers"

/* ---- the backend ---- */
enum { DEV_DEFAULT = 0, DEV_A, DEV_B, DEV_C, DEVS };
static const char *g_ids[DEVS] = { "", A_ID, B_ID, C_ID };
static struct {
    unsigned ms;
    int there[DEVS];            /* listed; the default is never listed */
    int broken[DEVS];           /* does not open */
    int one_at_a_time;          /* opening fails while something plays */
    int cannot_list, slow_stop;
    int slow_open;              /* an attempt goes on for this many checks */
    int try_dev, busy;
    int running;                /* device + 1, or 0 */
    int lost;
    unsigned frames;
    int opened, stopped, listed, leaked;
} t;

static const BeSize g_be_size[AUDIO_LATENCY_COUNT] = {
    { 256, 4 }, { 512, 4 }, { 1024, 4 }, { 2048, 4 },
};
static unsigned be_ms(void) { return t.ms; }
static unsigned g_us;
static unsigned aud_now_us(void) { return g_us; }

static int be_list(AudioDevice *out, int max)
{
    int n = 0;
    CHECKF(!t.busy, "used during an attempt");
    t.listed++;
    if (t.cannot_list) return -1;
    for (int d = DEV_A; d < DEVS && n < max; d++) {
        if (!t.there[d]) continue;
        memset(&out[n], 0, sizeof out[n]);
        snprintf(out[n].id, sizeof out[n].id, "%s", g_ids[d]);
        snprintf(out[n].name, sizeof out[n].name, "%s", audio_output_text_name(g_ids[d]));
        n++;
    }
    return n;
}

static int be_open(const char *id, const BeSize *size, BeStream *s)
{
    int dev = DEV_DEFAULT;
    CHECKF(!t.busy, "used during an attempt");
    for (int d = DEV_A; id && d < DEVS; d++) {
        if (!strcmp(g_ids[d], id)) { dev = d; break; }
    }
    t.opened++;
    if ((id && !dev) || t.broken[dev] || (dev && !t.there[dev] && !t.cannot_list) ||
        (t.one_at_a_time && t.running))
        return 0;
    t.leaked++;
    t.frames = size->frames;
    s->device = dev;
    return 1;
}

static void be_discard(BeStream *s) { (void)s; t.leaked--; }

static int g_try_ok;
static BeStream g_try_stream;

static int be_try(const char *id, const BeSize *size, BeStream *s)
{
    CHECKF(!t.running, "only while nothing is open");
    int ok = be_open(id, size, s);
    if (!t.slow_open) return ok;
    t.busy = t.slow_open;
    g_try_ok = ok;
    g_try_stream = *s;
    return -1;
}

static int be_try_end(BeStream *s, int wait)
{
    CHECK(t.busy > 0);
    if (wait) t.busy = 1;
    if (--t.busy) return -1;
    *s = g_try_stream;
    return g_try_ok;
}

static int be_can_list(void) { return 1; }

static void be_start(const BeStream *s)
{
    CHECKF(!t.running, "two streams at once");
    t.running = s->device + 1;
    t.lost = 0;
}

static int be_stop(int force)
{
    if (t.slow_stop && !force) { t.slow_stop--; return 0; }
    if (t.running) { t.leaked--; t.stopped++; }
    t.running = 0;
    return 1;
}

static int be_lost(void) { return t.lost; }

/* ---- helpers ---- */

static int playing(void) { return t.running - 1; }

static void reset(void)
{
    audio_shutdown();
    CHECKF(t.leaked == 0, "every opened stream is closed (%d left)", t.leaked);
    memset(&t, 0, sizeof t);
    t.ms = 0xFFFFF000u;         /* wraps around during the tests */
    t.there[DEV_A] = t.there[DEV_B] = t.there[DEV_C] = 1;
    audio_output_set_device("");
    audio_output_set_latency(AUDIO_LATENCY_NORMAL);
}

/* Let time pass the way the game does: many short service calls. */
static void wait_ms(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 10) {
        t.ms += 10;
        audio_output_service();
    }
}

static AudioOutputStatus status(void)
{
    AudioOutputStatus st;
    audio_output_status(&st);
    return st;
}

static int16_t g_x[2 * 8192], g_y[2 * 8192];

static void opl(int reg, int val)
{
    audio_sound_port_out8(0x388, (uint8_t)reg);
    audio_sound_port_out8(0x389, (uint8_t)val);
}

/* A held note on every synthesizer. */
static void play_notes(void)
{
    audio_set_speaker(1, 440);
    opl(0x20, 0x21); opl(0x23, 0x21); opl(0x40, 0x3F); opl(0x43, 0x00);
    opl(0x60, 0xF0); opl(0x63, 0xF0); opl(0x80, 0x0F); opl(0x83, 0x0F);
    opl(0xA0, 0x44); opl(0xB0, 0x32);
    static const uint8_t ay[][2] = { { 0x0D, 0xA0 }, { 7, 0xFE }, { 0, 0xFC },
                                     { 1, 1 }, { 8, 0x1F } };
    for (size_t i = 0; i < sizeof ay / sizeof ay[0]; i++) {
        audio_sound_port_out8(0x220, ay[i][0]);
        audio_sound_port_out8(0x221, ay[i][1]);
    }
    audio_sound_port_out8(0xC0, 0x8E);
    audio_sound_port_out8(0xC0, 15);
    audio_sound_port_out8(0xC0, 0x90);
}

/* ---- tests ---- */

static void test_default(void)
{
    reset();
    audio_init();
    CHECK(playing() == DEV_DEFAULT && t.frames == 512 && t.opened == 1);
    CHECK(!t.listed);
    AudioOutputStatus st = status();
    CHECK(st.enabled && st.open && !st.fallback && !st.device[0]);
    CHECK(st.rate == 44100 && st.frames == 512 && st.buffers == 4);
    unsigned changes = audio_output_changes();
    wait_ms(60000);
    /* Nobody asked for a device: no searching, no reopening. */
    CHECK(!t.listed && t.opened == 1 && audio_output_changes() == changes);
    audio_output_set_device("default");
    CHECK(t.opened == 1);
}

static void test_no_device(void)
{
    reset();
    t.broken[DEV_DEFAULT] = 1;
    audio_init();
    CHECK(playing() < 0 && t.opened == 1 && !status().open);
    CHECK(!strcmp(status().backend, "silent") && !audio_play_test_tone());
    wait_ms(60000);
    CHECKF(t.opened >= 8 && t.opened <= 10, "%d attempts in 60 s", t.opened);
    CHECK(!t.listed);
    t.broken[DEV_DEFAULT] = 0;  /* plugged in at last */
    unsigned changes = audio_output_changes();
    wait_ms(11000);
    CHECK(playing() == DEV_DEFAULT && audio_output_changes() != changes);
    audio_output_set_device(C_ID);
    CHECK(playing() == DEV_C && !status().fallback);

    /* Attempts that take a while: the game goes on, and so does the pump. */
    for (int change = 0; change < 3; change++) {
        reset();
        t.broken[DEV_DEFAULT] = 1;
        audio_init();
        t.slow_open = 200;
        t.broken[DEV_DEFAULT] = 0;
        wait_ms(1500);
        CHECK(t.busy && playing() < 0 && !status().open);
        audio_sound_port_out8(0xC0, 0x90);
        wait_ms(20);
        CHECK(g_ev_head == g_ev_tail);
        AudioDevice d[4];
        CHECK(audio_output_devices(d, 4) >= 0);
        changes = audio_output_changes();
        if (change == 1) audio_output_set_device(C_ID);
        if (change == 2) audio_output_set_latency(AUDIO_LATENCY_HIGH);
        CHECK(t.busy && playing() < 0);
        wait_ms(3000);
        CHECK(playing() == (change == 1 ? DEV_C : DEV_DEFAULT) && t.leaked == 1);
        CHECK(t.frames == (change == 2 ? 1024u : 512u) && audio_output_changes() != changes);
        CHECK(audio_output_devices(d, 4) == 3);
    }
    /* Closed in the middle of one: reset() checks that nothing is left open. */
    reset();
    t.broken[DEV_DEFAULT] = 1;
    audio_init();
    t.slow_open = 200;
    t.broken[DEV_DEFAULT] = 0;
    wait_ms(1500);
    CHECK(t.busy && t.leaked == 1);

    /* Headless runs never touch a device. */
    reset();
#ifdef _WIN32
    _putenv_s("SIMEARTH_HEADLESS", "1");
#else
    setenv("SIMEARTH_HEADLESS", "1", 1);
#endif
    audio_output_set_device(A_ID);
    audio_init();
    wait_ms(5000);
    audio_output_set_device(B_ID);
    audio_output_set_latency(AUDIO_LATENCY_LOW);
    AudioDevice d[4];
    CHECK(!t.opened && !t.listed && !status().enabled && audio_output_devices(d, 4) < 0);
#ifdef _WIN32
    _putenv_s("SIMEARTH_HEADLESS", "");
#else
    unsetenv("SIMEARTH_HEADLESS");
#endif
}

static void test_choose(void)
{
    AudioDevice d[8];
    reset();
    audio_output_set_device(B_ID);
    audio_init();
    CHECK(playing() == DEV_B && !status().fallback);
    CHECK(!strcmp(status().device, "Headphones"));

    /* Equal names can be told apart, and saved ids do not change. */
    CHECK(audio_output_devices(d, 8) == 3);
    CHECK(!strcmp(d[0].name, "Headphones") && !strcmp(d[1].name, "Headphones (#2)"));
    CHECK(!strcmp(d[1].id, B_ID) && audio_output_find(d, 3, B_ID) == 1);
    CHECK(audio_output_devices(d, 1) == 1);

    /* An id counts, whatever name was saved with it. */
    audio_output_set_device("{0.0.0.00000000}.{aaaa} Old name");
    CHECK(playing() == DEV_A);
    /* A name typed by hand; never part of one. */
    audio_output_set_device("Speakers");
    CHECK(playing() == DEV_C);
    /* As the page shows the second of two equal ones. */
    audio_output_set_device("Headphones (#2)");
    CHECK(playing() == DEV_B && !status().fallback);
    audio_output_set_device("Headphones (#3)");
    CHECK(playing() == DEV_DEFAULT && status().fallback);
    audio_output_set_device("Speak");
    CHECK(playing() == DEV_DEFAULT && status().fallback);
    audio_output_set_device("");
    CHECK(playing() == DEV_DEFAULT && !status().fallback);

    /* From one missing device to another the default goes on undisturbed. */
    int opened = t.opened;
    audio_output_set_device("gone 1");
    audio_output_set_device("gone 2");
    CHECK(t.opened == opened && playing() == DEV_DEFAULT && status().fallback);
}

static void test_unplug(void)
{
    /* Seen in the device list, or because the stream fails. */
    for (int how = 0; how < 2; how++) {
        reset();
        audio_output_set_device(A_ID);
        audio_init();
        wait_ms(60000);
        CHECK(playing() == DEV_A && t.opened == 1);
        t.there[DEV_A] = 0;
        t.lost = how;
        wait_ms(2600);
        CHECKF(playing() == DEV_DEFAULT && status().fallback, "how=%d: fallback", how);
        int opened = t.opened;
        wait_ms(30000);
        CHECKF(t.opened == opened, "how=%d: the fallback is not reopened", how);
        t.there[DEV_A] = 1;
        wait_ms(2600);
        CHECKF(playing() == DEV_A && !status().fallback, "how=%d: back again", how);
        CHECK(t.leaked == 1);
    }

    /* Missing at the start: the same. */
    reset();
    t.there[DEV_A] = 0;
    audio_output_set_device(A_ID);
    audio_init();
    CHECK(playing() == DEV_DEFAULT && status().fallback);
    t.there[DEV_A] = 1;
    wait_ms(2600);
    CHECK(playing() == DEV_A);

    /* Nothing to play on: still only one look every 2 s. */
    t.there[DEV_A] = 0;
    t.broken[DEV_DEFAULT] = 1;
    wait_ms(2600);
    CHECK(playing() < 0);
    int listed = t.listed;
    wait_ms(60000);
    CHECKF(t.listed - listed >= 28 && t.listed - listed <= 31, "%d looks in 60 s",
           t.listed - listed);
    t.there[DEV_A] = 1;
    wait_ms(2600);
    CHECK(playing() == DEV_A);

    /* The last device goes: silence, and then whatever comes first. */
    t.there[DEV_A] = 0;
    t.broken[DEV_DEFAULT] = 1;
    wait_ms(2600);
    CHECK(playing() < 0 && !status().open && status().fallback);
    t.broken[DEV_DEFAULT] = 0;
    wait_ms(11000);
    CHECK(playing() == DEV_DEFAULT);
    t.there[DEV_A] = 1;
    wait_ms(2600);
    CHECK(playing() == DEV_A);

    /* After sleep the old stream is dead and the device takes a moment. */
    reset();
    audio_init();
    wait_ms(60000);
    t.ms += 8 * 3600000u;
    t.lost = t.broken[DEV_DEFAULT] = 1;
    wait_ms(800);
    CHECK(playing() < 0);
    t.broken[DEV_DEFAULT] = 0;
    wait_ms(1500);
    CHECK(playing() == DEV_DEFAULT);

    /* The default itself fails. */
    reset();
    audio_init();
    wait_ms(6000);
    t.lost = 1;
    wait_ms(600);
    CHECK(playing() == DEV_DEFAULT && t.opened == 2 && t.stopped == 1);
}

/* SDL numbers a device that is plugged in again. */
static void test_renamed(void)
{
    static const char *const plain[] = { "X (1)", "X (02)", "X(2)", "X (2) ", "X ()",
                                         "(2)", " (2)x", "X (2", "" };
    for (size_t i = 0; i < sizeof plain / sizeof plain[0]; i++)
        CHECKF(audio_output_base_len(plain[i]) == strlen(plain[i]), "'%s'", plain[i]);
    CHECK(audio_output_base_len("X (2)") == 1 && audio_output_base_len("X (12)") == 1);

    static const char *const was[] = { "USB", "USB (2)", "USB (3)" };
    for (int s = 0; s < 3; s++) {
        reset();
        g_ids[DEV_C] = was[s];
        audio_output_set_device(was[s]);
        audio_init();
        wait_ms(6000);
        CHECK(playing() == DEV_C);
        t.there[DEV_C] = 0;
        wait_ms(3000);
        CHECK(playing() == DEV_DEFAULT);
        g_ids[DEV_C] = s == 1 ? "USB" : "USB (2)";
        t.there[DEV_C] = 1;
        wait_ms(3000);
        CHECK(playing() == DEV_C && !status().fallback);
        CHECK(!strcmp(status().device, g_ids[DEV_C]));  /* its name now */
        int opened = t.opened;
        /* A second one appears: what plays stays. */
        g_ids[DEV_A] = s == 1 ? "USB (2)" : "USB";
        wait_ms(20000);
        CHECK(playing() == DEV_C && t.opened == opened);
        g_ids[DEV_A] = A_ID;
        /* Replaced between two looks at the list. */
        g_ids[DEV_C] = "USB (4)";
        wait_ms(3000);
        CHECK(playing() == DEV_C && !strcmp(status().device, "USB (4)"));
    }

    /* Two candidates: not known which, so neither. */
    reset();
    g_ids[DEV_A] = "USB (2)";
    g_ids[DEV_C] = "USB (3)";
    audio_output_set_device("USB");
    audio_init();
    CHECK(playing() == DEV_DEFAULT && status().fallback);
    audio_output_set_device("USB (3)");
    CHECK(playing() == DEV_C);
    g_ids[DEV_A] = A_ID;
    g_ids[DEV_C] = C_ID;
}

/* The volume of each device is set before its first block. */
static int g_opens;
static void on_open(const char *device)
{
    g_opens++;
    CHECKF(!t.running, "called before it plays");
    audio_set_master_volume(!strcmp(device, A_ID) ? 0.2f : !strcmp(device, "USB") ? 0.6f :
                            0.4f);
}

static void test_on_open(void)
{
    reset();
    g_opens = 0;
    audio_output_on_open(on_open);
    audio_output_set_device("{0.0.0.00000000}.{aaaa} Old name");
    audio_init();
    CHECK(!strcmp(audio_output_current(), A_ID) && audio_get_master_volume() == 20);
    audio_set_master_mute(1);
    audio_set_mute_source(AUDIO_MUTE_MINIMIZED, 1);
    t.there[DEV_A] = 0;                         /* lost while minimized */
    wait_ms(3000);
    CHECK(playing() == DEV_DEFAULT && !audio_output_current()[0]);
    CHECK(audio_get_master_volume() == 40 && g_opens == 2);
    CHECK(audio_mute_sources() == (AUDIO_MUTE_USER | AUDIO_MUTE_MINIMIZED));
    audio_set_mute_source(AUDIO_MUTE_MINIMIZED, 0);
    t.there[DEV_A] = 1;
    wait_ms(3000);
    CHECK(audio_get_master_volume() == 20 && audio_mute_sources() == AUDIO_MUTE_USER);
    audio_set_master_mute(0);
    /* The name that was chosen, whatever SDL calls it now. */
    g_ids[DEV_C] = "USB (2)";
    audio_output_set_device("USB");
    CHECK(playing() == DEV_C && !strcmp(audio_output_current(), "USB"));
    CHECK(audio_get_master_volume() == 60);
    g_ids[DEV_C] = C_ID;
    audio_output_on_open(NULL);
}

/* Listed but unusable: no tight loop of attempts, no gaps in the default. */
static void test_unusable(void)
{
    reset();
    t.broken[DEV_A] = 1;
    audio_output_set_device(A_ID);
    audio_init();
    CHECK(playing() == DEV_DEFAULT && status().fallback);
    int opened = t.opened;
    wait_ms(60000);
    CHECKF(t.opened - opened >= 6 && t.opened - opened <= 9, "%d attempts in 60 s",
           t.opened - opened);
    CHECK(!t.stopped && playing() == DEV_DEFAULT);
    t.broken[DEV_A] = 0;
    wait_ms(13000);
    CHECK(playing() == DEV_A);

    /* Opens, then fails at once, every time. */
    wait_ms(6000);
    CHECK(!g_out.missing);
    opened = t.opened;
    int reports = 0;
    for (int i = 0; i < 60; i++) {
        int was = g_out.missing;
        if (playing() == DEV_A) t.lost = 1;
        wait_ms(1000);
        reports += g_out.missing && !was;
    }
    CHECKF(reports == 1, "reported %d times", reports);
    CHECKF(t.opened - opened <= 14, "%d attempts in 60 s", t.opened - opened);
    /* The longer it goes on, the rarer the attempts and their gaps. */
    opened = t.opened;
    for (int i = 0; i < 600; i++) {
        if (playing() == DEV_A) t.lost = 1;
        wait_ms(1000);
    }
    CHECKF(t.opened - opened >= 16 && t.opened - opened <= 22,
           "%d attempts in 10 min", t.opened - opened);
    /* Chosen again by hand: at once. */
    audio_output_set_device("");
    audio_output_set_device(A_ID);
    CHECK(playing() == DEV_A);

    /* A driver that cannot list its devices may still open one by name. */
    reset();
    t.cannot_list = 1;
    audio_output_set_device(C_ID);
    audio_init();
    wait_ms(10000);
    CHECK(playing() == DEV_C && !status().fallback && t.opened == 1);
}

static void test_one_at_a_time(void)
{
    reset();
    t.one_at_a_time = 1;
    audio_init();
    audio_output_set_device(C_ID);
    CHECK(playing() == DEV_C);
    audio_output_set_latency(AUDIO_LATENCY_HIGH);
    CHECK(playing() == DEV_C && t.frames == 1024);
    t.broken[DEV_A] = 1;
    audio_output_set_device(A_ID);
    CHECK(playing() == DEV_DEFAULT && status().fallback);
    audio_output_set_latency(AUDIO_LATENCY_LOW);
    CHECK(playing() == DEV_DEFAULT && t.frames == 256 && t.leaked == 1);
}

static void test_latency(void)
{
    static const unsigned want[] = { 256, 512, 1024, 2048 };
    reset();
    audio_init();
    for (int i = 0; i < AUDIO_LATENCY_COUNT; i++) {
        audio_output_set_latency(i);
        CHECK(t.frames == want[i] && status().frames == want[i]);
        CHECK(playing() == DEV_DEFAULT && t.leaked == 1);
    }
    audio_output_set_latency(99);
    CHECK(t.frames == 2048);
}

/* The old thread hangs: nothing else may render until it has ended. */
static void test_slow_stop(void)
{
    reset();
    audio_init();
    t.slow_stop = 3;
    audio_output_set_device(C_ID);
    CHECK(playing() == DEV_DEFAULT && !status().open && t.leaked == 1);
    audio_output_set_device(A_ID);          /* a newer choice while waiting */
    int g = g_ev_tail;
    audio_sound_port_out8(0xC0, 0x90);
    wait_ms(400);
    CHECK((int)g_ev_tail == g);
    wait_ms(3000);
    CHECK(playing() == DEV_A && status().open && !status().fallback && t.leaked == 1);
}

/* Notes shorter than a block, for a backend that has to ask for large ones. */
static void test_short_notes(void)
{
    enum { BLOCK = 2048 };
    static int16_t lr[2 * BLOCK];
    for (int synth = 0; synth < 2; synth++) {
        reset();
        audio_init();
        g_us = 0xFFFFF000u;             /* wraps around here too */
        unsigned now = g_us;
        audio_fill_stereo_at(lr, BLOCK, &now);
        /* On for 20 ms, 10 ms after the last block; a block lasts 46 ms. */
        g_us += 10000;
        if (synth) { audio_sound_port_out8(0xC0, 0x8E); audio_sound_port_out8(0xC0, 15);
                     audio_sound_port_out8(0xC0, 0x90); }
        else audio_set_speaker(1, 440);
        g_us += 20000;
        if (synth) audio_sound_port_out8(0xC0, 0x9F);
        else audio_set_speaker(0, 440);
        g_us += 16440;
        now = g_us;
        audio_fill_stereo_at(lr, BLOCK, &now);
        int first = -1, last = -1;
        for (int i = 0; i < BLOCK; i++)
            if (lr[2 * i] > 500 || lr[2 * i] < -500) { if (first < 0) first = i; last = i; }
        CHECKF(first >= 0 && last - first > 400 && last - first < 1400,
               "synth %d: 882 frames became %d..%d", synth, first, last);
        CHECKF(first >= 0 && first <= 441 + 512, "synth %d: starts at %d", synth, first);
        /* Everything was used up, and small blocks do not look at times. */
        CHECK(g_ev_head == g_ev_tail && g_spk_head == g_spk_tail);
        if (synth) continue;
        audio_set_speaker(1, 440);
        now = g_us - 1000000;
        audio_fill_stereo_at(lr, 512, &now);
        CHECK(lr[0] == 4500);
        /* More changes than the log holds: the last one still counts. */
        for (int i = 0; i < 1000; i++) audio_set_speaker(1, 100 + i);
        now = ++g_us;
        audio_fill_stereo_at(lr, BLOCK, &now);
        audio_fill_stereo_at(lr, BLOCK, &now);
        int edges = 0;
        for (int i = 1; i < BLOCK; i++) edges += (lr[2 * i] ^ lr[2 * i - 2]) < 0;
        CHECKF(edges >= 100 && edges <= 104, "%d edges, 1099 Hz gives 102", edges);
    }
}

/* A switch keeps notes, volume and mixer exactly as they are. */
static void test_state(void)
{
    enum { N = 8192 };
    for (int pass = 0; pass < 2; pass++) {
        int16_t *out = pass ? g_y : g_x;
        reset();
        audio_init();
        audio_set_master_volume(0.5f);
        audio_set_source_gain(AUDIO_SRC_OPL2, 150);
        audio_set_balance(-30);
        play_notes();
        audio_fill_stereo(out, N / 2);
        if (pass) {
            audio_output_set_device(C_ID);
            audio_output_set_latency(AUDIO_LATENCY_VERY_HIGH);
            CHECK(playing() == DEV_C && t.frames == 2048);
        }
        audio_fill_stereo(out + N, N / 2);
    }
    int loud = 0;
    for (int i = 0; i < 2 * N; i++) loud += g_x[i] > 1000 || g_x[i] < -1000;
    CHECKF(loud > N / 4, "the notes sound (%d samples)", loud);
    CHECK(memcmp(g_x, g_y, sizeof g_x) == 0);
    CHECK(audio_get_master_volume() == 50 && audio_get_source_gain(AUDIO_SRC_OPL2) == 150);

    /* With mute: still muted after every kind of switch. */
    audio_set_mute_source(AUDIO_MUTE_MINIMIZED, 1);
    audio_set_master_mute(1);
    t.there[DEV_C] = 0;
    wait_ms(3000);
    CHECK(playing() == DEV_DEFAULT);
    CHECK(audio_mute_sources() == (AUDIO_MUTE_USER | AUDIO_MUTE_MINIMIZED));
    audio_set_mute_source(AUDIO_MUTE_MINIMIZED, 0);
    audio_set_master_mute(0);
}

/* Without a stream the ring is emptied and registers stay current. */
static void test_pump(void)
{
    reset();
    t.broken[DEV_DEFAULT] = 1;
    audio_init();
    for (int i = 0; i < 20000; i++) {
        audio_sound_port_out8(0xC0, (uint8_t)(0x90 | (i & 15)));
        if (i % 100 == 0) wait_ms(10);
    }
    wait_ms(20);
    CHECKF(g_ev_dropped == 0 && g_ev_head == g_ev_tail, "%lu dropped", g_ev_dropped);
    CHECK(g_tandy.vol[0] == (19999 & 15));

    /* A long pause of the game does not cause a long catch-up. */
    g_meter_src[AUDIO_SRC_SPEAKER] = 0;
    audio_set_speaker(1, 1000);
    double before = g_phase;
    t.ms += 3600000;
    audio_output_service();
    CHECK(g_phase >= 0.0 && g_phase < 1.0 && before == 0.0);
    audio_set_speaker(0, 0);

    /* The stream takes over from there. */
    t.broken[DEV_DEFAULT] = 0;
    audio_output_set_latency(AUDIO_LATENCY_HIGH);
    CHECK(playing() == DEV_DEFAULT);
    unsigned tail = g_ev_tail;
    audio_sound_port_out8(0xC0, 0x90);
    wait_ms(1000);
    CHECK(g_ev_tail == tail);       /* only the stream reads now */
}

int main(void)
{
    test_default();
    test_no_device();
    test_choose();
    test_unplug();
    test_renamed();
    test_on_open();
    test_unusable();
    test_one_at_a_time();
    test_latency();
    test_slow_stop();
    test_short_notes();
    test_state();
    test_pump();
    reset();
    return ht_finish("audio_output");
}
