/*
 * arch_fixture.c - digests that must be the same on every host CPU.
 *
 * Runs the 16-bit CPU helpers, the video HAL, the PNG writer and the offline
 * audio synthesis on fixed pseudo-random input and prints one digest per area.
 * tools/arch_fixture_test.py compares them with the values recorded on x64.
 * Needs no game files or lifted code.
 */
#include "recomp/cpu.h"
#include "recomp/runtime16.h"
#include "recomp/host/png_write.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Runtime stubs so video.c and audio.c link on their own. */
int trace_enabled(void) { return 0; }
void trace_log(const char *fmt, ...) { (void)fmt; }
const char *runtime_current_fn(void) { return ""; }
int lowmem_read8(CPU *cpu, uint32_t addr, uint8_t *out)
{
    (void)cpu; (void)addr; (void)out;
    return 0;
}
int lowmem_write8(CPU *cpu, uint32_t addr, uint8_t val)
{
    (void)cpu; (void)addr; (void)val;
    return 0;
}

static CPU g_cpu;
static uint8_t g_mem[MEM_SIZE];
static uint8_t g_rgb[1024 * 1024 * 3];
static int16_t g_pcm[22050];

/* Values are hashed byte by byte in a fixed order, never as host memory. */
static uint64_t g_hash;
static void hash_begin(void) { g_hash = 14695981039346656037ULL; }
static void hash8(uint8_t v)
{
    g_hash ^= v;
    g_hash *= 1099511628211ULL;
}
static void hash32(uint32_t v)
{
    for (int i = 0; i < 4; i++) hash8((uint8_t)(v >> (8 * i)));
}
static void hash_end(const char *name)
{
    printf("%s %016llx\n", name, (unsigned long long)g_hash);
}

static uint32_t g_rand;
static uint32_t next_rand(void)
{
    g_rand ^= g_rand << 13;
    g_rand ^= g_rand >> 17;
    g_rand ^= g_rand << 5;
    return g_rand;
}

static void hash_conditions(void)
{
    uint32_t bits = 0;
    for (int op = 0; op < 16; op++)
        bits |= (uint32_t)(cc_dyn(&g_cpu, (uint8_t)op) != 0) << op;
    hash32(bits);
    hash32(g_cpu.flags);
}

static void fixture_flags8(void)
{
    hash_begin();
    for (unsigned a = 0; a < 256; a++) {
        for (unsigned b = 0; b < 256; b++) {
            for (unsigned carry = 0; carry < 2; carry++) {
                uint16_t in = (uint16_t)(0x0002 | carry);
                g_cpu.flags = in;
                hash8(flags_add8(&g_cpu, (uint8_t)a, (uint8_t)b));
                hash_conditions();
                g_cpu.flags = in;
                hash8(flags_sub8(&g_cpu, (uint8_t)a, (uint8_t)b));
                hash_conditions();
                g_cpu.flags = in;
                hash32(flags_adc(&g_cpu, a, b, 8));
                hash_conditions();
                g_cpu.flags = in;
                hash32(flags_sbb(&g_cpu, a, b, 8));
                hash_conditions();
            }
        }
    }
    hash_end("cpu_flags8");
}

static void fixture_flags_wide(void)
{
    static const uint32_t edge[] = {
        0, 1, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF,
        0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu
    };
    const unsigned edges = sizeof edge / sizeof edge[0];
    hash_begin();
    g_rand = 0x51E2C4F1u;
    for (unsigned i = 0; i < 200000; i++) {
        uint32_t a = i < edges * edges ? edge[i / edges] : next_rand();
        uint32_t b = i < edges * edges ? edge[i % edges] : next_rand();
        uint16_t in = (uint16_t)(0x0002 | (i & 1));
        g_cpu.flags = in;
        hash32(flags_add16(&g_cpu, (uint16_t)a, (uint16_t)b));
        hash_conditions();
        hash32(flags_sub16(&g_cpu, (uint16_t)a, (uint16_t)b));
        hash_conditions();
        g_cpu.flags = in;
        hash32(flags_adc(&g_cpu, a, b, 16));
        hash_conditions();
        g_cpu.flags = in;
        hash32(flags_sbb(&g_cpu, a, b, 16));
        hash_conditions();
        hash32(flags_add32(&g_cpu, a, b));
        hash_conditions();
        hash32(flags_sub32(&g_cpu, a, b));
        hash_conditions();
        g_cpu.flags = in;
        hash32(flags_adc(&g_cpu, a, b, 32));
        hash_conditions();
        g_cpu.flags = in;
        hash32(flags_sbb(&g_cpu, a, b, 32));
        hash_conditions();
        flags_logic16(&g_cpu, (uint16_t)(a & b));
        hash_conditions();
    }
    hash_end("cpu_flags_wide");
}

static void fixture_bcd(void)
{
    hash_begin();
    for (unsigned ax = 0; ax < 0x10000; ax += 0x101 - 0xF0) {
        for (unsigned f = 0; f < 4; f++) {
            uint16_t in = (uint16_t)(2 | ((f & 1) ? FLAG_CF : 0) |
                                     ((f & 2) ? FLAG_AF : 0));
            for (int op = 0; op < 6; op++) {
                g_cpu.ax = (uint16_t)ax;
                g_cpu.flags = in;
                switch (op) {
                case 0: bcd_daa(&g_cpu); break;
                case 1: bcd_das(&g_cpu); break;
                case 2: bcd_aaa(&g_cpu); break;
                case 3: bcd_aas(&g_cpu); break;
                case 4: bcd_aam(&g_cpu, 10); break;
                default: bcd_aad(&g_cpu, 10); break;
                }
                hash32(g_cpu.ax);
                hash32(g_cpu.flags);
            }
        }
    }
    hash_end("cpu_bcd");
}

/* Register halves, unaligned words and offsets that wrap at 64 KB. */
static void fixture_memory(void)
{
    hash_begin();
    g_rand = 0x0BADF00Du;
    g_cpu.ss = 0x3001;
    g_cpu.sp = 0x0101;
    for (unsigned i = 0; i < 200000; i++) {
        uint32_t v = next_rand();
        uint16_t seg = (uint16_t)(0x1000 + (next_rand() & 0x3FFF));
        uint16_t off = (uint16_t)next_rand();
        if ((i & 63) == 0) off = (uint16_t)(0xFFFD + (i >> 6) % 3);
        g_cpu.eax = v;
        g_cpu.al = (uint8_t)(g_cpu.ah + 1);
        g_cpu.esi = v;
        g_cpu.si = (uint16_t)(g_cpu.si + 0x8001);
        hash32(g_cpu.eax);
        hash32(g_cpu.esi);
        mem_write16(&g_cpu, seg, off, g_cpu.ax);
        mem_write32(&g_cpu, seg, (uint16_t)(off + 3), v);
        hash32(mem_read16(&g_cpu, seg, (uint16_t)(off + 1)));
        hash32(mem_read32(&g_cpu, seg, (uint16_t)(off + 1)));
        push16(&g_cpu, (uint16_t)v);
        push32(&g_cpu, v);
        hash32(pop32(&g_cpu));
        hash32(pop16(&g_cpu));
    }
    for (uint32_t i = 0; i < 0xA0000; i++) hash8(g_mem[i]);
    hash_end("cpu_memory");
}

static void hash_frame(void)
{
    int w = 0, h = 0;
    video_get_size(&w, &h);
    hash32((uint32_t)w);
    hash32((uint32_t)h);
    if (w <= 0 || h <= 0 || (size_t)w * (size_t)h * 3 > sizeof g_rgb) return;
    video_render_rgb(&g_cpu, g_rgb);
    for (size_t i = 0; i < (size_t)w * (size_t)h * 3; i++) hash8(g_rgb[i]);
}

static void fixture_video(void)
{
    hash_begin();
    g_rand = 0x7E57F00Du;
    video_init();
    video_set_mode(0x10);
    for (unsigned i = 0; i < 300000; i++) {
        uint32_t r = next_rand();
        if ((i & 7) == 0) {
            /* Graphics controller 0..5 and 8, then the sequencer map mask. */
            static const uint8_t regs[] = { 0, 1, 2, 3, 4, 5, 8 };
            uint8_t reg = regs[(r >> 8) % 7];
            uint8_t val = (uint8_t)(r >> 16);
            if (reg == 5) val = (uint8_t)(val % 3);
            video_port_out8(&g_cpu, 0x3CE, reg);
            video_port_out8(&g_cpu, 0x3CF, val);
            video_port_out8(&g_cpu, 0x3C4, 2);
            video_port_out8(&g_cpu, 0x3C5, (uint8_t)((r >> 24) & 15));
        }
        uint16_t off = (uint16_t)(r % 28000);
        hash8(mem_read8(&g_cpu, 0xA000, off));
        mem_write16(&g_cpu, 0xA000, off, (uint16_t)next_rand());
    }
    hash_frame();
    hash_end("video_planar");

    hash_begin();
    uint8_t *png = NULL;
    size_t len = 0;
    if (png_encode_rgb(g_rgb, 640, 350, &png, &len) == 0)
        for (size_t i = 0; i < len; i++) hash8(png[i]);
    free(png);
    hash_end("png_snapshot");

    hash_begin();
    video_set_mode(0x13);
    for (unsigned i = 0; i < 768; i++) {
        if (i == 0) video_port_out8(&g_cpu, 0x3C8, 0);
        video_port_out8(&g_cpu, 0x3C9, (uint8_t)(next_rand() & 63));
    }
    for (unsigned i = 0; i < 64000; i++)
        mem_write8(&g_cpu, 0xA000, (uint16_t)i, (uint8_t)next_rand());
    hash_frame();
    hash_end("video_linear");
}

static void hash_audio(const char *name)
{
    hash_begin();
    audio_offline_render(g_pcm, sizeof g_pcm / sizeof g_pcm[0]);
    for (size_t i = 0; i < sizeof g_pcm / sizeof g_pcm[0]; i++)
        hash32((uint16_t)g_pcm[i]);
    hash_end(name);
}

static void out_pair(uint16_t port, uint8_t reg, uint8_t val)
{
    audio_sound_port_out8(port, reg);
    audio_sound_port_out8((uint16_t)(port + 1), val);
}

static void fixture_audio(void)
{
    audio_offline_reset();
    audio_set_speaker(1, 443);
    hash_audio("audio_speaker");

    static const uint8_t opl[][2] = {
        { 0x01, 0x20 }, { 0xBD, 0xC0 }, { 0x20, 0xE1 }, { 0x23, 0x61 },
        { 0x40, 0x1A }, { 0x43, 0x00 }, { 0x60, 0xA4 }, { 0x63, 0x93 },
        { 0x80, 0x37 }, { 0x83, 0x48 }, { 0xC0, 0x0A }, { 0xE0, 0x01 },
        { 0xE3, 0x02 }, { 0xA0, 0x41 }, { 0xB0, 0x32 },
        { 0x21, 0x02 }, { 0x24, 0x01 }, { 0x41, 0x4F }, { 0x44, 0x08 },
        { 0x61, 0xF2 }, { 0x64, 0x75 }, { 0x81, 0x24 }, { 0x84, 0x36 },
        { 0xC1, 0x0D }, { 0xA1, 0x98 }, { 0xB1, 0x2D },
    };
    audio_offline_reset();
    for (size_t i = 0; i < sizeof opl / sizeof opl[0]; i++)
        out_pair(0x388, opl[i][0], opl[i][1]);
    hash_audio("audio_opl2");

    static const uint8_t ay[][2] = {
        { 0x00, 0xFE }, { 0x01, 0x00 }, { 0x02, 0x9B }, { 0x03, 0x01 },
        { 0x04, 0x35 }, { 0x05, 0x02 }, { 0x06, 0x0C }, { 0x07, 0x28 },
        { 0x08, 0x1F }, { 0x09, 0x0B }, { 0x0A, 0x10 }, { 0x0B, 0x40 },
        { 0x0C, 0x03 }, { 0x0D, 0x0E },
    };
    audio_offline_reset();
    for (size_t i = 0; i < sizeof ay / sizeof ay[0]; i++)
        out_pair(0x220, ay[i][0], ay[i][1]);
    hash_audio("audio_ay8930");

    static const uint8_t tandy[] = {
        0x8E, 0x0F, 0x92, 0xA5, 0x15, 0xB4, 0xC3, 0x2A, 0xD6, 0xE5, 0xF3
    };
    audio_offline_reset();
    for (size_t i = 0; i < sizeof tandy; i++)
        audio_sound_port_out8(0xC0, tandy[i]);
    hash_audio("audio_sn76489");
}

int main(void)
{
    cpu_init(&g_cpu);
    g_cpu.mem = g_mem;
    video_init();
    fixture_flags8();
    fixture_flags_wide();
    fixture_bcd();
    fixture_memory();
    fixture_video();
    fixture_audio();
    return 0;
}
