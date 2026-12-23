/*
 * audio_render.c - render a synthetic register trace through src/recomp/audio.c.
 *
 * Usage: audio_render <trace.txt> <out.raw> <default|reference> [stereo]
 * Trace lines: "P <port hex> <value hex>" (sound-card port write),
 * "S <Hz>" (PC speaker on, 0 = off) or "W <ms>" (render that much audio).  Output is 44.1 kHz mono int16 host-endian
 * PCM.  "stereo" renders through the output stage, fails unless both channels
 * are equal, and writes one of them.  Built by tools/audio_fidelity.py with AUDIO_OFFLINE_TEST; no audio
 * device is opened and no game data is used.
 */
#include "runtime16.h"
#ifndef AUDIO_RENDER_NO_STEREO
#include "audio_mixer.h"
#endif
#include <stdio.h>
#include <string.h>

int trace_enabled(void) { return 0; }
void trace_log(const char *fmt, ...) { (void)fmt; }

int main(int argc, char **argv)
{
    if (argc != 4 && argc != 5) return 2;
    FILE *in = fopen(argv[1], "r");
    FILE *out = fopen(argv[2], "wb");
    if (!in || !out) return 2;
    audio_offline_reset();
#ifndef AUDIO_RENDER_NO_REFERENCE
    audio_set_reference_synth(strcmp(argv[3], "reference") == 0);
#endif
    char line[128];
    static int16_t buf[441];
    while (fgets(line, sizeof line, in)) {
        unsigned a, b;
        if (sscanf(line, "P %x %x", &a, &b) == 2) {
            if (!audio_sound_port_out8((uint16_t)a, (uint8_t)b)) return 3;
        } else if (sscanf(line, "S %u", &a) == 1) {
            audio_set_speaker(a != 0, a);
        } else if (sscanf(line, "W %u", &a) == 1) {
            for (unsigned n = a * 441u / 10u; n; ) {
                unsigned k = n < 441u ? n : 441u;
                if (argc == 5) {
#ifndef AUDIO_RENDER_NO_STEREO
                    static int16_t lr[882];
                    audio_offline_render_stereo(lr, k);
                    for (unsigned i = 0; i < k; i++) {
                        if (lr[2 * i] != lr[2 * i + 1]) return 5;
                        buf[i] = lr[2 * i];
                    }
#else
                    return 2;
#endif
                } else {
                    audio_offline_render(buf, k);
                }
                if (fwrite(buf, sizeof buf[0], k, out) != k) return 4;
                n -= k;
            }
        }
    }
    fclose(in);
    return fclose(out) ? 4 : 0;
}
