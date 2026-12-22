#!/usr/bin/env python3
"""Objective A/B checks for the synthesized sound modes (docs/AUDIO.md).

Every fixture is a synthetic register trace defined in this file.  No game
audio, music data or captured game traffic is used.

  --check      render each fixture with the default and the opt-in
               `reference-audio` synth, compare pitch, spectrum and envelope with
               the reference, and enforce limits (game-free, needs a C compiler)
  --selftest   check the metrics themselves on generated signals (no compiler)
  --capture    replay the OPL2/SN76489 fixtures in headless dosbox-automation,
               record its mixer and rewrite tools/audio_fidelity_ref.json
  --baseline REF   prove both synths are byte-identical to audio.c at REF, in
                   mono and on both stereo channels

References: OPL2 and SN76489 features come from dosbox-automation recordings.
DOSBox has no AY8930, so that chip uses `ay_model`, a direct implementation of
the documented register equations.  That is a check against documentation, not
against another emulator or hardware.
"""
from __future__ import annotations

import argparse
import array
import cmath
import concurrent.futures
import json
import math
import os
import secrets
import shutil
import socket
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.request
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REF_JSON = Path(__file__).resolve().parent / "audio_fidelity_ref.json"
WORK = ROOT / "work" / "audio_fidelity"
DEFAULT_DOSBOX = os.environ.get(
    "SIMEARTH_DOSBOX_AUTOMATION",
    os.environ.get("SIMEARTH_DOSBOX",
                   r"C:\Users\steph\Documents\tools\dosbox-automation\dosbox.exe"))
HOST_SR = 44100
AY_CLOCK = 1789772.5

# ---- synthetic fixtures ---------------------------------------------------
# An event is (port, value) or ("wait", milliseconds; multiples of 10).


def opl(*regs):
    return [e for r, v in regs for e in ((0x388, r), (0x389, v))]


def opl_voice(mod_tl=0x3F, car_tl=0, fbcon=0, mod=(0x21, 0xF0, 0x0F),
              car=(0x21, 0xF0, 0x0F), wave=0):
    """Channel 0 patch; mod/car = (0x20 flags, 0x60 AR/DR, 0x80 SL/RR)."""
    return opl((0x01, 0x20), (0xBD, 0), (0x20, mod[0]), (0x23, car[0]),
               (0x40, mod_tl), (0x43, car_tl), (0x60, mod[1]), (0x63, car[1]),
               (0x80, mod[2]), (0x83, car[2]), (0xC0, fbcon),
               (0xE0, 0), (0xE3, wave))


def opl_key(on, fnum=0x244, block=4):       # 0x244 / block 4 = 440 Hz
    return opl((0xA0, fnum & 0xFF),
               (0xB0, (0x20 if on else 0) | block << 2 | fnum >> 8))


def wait(ms):
    return [("wait", ms)]


def opl_note(ms=800, tail=0, **kw):
    return opl_voice(**kw) + opl_key(1) + wait(ms) + opl_key(0) + wait(tail)


def psg_tone(ch, period, vol):
    return [(0xC0, 0x90 | ch << 5 | vol), (0xC0, 0x80 | ch << 5 | period & 15),
            (0xC0, period >> 4)]


def ay(*regs):
    return [e for r, v in regs for e in ((0x220, r), (0x221, v))]


AY_EXP = ay((0x0D, 0xB0), (6, 4), (7, 4), (8, 4), (0x0D, 0xA0))

# name -> (chip, kind, nominal Hz or None, events)
FIXTURES = {
    "opl_sine": ("opl2", "tone", 440.0, opl_note()),
    "opl_fm_light": ("opl2", "tone", 440.0, opl_note(mod_tl=0x20)),
    "opl_fm_strong": ("opl2", "tone", 440.0, opl_note(mod_tl=0x10)),
    "opl_feedback3": ("opl2", "tone", 440.0,
                      opl_note(mod_tl=0x18, fbcon=3 << 1)),
    "opl_feedback5": ("opl2", "tone", 440.0,
                      opl_note(mod_tl=0x18, fbcon=5 << 1)),
    "opl_wave1": ("opl2", "tone", 440.0, opl_note(wave=1)),
    "opl_wave2": ("opl2", "tone", 880.0, opl_note(wave=2)),
    "opl_wave3": ("opl2", "tone", 880.0, opl_note(wave=3)),
    # AR13 attack, then decay to SL 4 and percussive release.
    "opl_env_ar13": ("opl2", "env", 440.0,
                     opl_note(1200, 300, car=(0x01, 0xD5, 0x46))),
    "opl_env_ar8": ("opl2", "env", 440.0,
                    opl_note(1000, 500, car=(0x21, 0x84, 0x67))),
    # Re-key while the slow release is still audible.
    "opl_retrigger": ("opl2", "env", 440.0,
                      opl_voice(car=(0x21, 0x60, 0x04)) +
                      (opl_key(1) + wait(400) + opl_key(0) + wait(100)) * 3),
    "opl_tremolo": ("opl2", "env", 440.0,
                    opl_voice(car=(0xA1, 0xF0, 0x0F)) + opl((0xBD, 0x80)) +
                    opl_key(1) + wait(1200) + opl_key(0)),
    # The same carrier alone, then with an equally loud additive modulator.
    "opl_additive": ("opl2", "env", 440.0,
                     opl_note(300) + opl((0x40, 0), (0x20, 0x22), (0xC0, 1)) +
                     opl_key(1) + wait(300) + opl_key(0)),
    # 3, 1.5 and 6 dB per octave key scaling over four octaves.
    "opl_ksl": ("opl2", "env", 440.0, opl_voice() +
                [e for ksl in (0x00, 0x40, 0x80, 0xC0) for blk in (2, 4, 6)
                 for e in opl((0x43, ksl)) + opl_key(1, block=blk) + wait(80)] +
                opl_key(0)),
    "sn_tone": ("sn76489", "tone", 3579545 / 32 / 254,
                psg_tone(0, 254, 0) + wait(800) + [(0xC0, 0x9F)]),
    "sn_tone_high": ("sn76489", "tone", 3579545 / 32 / 40,
                     psg_tone(0, 40, 0) + wait(800) + [(0xC0, 0x9F)]),
    "sn_volume": ("sn76489", "env", 440.0,
                  # DOSBox clamps steps 0 and 1 to the same level, so it is
                  # no reference for them; compare 2..15.
                  psg_tone(0, 254, 2) + wait(100) +
                  [e for v in range(3, 16)
                   for e in [(0xC0, 0x90 | v)] + wait(100)]),
    "sn_noise_white": ("sn76489", "noise", None,
                       [(0xC0, 0xE4), (0xC0, 0xF0)] + wait(1500) +
                       [(0xC0, 0xFF)]),
    "sn_noise_periodic": ("sn76489", "tone", 3579545 / 512 / 15,
                          [(0xC0, 0xE0), (0xC0, 0xF0)] + wait(800) +
                          [(0xC0, 0xFF)]),
    # Noise clocked by tone 2, restarted every 10 ms by rewriting the control
    # register (which reloads the shift register).
    "sn_noise_restart": ("sn76489", "noise", None,
                         [(0xC0, 0xF0)] +
                         ([(0xC0, 0xE4)] + wait(10)) * 100 + [(0xC0, 0xFF)]),
    "ay_tone": ("ay8930", "tone", AY_CLOCK / 8 / 508,
                AY_EXP + ay((7, 0xFE), (0, 508 & 255), (1, 508 >> 8), (8, 31)) +
                wait(800) + ay((8, 0))),
    "ay_tone_high": ("ay8930", "tone", AY_CLOCK / 8 / 80,
                     AY_EXP + ay((7, 0xFE), (0, 80), (1, 0), (8, 31)) +
                     wait(800) + ay((8, 0))),
    "ay_volume": ("ay8930", "env", 440.0,
                  AY_EXP + ay((7, 0xFE), (0, 508 & 255), (1, 508 >> 8)) +
                  [e for v in range(31, -1, -2) for e in ay((8, v)) + wait(60)]),
    "ay_envelope": ("ay8930", "env", 440.0,
                    AY_EXP + ay((7, 0xFE), (0, 508 & 255), (1, 508 >> 8),
                                (0x0B, 0), (0x0C, 14), (8, 0x20),
                                (0x0D, 0xA9)) + wait(700)),
    # Compatibility mode has 4-bit volumes with the envelope flag in bit 4.
    "ay_compat_volume": ("ay8930", "env", 440.0,
                         ay((0x0D, 0), (7, 0xFE), (0, 254), (1, 0)) +
                         [e for v in range(15, -1, -1)
                          for e in ay((8, v)) + wait(60)]),
}

# Allowed error for the reference preset: pitch cents, spectrum dB, envelope dB.
LIMITS = {"tone": (3.0, 1.0, None), "noise": (None, 1.5, None),
          "env": (None, None, 1.0)}

# ---- metrics --------------------------------------------------------------


def fft(x):
    n = len(x)
    out = [complex(v) for v in x]
    j = 0
    for i in range(1, n):
        bit = n >> 1
        while j & bit:
            j ^= bit
            bit >>= 1
        j |= bit
        if i < j:
            out[i], out[j] = out[j], out[i]
    size = 2
    while size <= n:
        half = size // 2
        tw = [cmath.exp(-2j * math.pi * k / size) for k in range(half)]
        for s in range(0, n, size):
            for k in range(half):
                a = out[s + k]
                b = out[s + k + half] * tw[k]
                out[s + k] = a + b
                out[s + k + half] = a - b
        size *= 2
    return out


def power(x, sr):
    """Hann-windowed power spectrum of the largest power-of-two prefix."""
    n = 1 << (len(x).bit_length() - 1)
    n = min(n, 32768)
    mean = sum(x[:n]) / n
    w = [(v - mean) * (0.5 - 0.5 * math.cos(2 * math.pi * i / n))
         for i, v in enumerate(x[:n])]
    return [abs(c) ** 2 for c in fft(w)[:n // 2]], sr / n


def peak_hz(p, df, near):
    """Interpolated spectral peak within a semitone of `near`."""
    lo, hi = int(near * 0.944 / df), int(near * 1.06 / df) + 1
    k = max(range(max(lo, 1), hi + 1), key=p.__getitem__)
    a, b, c = (math.log(p[i] + 1e-30) for i in (k - 1, k, k + 1))
    d = a - 2 * b + c
    return (k + (0.5 * (a - c) / d if d else 0.0)) * df


def db(x, floor):
    return max(10 * math.log10(x), floor) if x > 0 else floor


def harmonics(p, df, f0, count=12):
    e = []
    for h in range(1, count + 1):
        if h * f0 > 15000:
            break
        k = round(h * f0 / df)
        e.append(sum(p[k - 4:k + 5]))
    total = sum(e) or 1.0
    return [round(db(v / total, -50.0), 2) for v in e]


def alias_db(p, df, f0):
    """Energy between the harmonics (folded aliases) relative to the total."""
    stray = sum(p[k] for k in range(int(100 / df), int(15000 / df))
                if abs(k * df / f0 - round(k * df / f0)) * f0 > 6 * df)
    return round(db(stray / sum(p[3:]), -99.0), 1)


def noise_bands(p, df):
    e, f = [], 200.0
    while f < 12000:
        hi = f * 2 ** 0.5
        ks = range(int(f / df), int(hi / df))
        e.append(sum(p[k] for k in ks) / len(ks))
        f = hi
    total = sum(e) or 1.0
    return [round(db(v / total, -50.0), 2) for v in e]


def trim(x, sr):
    """Drop the leading silence (capture start-up)."""
    # DC offsets are removed by differencing; the threshold is relative.
    d = [abs(x[i] - x[i - 1]) for i in range(1, len(x))]
    top = max(d, default=0)
    if not top:
        raise ValueError("silent signal")
    return x[next(i for i, v in enumerate(d) if v > top * 0.02):]


def envelope(x, sr, seconds):
    """AC level every 10 ms (30 ms Hann windows), dB below the maximum."""
    size = int(sr * 0.03)
    win = [0.5 - 0.5 * math.cos(2 * math.pi * i / size) for i in range(size)]
    norm, out = sum(win), []
    x = [0.0] * (size // 2) + list(x) + [0.0] * size
    for i in range(int(seconds * 100)):
        w = x[int(i * sr / 100):int(i * sr / 100) + size]
        if len(w) < size:
            out.append(0.0)
            continue
        m = sum(map(lambda a, b: a * b, w, win)) / norm
        out.append(sum(map(lambda a, b: (a - m) ** 2 * b, w, win)) / norm)
    top = max(out) or 1.0
    return [round(db(v / top, -45.0), 2) for v in out]


def length(events):
    return sum(v for p, v in events if p == "wait") / 1000


def features(name, x, sr):
    chip, kind, hz, events = FIXTURES[name]
    x = trim(x, sr)
    out = {}
    if kind == "env":
        out["envelope_db"] = envelope(x, sr, length(events))
        return out
    # Skip the attack, stay clear of the final key-off.
    seg = x[int(sr * 0.05):int(sr * (length(events) - 0.02))]
    p, df = power(seg, sr)
    if kind == "tone":
        out["pitch_hz"] = round(peak_hz(p, df, hz), 3)
        out["spectrum_db"] = harmonics(p, df, out["pitch_hz"])
        out["alias_db"] = alias_db(p, df, out["pitch_hz"])
    else:
        # Average short blocks so random noise gives a stable estimate.
        n, acc = 4096, None
        for i in range(0, len(seg) - n + 1, n):
            q, df = power(seg[i:i + n], sr)
            acc = q if acc is None else [a + b for a, b in zip(acc, q)]
        out["spectrum_db"] = noise_bands(acc, df)
    return out


def compare(got, ref):
    """Errors as (pitch cents, mean |spectrum| dB, mean |envelope| dB)."""
    cents = spec = env = None
    if "pitch_hz" in ref:
        cents = abs(1200 * math.log2(got["pitch_hz"] / ref["pitch_hz"]))
    if "spectrum_db" in ref:
        pairs = [(a, b) for a, b in zip(got["spectrum_db"], ref["spectrum_db"])
                 if max(a, b) > -40]
        spec = sum(abs(a - b) for a, b in pairs) / len(pairs)
    if "envelope_db" in ref:
        a, b = got["envelope_db"], ref["envelope_db"]

        def diff(s):
            pr = [(a[i + s], b[i]) for i in range(len(b)) if 0 <= i + s < len(a)]
            return sum(abs(u - v) for u, v in pr) / len(pr)
        # +/-20 ms absorbs onset-detection differences.
        env = min(diff(s) for s in range(-2, 3))
    return cents, spec, env


# ---- AY8930 equation model -------------------------------------------------


def ay_model(events, sr=48000):
    """One-tone AY8930 output from documented register equations.

    Runs at clock/8 and box-averages to `sr`.  The expanded-mode tone rate
    (clock / 8 / period) follows Lovelock's pitch convention; see docs/AUDIO.md
    for why that factor is not independently verified.
    """
    rate = AY_CLOCK / 8
    reg, bank, mode = {}, {}, 0
    duty = (1, 2, 4, 8, 16, 24, 28, 30, 31)
    latch = 0
    phase = 0.0
    env_t, env_shape = 0, 0
    out, acc, cnt, pos = [], 0.0, 0, 0.0
    for port, val in events:
        if port == 0x220:
            latch = val & 15
        elif port == 0x221:
            if latch == 13:
                expanded = val >> 5 == 5
                if expanded != (mode >> 5 == 5):
                    reg, bank = {}, {}
                mode, env_t, env_shape = val, 0, val & 15
            elif mode >> 4 == 0xB:
                bank[latch] = val
            else:
                reg[latch] = val
        else:
            expanded = mode >> 5 == 5
            hi = reg.get(1, 0)
            period = max(1, reg.get(0, 0) | (hi if expanded else hi & 15) << 8)
            high = duty[min(bank.get(6, 0), 8)] / 32 if expanded else 0.5
            inc = (1.0 if expanded else 0.5) / period
            ep = max(1, reg.get(11, 0) | reg.get(12, 0) << 8)
            amp = reg.get(8, 0)
            assert reg.get(7) == 0xFE and env_shape in (0, 9)
            for _ in range(round(rate * val / 1000)):
                if amp & (0x20 if expanded else 0x10):
                    vol = max(0, 31 - env_t // ep)      # one-shot decay
                    env_t += 1
                    if not expanded:
                        vol = vol >> 1
                else:
                    vol = amp & (31 if expanded else 15)
                if not expanded and vol:                # 16 levels, 3 dB apart
                    vol = 2 * vol + 1
                phase = (phase + inc) % 1.0
                gain = 10 ** (-1.5 * (31 - vol) / 20) if vol else 0.0
                acc += gain if phase < high else -gain
                cnt += 1
                pos += sr
                if pos >= rate:
                    pos -= rate
                    out.append(acc / cnt)
                    acc, cnt = 0.0, 0
    return out, sr


# The PC speaker has no DOSBox reference; --baseline compares these too.
SPEAKER = [("speaker", 440), *wait(200), ("speaker", 298295), *wait(30),
           ("speaker", 1234), *wait(30), ("speaker", 5000), *wait(50),
           ("speaker", 0), *wait(40), ("speaker", 20), *wait(120)]
BASELINE_ONLY = {
    "speaker": ("speaker", "tone", 0, SPEAKER),
    "speaker_mixed": ("speaker", "tone", 0,
                      opl_voice() + opl_key(1) + psg_tone(0, 254, 3) + SPEAKER),
}


# ---- host renderer -----------------------------------------------------------


def build(exe, audio_c):
    exe.parent.mkdir(parents=True, exist_ok=True)
    inc = ["src", "src/recomp"]
    text = Path(audio_c).read_text(encoding="utf-8")
    defs = ["AUDIO_OFFLINE_TEST"]
    if "audio_set_reference_synth" not in text:     # older baselines
        defs.append("AUDIO_RENDER_NO_REFERENCE")
    if "audio_offline_render_stereo" not in text:
        defs.append("AUDIO_RENDER_NO_STEREO")
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from audio_test import find_vcvars
    vc = find_vcvars() if os.name == "nt" else None
    if vc:
        obj = exe.parent / (exe.stem + "_obj")
        obj.mkdir(exist_ok=True)
        bat = exe.with_suffix(".bat")
        bat.write_text(
            f'@echo off\r\ncall "{vc}" >nul 2>&1\r\ncl /nologo /O2 /std:c11 '
            + " ".join(f"/D{d}" for d in defs) + " "
            + " ".join(f"/I {i}" for i in inc)
            + f' "/Fe:{exe}" "/Fo:{obj}\\\\" tools\\audio_render.c "{audio_c}"\r\n',
            encoding="ascii")
        cmd = ["cmd", "/c", str(bat)]
    else:
        gcc = shutil.which("gcc") or shutil.which("cc") or \
            r"C:\msys64\ucrt64\bin\gcc.exe"
        cmd = [gcc, "-std=c11", "-O2", "-ffp-contract=off",
               *[f"-D{d}" for d in defs],
               *[f"-I{i}" for i in inc], "-o", str(exe),
               "tools/audio_render.c", str(audio_c)]
    cp = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE,
                        stderr=subprocess.STDOUT)
    if cp.returncode or not exe.exists():
        raise SystemExit("FAIL audio_render build\n"
                         + cp.stdout.decode("latin-1", "replace"))


def render(exe, name, preset, *extra):
    trace = WORK / f"{name}.txt"
    trace.write_text("".join(
        f"W {v}\n" if p == "wait" else f"S {v}\n" if p == "speaker"
        else f"P {p:X} {v:02X}\n"
        for p, v in {**FIXTURES, **BASELINE_ONLY}[name][3]), encoding="ascii")
    raw = WORK / f"{name}_{exe.stem}_{preset}.raw"
    subprocess.run([str(exe), str(trace), str(raw), preset, *extra],
                   check=True)
    data = raw.read_bytes()
    pcm = array.array("h", data)
    with wave.open(str(raw.with_suffix(".wav")), "wb") as w:
        w.setparams((1, 2, HOST_SR, 0, "NONE", ""))
        w.writeframes(data)
    raw.unlink()
    return pcm, data


# ---- dosbox-automation capture ---------------------------------------------


def com_program(events):
    """A .COM that replays (port, value, wait) records and exits."""
    code = bytes.fromhex(
        "be0000"            # mov si, records
        "b034e643"          # PIT channel 0: mode 2, count 65536
        "31c0e640e640"
        "31db31c931ff"      # cx:bx = PIT counts left to wait, di = last count
        "ad89c2ad"          # next: dx = port, al = value
        "83faff742a"        # port FFFF: exit
        "09d27403"          # port 0: wait
        "eeebf0"            # out dx, al; jmp next
        "b400ba9c2ef7e2"    # wait: add al * 11932 counts (10 ms each)
        "01c311d1"
        "b000e643e44088c4e44086c4"  # poll: read the latched counter
        "9729f829c383d900"  # subtract the elapsed counts
        "79eaebcd"          # until negative; the overshoot carries over
        "b8004ccd21")       # exit
    code = b"\xbe" + struct.pack("<H", 0x100 + len(code)) + code[3:]
    recs = []
    for p, v in events:
        if p == "wait":
            assert v % 10 == 0
            v //= 10
            while v:
                recs.append((0, min(v, 250)))
                v -= min(v, 250)
        else:
            recs.append((p, v))
    recs.append((0xFFFF, 0))
    return code + b"".join(struct.pack("<HBB", p, v, 0) for p, v in recs)


def capture(name, dosbox, machine):
    """Replay one fixture in headless dosbox-automation; return (pcm, rate)."""
    d = WORK / "dosbox" / f"{name}_{machine}"
    if d.exists():
        shutil.rmtree(d)
    (d / "c").mkdir(parents=True)
    (d / "cap").mkdir()
    chip, _, _, events = FIXTURES[name]
    lead = [("wait", 1500)]
    if chip == "sn76489":               # DOSBox powers up at full volume
        lead = [(0xC0, v) for v in (0x9F, 0xBF, 0xDF, 0xFF)] + lead
    if chip == "sn76489":
        # The first write to a sleeping mixer channel is rendered early, so
        # wake it with a pre-roll tone that is cut off again below.
        lead += psg_tone(0, 254, 0) + wait(50) + [(0xC0, 0x9F)] + wait(300)
        marker = wait(300) + psg_tone(0, 254, 0) + wait(50) + [(0xC0, 0x9F)]
    else:
        marker = (opl((0x80, 0xFF), (0x83, 0xFF)) + wait(300) +
                  opl_note(50))
    (d / "c" / "T.COM").write_bytes(
        com_program(lead + events + marker + wait(200)))
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    token = secrets.token_hex(32)
    (d / "dosbox.conf").write_text(f"""[sdl]
output=texture
texture_renderer=software
[dosbox]
machine={machine}
[capture]
capture_dir={d / 'cap'}
[cpu]
cycles=3000
[mixer]
nosound=false
rate=48000
blocksize=4096
prebuffer=100
compressor=off
[sblaster]
sbtype=none
oplmode=opl2
opl_filter=off
[speaker]
tandy=on
tandy_filter=off
[webserver]
webserver_enabled=true
webserver_bind_address=127.0.0.1
webserver_port={port}
webserver_token_file=false
webserver_osd=false
[autoexec]
@echo off
mount c "{d / 'c'}"
c:
T.COM
""", encoding="ascii")
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
               DOSBOX_API_TOKEN=token)

    def call(path, method="GET"):
        req = urllib.request.Request(
            f"http://127.0.0.1:{port}/api/v1/{path}", method=method,
            data=b"{}" if method == "POST" else None,
            headers={"Authorization": "Bearer " + token,
                     "Content-Type": "application/json"})
        with urllib.request.urlopen(req, timeout=5) as r:
            return json.loads(r.read() or b"{}")

    with open(d / "log.txt", "wb") as log:
        proc = subprocess.Popen(
            [dosbox, "-conf", str(d / "dosbox.conf"), "-noconsole"], cwd=d,
            env=env, stdout=log, stderr=subprocess.STDOUT,
            creationflags=0x08000000 if os.name == "nt" else 0)
        try:
            deadline = time.monotonic() + 20
            while True:
                try:
                    call("status")
                    break
                except (urllib.error.URLError, OSError):
                    if time.monotonic() > deadline or proc.poll() is not None:
                        raise
                    time.sleep(0.02)
            call("capture/audio/start", "POST")
            deadline = time.monotonic() + length(events) + 20
            seen = False
            while time.monotonic() < deadline:
                running = str(call("status").get("program") or "").upper()
                seen = seen or running.startswith("T")
                if seen and not running.startswith("T"):
                    break
                time.sleep(0.1)
            call("capture/audio/stop", "POST")
            call("dosbox/shutdown", "POST")
            proc.wait(10)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait(5)
    wav = next((d / "cap").glob("*.wav"))
    with wave.open(str(wav), "rb") as w:
        ch, rate = w.getnchannels(), w.getframerate()
        assert w.getsampwidth() == 2
        pcm = array.array("h", w.readframes(w.getnframes()))
    pcm = trim(pcm[::ch], rate)
    if chip == "sn76489":
        pcm = trim(pcm[int(0.25 * rate):], rate)
    return check_timebase(pcm, rate, length(events)), rate


def check_timebase(x, sr, seconds):
    """Cut the end marker, which must start `seconds` + 300 ms after the onset.

    When emulation falls behind real time, the DOSBox mixer renders extra chip
    samples and stretches the recording.  Such a capture is rejected.
    """
    block = sr // 200
    loud = [max(x[i:i + block]) - min(x[i:i + block]) > 60
            for i in range(0, len(x) - block, block)]
    end = max(i for i, v in enumerate(loud) if v)
    while loud[end]:
        end -= 1
    start = (end + 1) / 200
    if abs(start - seconds - 0.3) > 0.015:
        raise ValueError(f"time base off by {start - seconds - 0.3:+.3f} s")
    return x[:int((start - 0.05) * sr)]


def stable_capture(name, dosbox, machine):
    """Features of a capture that a second, independent capture reproduces.

    The DOSBox mixer runs in real time, so a busy PC can put a glitch in one
    recording; two agreeing recordings with a correct time base rule that out.
    """
    seen = []
    for _ in range(25):
        try:
            got = features(name, *capture(name, dosbox, machine))
        except (OSError, ValueError) as e:      # HTTP error or bad capture
            print(f"retry {name}: {e}")
            continue
        for old in seen:
            if all(e is None or e < lim
                   for e, lim in zip(compare(got, old), (0.5, 0.15, 0.2))):
                print(f"captured {name} (attempts: {len(seen) + 1})", flush=True)
                return got
        seen.append(got)
    raise SystemExit(f"FAIL {name}: captures did not repeat; is the PC busy?")


def do_capture(dosbox, only):
    jobs = [(n, "pcjr" if FIXTURES[n][0] == "sn76489" else "svga_s3")
            for n in FIXTURES
            if FIXTURES[n][0] != "ay8930" and (not only or n in only)]
    with concurrent.futures.ThreadPoolExecutor(3) as ex:
        res = list(ex.map(lambda j: stable_capture(j[0], dosbox, j[1]), jobs))
    for r in res:       # preparation artifacts, not part of the reference
        r.pop("alias_db", None)
    doc = {"source": "dosbox-automation 0.85.1, machine=svga_s3 oplmode=opl2 "
                     "(OPL2), machine=pcjr (SN76489), filters and compressor off",
           "fixtures": {}}
    new = {j[0]: r for j, r in zip(jobs, res)}
    old = json.loads(REF_JSON.read_text(encoding="ascii"))["fixtures"] \
        if only else {}
    for name in FIXTURES:
        if name in new or name in old:
            doc["fixtures"][name] = new.get(name) or old[name]
    lines = ",\n".join(f"  {json.dumps(k)}: {json.dumps(v)}"
                       for k, v in doc["fixtures"].items())
    REF_JSON.write_text(f' {{"source": {json.dumps(doc["source"])},\n'
                        f' "fixtures": {{\n{lines}\n }}}}\n'.lstrip(),
                        encoding="ascii", newline="\n")
    print(f"wrote {REF_JSON.name}: {len(jobs)} fixtures")
    return 0


# ---- commands ---------------------------------------------------------------


def do_check(audio_c):
    WORK.mkdir(parents=True, exist_ok=True)
    exe = WORK / "audio_render.exe"
    build(exe, audio_c)
    refs = json.loads(REF_JSON.read_text(encoding="ascii"))["fixtures"]
    checks = fails = 0
    print(f"{'fixture':18} {'default: cents spec env':26} reference-audio")

    def fmt(e):
        return " ".join("    -" if v is None else f"{v:5.2f}" for v in e)

    for name, (chip, kind, _, events) in FIXTURES.items():
        ref = refs.get(name) if chip != "ay8930" else \
            features(name, *ay_model(events))
        if ref is None:
            print(f"FAIL {name}: no stored reference")
            fails += 1
            continue
        err, alias = {}, {}
        for preset in ("default", "reference"):
            pcm, data = render(exe, name, preset)
            again = render(exe, name, preset)[1]
            checks += 1
            if data != again:
                fails += 1
                print(f"FAIL {name}: {preset} render is not deterministic")
            got = features(name, pcm, HOST_SR)
            err[preset] = compare(got, ref)
            alias[preset] = got.get("alias_db")
        stray = ""
        if chip != "opl2" and kind == "tone" and "periodic" not in name:
            stray = f"  alias {alias['default']} -> {alias['reference']} dB"
            checks += 1
            if alias["reference"] > alias["default"] - 6:
                fails += 1
                print(f"FAIL {name}: averaging does not reduce aliasing")
        print(f"{name:18} {fmt(err['default']):26} {fmt(err['reference'])}"
              + stray)
        for label, value, limit in zip(("pitch cents", "spectrum dB",
                                        "envelope dB"),
                                       err["reference"], LIMITS[kind]):
            if limit is None:
                continue
            checks += 1
            if value > limit:
                fails += 1
                print(f"FAIL {name}: {label} error {value:.2f} > {limit}")
    print(f"audio_fidelity: {checks} checks, {fails} failures")
    return 1 if fails else 0


def do_baseline(ref):
    WORK.mkdir(parents=True, exist_ok=True)
    old = WORK / "audio_baseline.c"
    old.write_bytes(subprocess.run(
        ["git", "show", f"{ref}:src/recomp/audio.c"], cwd=ROOT, check=True,
        stdout=subprocess.PIPE).stdout)
    a, b = WORK / "render_old.exe", WORK / "render_new.exe"
    build(a, old)
    build(b, ROOT / "src/recomp/audio.c")
    presets = ["default"]
    if b"audio_set_reference_synth" in old.read_bytes():
        presets.append("reference")
    bad = 0
    names = [*FIXTURES, *BASELINE_ONLY]
    for preset in presets:
        for n in names:
            want = render(a, n, preset)[1]
            for extra in ((), ("stereo",)):
                if render(b, n, preset, *extra)[1] != want:
                    bad += 1
                    print(f"FAIL {n}: {preset} {'stereo' if extra else 'mono'} "
                          f"output differs from {ref}")
    print(f"audio_fidelity baseline {ref}: {len(names)} fixtures, "
          f"{'/'.join(presets)}, mono and both stereo channels, {bad} differ")
    return 1 if bad else 0


def do_selftest():
    sr, n = 44100, 44100
    res = []

    def ok(cond, what):
        res.append(bool(cond))
        if not cond:
            print("FAIL", what)

    def tone(hz, shape=lambda t: 1.0, h3=0.0):
        return [8000 * shape(i / sr) * (math.sin(2 * math.pi * hz * i / sr)
                + h3 * math.sin(6 * math.pi * hz * i / sr)) for i in range(n)]

    def tone_feat(x):
        return features("opl_sine", x, sr)

    base = tone_feat(tone(440))
    ok(compare(base, base) == (0.0, 0.0, None), "identity is zero error")
    sharp = tone_feat(tone(440 * 2 ** (10 / 1200)))
    ok(abs(compare(sharp, base)[0] - 10) < 0.3, "10 cent pitch error measured")
    ok(compare(sharp, base)[1] < 0.2, "pitch error does not leak into spectrum")
    rich = tone_feat(tone(440, h3=0.1))
    ok(abs(rich["spectrum_db"][2] + 20) < 0.2, "-20 dB third harmonic measured")
    ok(compare(rich, base)[1] > 1, "added harmonic raises spectrum error")

    stray = [a + 80 * math.sin(2 * math.pi * 1000 * i / sr)
             for i, a in enumerate(tone(440))]
    ok(abs(tone_feat(stray)["alias_db"] + 40) < 0.5, "-40 dB alias measured")

    def decay(rate):
        return envelope(tone(440, lambda t: 10 ** (-rate * t / 20)), sr, 0.9)
    e = decay(30)
    ok(abs((e[10] - e[60]) - 15) < 0.3, "30 dB/s decay slope measured")
    ok(compare({"envelope_db": decay(20)}, {"envelope_db": e})[2] > 3,
       "wrong decay rate raises envelope error")
    quiet = tone_feat([v / 4 for v in tone(440)])
    ok(compare(quiet, base)[1] < 0.01, "overall gain is ignored")
    late = features("opl_sine", [0.0] * 5000 + tone(440), sr)
    ok(compare(late, base)[0] < 0.05, "leading silence is ignored")
    ok(com_program([(0x388, 1), ("wait", 2600)])[-16:] ==
       struct.pack("<HBBHBBHBBHBB", 0x388, 1, 0, 0, 250, 0, 0, 10, 0,
                   0xFFFF, 0, 0), "DOS replay records")
    for name, (_, _, _, ev) in FIXTURES.items():
        ok(all((p == "wait" and v % 10 == 0) or
               (p in (0x388, 0x389, 0xC0, 0x220, 0x221) and 0 <= v <= 255)
               for p, v in ev), f"{name} uses only sound ports")
    refs = json.loads(REF_JSON.read_text(encoding="ascii"))["fixtures"]
    ok(set(refs) == {k for k, f in FIXTURES.items() if f[0] != "ay8930"},
       "stored references match the fixture list")
    print(f"audio_fidelity selftest: {len(res)} checks, {res.count(False)} "
          "failures")
    return 0 if all(res) else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawTextHelpFormatter)
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--check", action="store_true", help="default action")
    g.add_argument("--selftest", action="store_true")
    g.add_argument("--capture", action="store_true")
    g.add_argument("--baseline", metavar="REF")
    ap.add_argument("--only", metavar="NAMES",
                    help="with --capture: re-record only these fixtures")
    ap.add_argument("--dosbox-exe", default=DEFAULT_DOSBOX)
    args = ap.parse_args()
    if args.selftest:
        return do_selftest()
    if args.capture:
        return do_capture(args.dosbox_exe,
                          args.only.split(",") if args.only else None)
    if args.baseline:
        return do_baseline(args.baseline)
    return do_check(ROOT / "src" / "recomp" / "audio.c")


if __name__ == "__main__":
    sys.exit(main())
