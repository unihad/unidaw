#!/usr/bin/env python3
"""Measure an audio effect with test signals: level curve, harmonics per
level and frequency (also along sine sweeps per level), frequency response,
time behaviour (a level step and short bursts), intermodulation,
a short music clip. Any loaded effect is measured the same way, so two
plugins (or two versions of one) can be compared against thresholds.

    tools/measure_effect.py plan --plugin NAME [--format VST3] [--port P] > plan.json
    tools/measure_effect.py measure --plugin NAME [--format VST3] [--plan plan.json] --out DIR [--port P] [--quick] [--silence-bursts]
    tools/measure_effect.py compare A/measurement.json B/measurement.json [--thresholds t.json] [--report out.md]
    tools/measure_effect.py report DIR/measurement.json

measure starts its own unidaw instance (like tools/profile_plugin.py) or
uses --port of a running one. It seeds a project in a temporary folder,
renders the test signal once without the plugin (calibration: the path
gain of track and main) and then once per setting with the plugin at the
start of track 0. Every metric compares the render with the plugin
against the calibration render, so pan law and main fader drop out.
Every setting gets a fresh instance of the plugin (removePlugin +
addPlugin before it) and gets only its own values (base + group, in name
order; the rest stays at the default of the fresh instance, not sent): a
plugin that couples parameters inside sounds the same for the same values,
whatever setting came before.

Before it adds the plugin it waits for the plugin scan (listPlugins
without scanPending, at most SCAN_WAIT s): a file that loads slower than
10 s is scanned in the background, and addPlugin does not know it yet.
Windows plugins through Wine and yabridge often load that slowly on a
busy machine. Measure one with the prefix of the plugin in the
environment; the own instance inherits it (also under bwrap):

    WINEPREFIX=~/.wine-measure tools/measure_effect.py measure --plugin NAME --format VST3 --out DIR

If the plugin is still missing, the error names its scanErrors or
scanPending entry (crash or timeout of the scan child).

The plan (JSON) says which settings to measure:

    {"plugin": {"name": "...", "format": "VST3"},
     "base": {"Mix": 1.0, "Mode": "B"},
     "groups": [{"id": "drive", "param": "Drive", "values": [0, 0.25, 0.5, 0.75, 1]},
                {"id": "mode", "param": "Mode", "values": ["A", "B", "C"]},
                {"id": "drive-x-tone", "grid": {"Drive": [0.25, 0.75], "Tone": [0, 1]}}]}

A number is the normalised value (0..1), a string the text of a choice,
{"real": x} the displayed number in its unit (setParameter name + real).
Parameters not in "base" stay at the plugin default (they are not sent;
"texts" of a setting read them back).Every setting gets
an id ("base", "drive:Drive=0.5", "drive-x-tone:Drive=0.25,Tone=1"; or
"ids" in a group: one per value) — compare matches settings by id, so a
plan for another plugin with other parameter names but the same ids
compares setting by setting. Without a plan: every parameter alone in
five steps (choices: each option, at most 8).

Results in --out: measurement.json (all numbers), report.md with SVG
charts, signal.wav, calibration.wav and music/<id>.wav (the music clip
through each setting, for listening and for compare). The signal and the
music clip are generated here (no outside material).

--silence-bursts adds bursts out of silence and after short gaps in a
quiet probe tone (LONE; about 55 s more per setting): how long a
compressor keeps the gain down after a hit that comes from nothing.
Their checks have the key lone_db (gain of the probe against its end).

Needs numpy. Meant for effects without long tails (saturation, filters,
dynamics); gaps between the test segments are 0.15 s.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compute_run  # noqa: E402  (first: it refuses a script folder with a file like glob.py)

import argparse  # noqa: E402
import datetime  # noqa: E402
import json  # noqa: E402
import math  # noqa: E402
import re  # noqa: E402
import shutil  # noqa: E402
import struct  # noqa: E402
import tempfile  # noqa: E402
import time  # noqa: E402

import numpy as np  # noqa: E402

compute_run.guard()   # process pools of scripts that import this keep to the budget of the machine

VERSION = 4           # 4: a fresh plugin instance per setting
RATE = 44100
WIN = 4410            # analysis window of the tones: 0.1 s, bins every 10 Hz
GAP = 0.15
TONE = 0.3            # tone length; the window starts 0.15 s after the tone start
# Short bursts on a quiet tone: (level dBFS, length ms). The tone has 40
# samples per period, so the gain read over one period holds no harmonics.
BURST_F = RATE / 40   # 1102.5 Hz
BURST_LOW = -30
BURSTS = ((-6, 3), (-6, 10), (-6, 30), (-6, 100), (0, 10), (0, 100), (-18, 30))
BURSTS_QUICK = ((-6, 10), (-6, 30))
BURST_LEAD, BURST_TAIL = 0.4, 0.45     # s of the quiet tone before and after a burst
BURST_ON_MS = (1, 2, 3, 5, 10, 20, 30, 50)
BURST_OFF_MS = (1, 2, 3, 5, 10, 20, 30, 50, 100, 200, 300, 400)
# Bursts from silence (--silence-bursts): silence, the burst, then a quiet
# probe tone right after it (same phase); (level dBFS, length ms, probe
# dBFS, pause ms). pause None = from silence; else the probe tone sounds
# LONE_PRE s before and stops for pause ms before the burst. The gain of
# the probe is read against its own end (LONE_REF s): how long a hit out
# of silence (or after a short gap) keeps the gain down.
LONE = ((-18, 10, -30, None), (-12, 10, -30, None), (-6, 10, -30, None), (0, 10, -30, None),
        (-6, 100, -30, None), (0, 100, -30, None), (0, 30, -30, None), (0, 30, -12, None), (0, 10, -42, None),
        (0, 10, -30, 30), (0, 10, -30, 100), (0, 10, -30, 300))
LONE_LEAD, LONE_PRE, LONE_PROBE, LONE_REF = 1.5, 0.4, 3.0, 0.2   # s
LONE_OFF_MS = (1, 2, 3, 5, 10, 20, 30, 50, 100, 200, 300, 500, 700, 1000, 1500, 2000)
SKIP_PARAM = re.compile(r"^(bypass|dry level|wet level|program|midi cc|m\d+:)|bypass$|\b(mute|solo|preset|undo|redo)\b", re.I)
# Sine sweeps (exponential) per level: harmonics 2-10 and gain read at the
# points (fundamental in Hz) through a window of SWEEP_PERIODS periods, at
# least SWEEP_MIN_WIN s. The points keep away from RATE / n, where an
# aliased harmonic crosses a real one.
SWEEP_LEVELS = (-18, -6, 0)
SWEEP_RANGE = (35.0, 9000.0)
SWEEP_POINTS = (50, 100, 200, 400, 800, 1500, 3000, 6000)
SWEEP_PERIODS = 12
SWEEP_MIN_WIN = 0.03
THIRDS = [25, 31.5, 40, 50, 63, 80, 100, 125, 160, 200, 250, 315, 400, 500, 630, 800, 1000, 1250,
          1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000, 10000, 12500, 16000, 20000]

# Proposed thresholds for "the same enough" (compare). Kind:
#  abs  — |b - a| <= limit
#  max  — b <= a + limit (only worse is a fail: aliasing, noise)
# floor: below it both values count as "inaudible" and pass (dBc).
THRESHOLDS = {
    "gain_db":        {"limit": 0.5, "kind": "abs", "why": "level of the fundamental per input level (level curve)"},
    "h2_h5_dbc":      {"limit": 1.0, "kind": "abs", "floor": -60, "why": "harmonics 2-5 against the fundamental"},
    "h6_h10_dbc":     {"limit": 3.0, "kind": "abs", "floor": -70, "why": "harmonics 6-10"},
    "inharm_dbc":     {"limit": 3.0, "kind": "max", "floor": -70, "why": "aliasing and noise (all but the harmonics) from -36 dBFS input, only higher fails"},
    "response_lo_db": {"limit": 0.5, "kind": "abs", "band": [31.5, 16000], "why": "small-signal frequency response (noise at -36 dBFS RMS), third octaves"},
    "response_edge_db": {"limit": 1.5, "kind": "abs", "why": "small-signal response outside 31.5 Hz-16 kHz"},
    "response_hi_db": {"limit": 1.0, "kind": "abs", "band": [31.5, 16000], "why": "large-signal response (noise at -12 dBFS RMS)"},
    "imd_db":         {"limit": 2.0, "kind": "abs", "floor": -70, "why": "intermodulation SMPTE and CCIF"},
    "time_ms":        {"limit": 0.2, "kind": "rel", "min": 2.0, "why": "attack/release after a level step: 20 % or 2 ms"},
    "burst_db":       {"limit": 0.5, "kind": "abs", "floor": -20, "why": "gain over time in and after short bursts; below -20 dB the quiet tone is held down right after a loud one (both: pass)"},
    "lone_db":        {"limit": 0.5, "kind": "abs", "floor": -20, "why": "gain of a quiet tone after a burst from silence or a short gap, against the end of that tone (--silence-bursts); below -20 dB both held down (pass)"},
    "music_rms_db":   {"limit": 0.5, "kind": "abs", "why": "RMS of the music clip"},
    "music_band_db":  {"limit": 1.0, "kind": "abs", "band": [31.5, 16000], "why": "music clip: third-octave levels"},
    "shape":          {"limit": 0.02, "kind": "abs", "why": "transfer curve at 0 dBFS, output per input bin (full scale = 1)"},
}


# ---------- WAV ----------

def write_wav(path, x, rate=RATE):
    """Float 32 bit, stereo (the same signal on both sides)."""
    x = np.asarray(x, dtype="<f4")
    data = np.repeat(x[:, None], 2, axis=1).tobytes() if x.ndim == 1 else x.tobytes()
    ch = 2
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVE")
        f.write(b"fmt " + struct.pack("<IHHIIHH", 16, 3, ch, rate, rate * ch * 4, ch * 4, 32))
        f.write(b"data" + struct.pack("<I", len(data)) + data)


def read_wav(path):
    """(samples x channels float64, rate); PCM 16/24/32 and float 32/64."""
    with open(path, "rb") as f:
        raw = f.read()
    if raw[:4] != b"RIFF" or raw[8:12] != b"WAVE":
        raise ValueError(f"not a WAV file: {path}")
    pos, fmt, data = 12, None, None
    while pos + 8 <= len(raw):
        cid, size = raw[pos:pos + 4], struct.unpack("<I", raw[pos + 4:pos + 8])[0]
        body = raw[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            tag, ch, rate, _, _, bits = struct.unpack("<HHIIHH", body[:16])
            if tag == 0xFFFE:
                tag = struct.unpack("<H", body[24:26])[0]
            fmt = (tag, ch, rate, bits)
        elif cid == b"data":
            data = body
        pos += 8 + size + (size & 1)
    tag, ch, rate, bits = fmt
    if tag == 3:
        v = np.frombuffer(data, dtype="<f4" if bits == 32 else "<f8").astype(np.float64)
    elif bits == 16:
        v = np.frombuffer(data, dtype="<i2") / 32768.0
    elif bits == 24:
        b = np.frombuffer(data[:len(data) // 3 * 3], dtype=np.uint8).reshape(-1, 3).astype(np.int32)
        v = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
        v = np.where(v >= 1 << 23, v - (1 << 24), v) / 8388608.0
    else:
        v = np.frombuffer(data, dtype="<i4") / 2147483648.0
    return v[:len(v) // ch * ch].reshape(-1, ch), rate


# ---------- test signal ----------

def db(x, floor=-200.0):
    return float(max(floor, 20 * math.log10(max(abs(x), 1e-12))))


def tone(f, level_db, length=TONE, rate=RATE):
    n = int(length * rate)
    t = np.arange(n) / rate
    x = 10 ** (level_db / 20) * np.sin(2 * np.pi * f * t)
    fade = int(0.005 * rate)
    ramp = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, fade))
    x[:fade] *= ramp
    x[-fade:] *= ramp[::-1]
    return x


def sweep_phase(s, t):
    """Phase (rad) of the exponential sweep of layout segment s at t seconds after its start."""
    f0, f1, length = s["f0"], s["f1"], s["length"]
    k = math.log(f1 / f0) / length
    return 2 * np.pi * f0 / k * (np.exp(k * t) - 1)


def sweep(level_db, length, f0=SWEEP_RANGE[0], f1=SWEEP_RANGE[1], rate=RATE):
    x = 10 ** (level_db / 20) * np.sin(sweep_phase({"f0": f0, "f1": f1, "length": length}, np.arange(int(length * rate)) / rate))
    fade = int(0.005 * rate)
    ramp = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, fade))
    x[:fade] *= ramp
    x[-fade:] *= ramp[::-1]
    return x


def music_clip(seconds, rate=RATE):
    """Two bars at 120 BPM (4 s), generated: kick, snare, hats, saw bass,
    saw chords. Peak -6 dBFS."""
    rng = np.random.default_rng(7)
    n = int(seconds * rate)
    out = np.zeros(n)
    beat = 0.5
    t = np.arange(n) / rate

    def add(at, sig):
        a = int(at * rate)
        if a < n:
            m = min(len(sig), n - a)
            out[a:a + m] += sig[:m]

    k = np.arange(int(0.35 * rate)) / rate
    kick = np.sin(2 * np.pi * np.cumsum(50 + 100 * np.exp(-k / 0.03)) / rate) * np.exp(-k / 0.12)
    s = np.arange(int(0.2 * rate)) / rate
    noise = rng.standard_normal(len(s))
    snare = (0.5 * np.diff(noise, prepend=0) + 0.4 * np.sin(2 * np.pi * 190 * s)) * np.exp(-s / 0.05)
    h = np.arange(int(0.05 * rate))
    hat = np.diff(rng.standard_normal(len(h)), prepend=0) * np.exp(-h / (0.008 * rate)) * 0.25
    for i in range(int(seconds / beat)):
        add(i * beat, kick)
        if i % 2 == 1:
            add(i * beat, snare)
    for i in range(int(seconds / (beat / 2))):
        add(i * beat / 2, hat)

    def saw(f, length):
        tt = np.arange(int(length * rate)) / rate
        return 2 * ((f * tt) % 1.0) - 1

    def lowpass(x, fc):
        a = math.exp(-2 * math.pi * fc / rate)
        y = np.zeros_like(x)
        acc = 0.0
        for i, v in enumerate(x):
            acc = (1 - a) * v + a * acc
            y[i] = acc
        return y

    for i, f in enumerate([55.0, 55.0, 65.41, 49.0, 55.0, 55.0, 73.42, 49.0]):
        at = i * beat
        if at < seconds:
            b = saw(f, beat * 0.9)
            env = np.minimum(1, np.arange(len(b)) / (0.005 * rate)) * np.exp(-np.arange(len(b)) / (0.4 * rate))
            add(at, 0.35 * lowpass(b, 400) * env)
    for at, chord in [(0.0, [220.0, 261.63, 329.63]), (2.0, [196.0, 246.94, 293.66])]:
        if at < seconds:
            c = sum(saw(f * d, 2.0) for f in chord for d in (0.997, 1.003)) / 6
            env = np.minimum(1, np.arange(len(c)) / (0.05 * rate))
            add(at, 0.15 * lowpass(c, 2500) * env)
    del t
    return out * (10 ** (-6 / 20) / np.max(np.abs(out)))


def burst_span(ms, rate=RATE):
    """Start and end sample of the burst in its segment (whole periods)."""
    per = int(round(rate / BURST_F))
    a = int(round(BURST_LEAD * rate / per)) * per
    return a, a + max(1, int(round(ms / 1000 * rate / per))) * per


def burst(level_db, ms, rate=RATE):
    """Quiet tone (BURST_LOW) with one burst at level_db after BURST_LEAD s,
    BURST_TAIL s of the quiet tone after it. The burst starts and ends at
    a zero crossing (whole periods: ms is rounded to them); the quiet tone
    fades in and out over 5 ms."""
    a, b = burst_span(ms, rate)
    n = b + int(BURST_TAIL * rate)
    env = np.full(n, 10 ** (BURST_LOW / 20))
    env[a:b] = 10 ** (level_db / 20)
    fade = int(0.005 * rate)
    ramp = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, fade))
    env[:fade] *= ramp
    env[-fade:] *= ramp[::-1]
    return np.sin(2 * np.pi * BURST_F * np.arange(n) / rate) * env


def lone_span(s, rate=RATE):
    """Start and end sample of the burst in a lone segment (whole periods)."""
    per = int(round(rate / BURST_F))
    lead = LONE_LEAD if s["pause"] is None else LONE_PRE + s["pause"] / 1000
    a = int(round(lead * rate / per)) * per
    return a, a + max(1, int(round(s["ms"] / 1000 * rate / per))) * per


def lone(s, rate=RATE):
    """Silence (or the probe tone with a gap of pause ms), the burst, the
    probe tone for LONE_PROBE s; starts and ends at zero crossings, the
    probe fades out over 5 ms (and in, before a gap)."""
    a, b = lone_span(s, rate)
    n = b + int(LONE_PROBE * rate)
    env = np.zeros(n)
    fade = int(0.005 * rate)
    ramp = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, fade))
    if s["pause"] is not None:
        per = int(round(rate / BURST_F))
        e = int(round(LONE_PRE * rate / per)) * per
        env[:e] = 10 ** (s["probe"] / 20)
        env[:fade] *= ramp
    env[a:b] = 10 ** (s["level"] / 20)
    env[b:] = 10 ** (s["probe"] / 20)
    env[-fade:] *= ramp[::-1]
    return np.sin(2 * np.pi * BURST_F * np.arange(n) / rate) * env


def build_signal(quick=False, rate=RATE, silence_bursts=False):
    """The whole test signal and its layout: list of segments with kind, start (s), length (s)."""
    parts, layout = [], []
    pos = 0.0

    def put(kind, x, **meta):
        nonlocal pos
        layout.append({"kind": kind, "start": round(pos, 6), "length": round(len(x) / rate, 6), **meta})
        parts.append(x)
        parts.append(np.zeros(int(GAP * rate)))
        pos += len(x) / rate + GAP

    step = 6 if quick else 3
    for lv in range(-48, 1, step):
        put("level", tone(220, lv), f=220, level=lv)
    for f in (100, 1000, 5000):
        for lv in (-18, -6):
            put("tone", tone(f, lv), f=f, level=lv)
    for lv in SWEEP_LEVELS:
        put("sweep", sweep(lv, 3.0 if quick else 6.0), level=lv, f0=SWEEP_RANGE[0], f1=SWEEP_RANGE[1])
    # SMPTE: 60 Hz + 7 kHz 4:1, peak -6 dBFS; CCIF: 19 + 20 kHz, peak -6 dBFS
    a = 10 ** (-6 / 20)
    put("imd", tone(60, db(a * 0.8)) + tone(7000, db(a * 0.2)), test="smpte", f1=60, f2=7000)
    put("imd", tone(19000, db(a / 2)) + tone(20000, db(a / 2)), test="ccif", f1=19000, f2=20000)
    # level step -30 -> -6 -> -30 dBFS at 1 kHz, continuous phase
    seg = 0.4
    n = int(3 * seg * rate)
    t = np.arange(n) / rate
    env = np.where((t >= seg) & (t < 2 * seg), 10 ** (-6 / 20), 10 ** (-30 / 20))
    put("step", np.sin(2 * np.pi * 1000 * t) * env, f=1000, low=-30, high=-6, at=[seg, 2 * seg])
    for lv, ms in (BURSTS_QUICK if quick else BURSTS):
        put("burst", burst(lv, ms, rate), f=BURST_F, low=BURST_LOW, level=lv, ms=ms, at=BURST_LEAD)
    imp =np.zeros(int(0.5 * rate))
    imp[0] = 10 ** (-20 / 20)
    put("impulse", imp, level=-20)
    rng = np.random.default_rng(3)
    for lv in (-36, -12):
        x = rng.standard_normal(int((1.0 if quick else 2.0) * rate))
        put("noise", x / np.sqrt(np.mean(x ** 2)) * 10 ** (lv / 20), level=lv)
    put("music", music_clip(2.0 if quick else 4.0, rate))
    if silence_bursts:
        for lv, ms, probe, pause in LONE:
            meta = dict(f=BURST_F, level=lv, ms=ms, probe=probe, pause=pause)
            put("lone", lone(meta, rate), **meta)
    parts.append(np.zeros(int(0.35 * rate)))
    return np.concatenate(parts), layout


# ---------- analysis ----------

def seg_of(x, s, rate=RATE, offset=0.0, length=None):
    a = int(round((s["start"] + offset) * rate))
    return x[a:a + int(round((length if length is not None else s["length"]) * rate))]


def spectrum(w):
    return np.abs(np.fft.rfft(w)) / len(w) * 2


def tone_analysis(x, y, s):
    """Window of WIN samples in the steady part: fundamental gain, harmonics
    2-10 (dBc), DC, inharmonic rest (dBc) of the output."""
    wx, wy = seg_of(x, s, offset=0.15, length=WIN / RATE), seg_of(y, s, offset=0.15, length=WIN / RATE)
    sx, sy = spectrum(wx), spectrum(wy)
    c = int(round(s["f"] * WIN / RATE))
    fund = sy[c]
    harm = {}
    hp = 0.0
    for h in range(2, 11):
        if h * c < len(sy) - 1:
            harm[f"h{h}"] = round(db(sy[h * c] / max(fund, 1e-12)), 2)
            hp += sy[h * c] ** 2
    total = float(np.sum(sy[1:] ** 2))
    rest = max(total - fund ** 2 - hp, 1e-24)
    return {"f": s["f"], "level": s["level"], "out_db": round(db(fund), 2),
            "gain_db": round(db(fund) - db(sx[c]), 3), **harm,
            "thd_pct": round(100 * math.sqrt(hp) / max(fund, 1e-12), 3),
            "inharm_dbc": round(10 * math.log10(rest / max(fund ** 2, 1e-24)), 2),
            "dc": round(float(np.mean(wy)), 5)}


def sweep_analysis(x, y, s):
    """Harmonics along an exponential sweep: at each point f of SWEEP_POINTS
    a Blackman-Harris window (SWEEP_PERIODS periods, at least SWEEP_MIN_WIN)
    around the moment the sweep passes f, demodulated with k times the known phase of the input (lock-in).
    The other harmonics and the fundamental turn into chirps there and fall
    out of the window. Gain of the fundamental against the calibration,
    harmonics 2-10 in dBc (only below 0.9 x Nyquist)."""
    a0 = int(round(s["start"] * RATE))
    rate_k = math.log(s["f1"] / s["f0"]) / s["length"]
    out = []
    for f in SWEEP_POINTS:
        if not s["f0"] < f < s["f1"]:
            continue
        n = int(max(SWEEP_PERIODS / f, SWEEP_MIN_WIN) * RATE)
        c = int(round(math.log(f / s["f0"]) / rate_k * RATE))
        a = max(c - n // 2, 0)
        t = (a + np.arange(n)) / RATE
        ph = sweep_phase(s, t)
        u = 2 * np.pi * np.arange(n) / (n - 1)
        w = 0.35875 - 0.48829 * np.cos(u) + 0.14128 * np.cos(2 * u) - 0.01168 * np.cos(3 * u)
        wx, wy = x[a0 + a:a0 + a + n] * w, y[a0 + a:a0 + a + n] * w
        amp = lambda v, k: abs(np.sum(v * np.exp(-1j * k * ph)))
        fund = amp(wy, 1)
        p = {"f": f, "out_db": round(db(2 * fund / np.sum(w)), 2), "gain_db": round(db(fund) - db(amp(wx, 1)), 3)}
        for h in range(2, 11):
            if h * f * math.exp(rate_k * n / RATE / 2) < 0.9 * RATE / 2:
                p[f"h{h}"] = round(db(amp(wy, h) / max(fund, 1e-12)), 2)
        out.append(p)
    return {"level": s["level"], "points": out}


def shape_curve(x, y, s, bins=21):
    """Transfer curve: output against input of the loudest 220 Hz tone,
    averaged per input bin. Filters before/after the nonlinearity bend it
    into a loop — this is the curve of the whole plugin, not of the shaper."""
    wx, wy = seg_of(x, s, offset=0.1, length=0.15), seg_of(y, s, offset=0.1, length=0.15)
    peak = float(np.max(np.abs(wx)))
    edges = np.linspace(-peak, peak, bins + 1)
    idx = np.clip(np.digitize(wx, edges) - 1, 0, bins - 1)
    return [{"in": round(float((edges[i] + edges[i + 1]) / 2), 4),
             "out": round(float(np.mean(wy[idx == i])), 4) if np.any(idx == i) else None} for i in range(bins)]


def welch(x, y, nfft=4096):
    win = np.hanning(nfft)
    sxx = syy = sxy = 0
    for a in range(0, len(x) - nfft + 1, nfft // 2):
        fx, fy = np.fft.rfft(x[a:a + nfft] * win), np.fft.rfft(y[a:a + nfft] * win)
        sxx = sxx + np.abs(fx) ** 2
        syy = syy + np.abs(fy) ** 2
        sxy = sxy + np.conj(fx) * fy
    return np.fft.rfftfreq(nfft, 1 / RATE), sxx, syy, sxy


def response(x, y, s):
    """Transfer function H1 = Sxy/Sxx in third octaves (dB) with coherence."""
    fr, sxx, syy, sxy = welch(seg_of(x, s), seg_of(y, s))
    h = np.abs(sxy) / np.maximum(sxx, 1e-30)
    coh = np.abs(sxy) ** 2 / np.maximum(sxx * syy, 1e-30)
    out = []
    for fc in THIRDS:
        m = (fr >= fc / 2 ** (1 / 6)) & (fr < fc * 2 ** (1 / 6))
        if fc * 2 ** (1 / 6) > RATE / 2 or not np.any(m):
            continue
        out.append({"f": fc, "db": round(10 * math.log10(max(float(np.mean(h[m] ** 2)), 1e-30)), 2),
                    "coherence": round(float(np.mean(coh[m])), 3)})
    return out


def band_levels(x):
    fr = np.fft.rfftfreq(len(x), 1 / RATE)
    p = np.abs(np.fft.rfft(x)) ** 2
    out = []
    for fc in THIRDS:
        m = (fr >= fc / 2 ** (1 / 6)) & (fr < fc * 2 ** (1 / 6))
        if fc * 2 ** (1 / 6) <= RATE / 2 and np.any(m):
            out.append((fc, float(np.sum(p[m]))))
    return out


def envelope(x, smooth_ms=1.0):
    n = len(x)
    spec = np.fft.fft(x)
    hgain = np.zeros(n)
    hgain[0] = 1
    hgain[1:(n + 1) // 2] = 2
    if n % 2 == 0:
        hgain[n // 2] = 1
    env = np.abs(np.fft.ifft(spec * hgain))
    k = max(1, int(smooth_ms * RATE / 1000))
    return np.convolve(env, np.ones(k) / k, mode="same")


def step_analysis(x, y, s):
    """Gain over time around the two level steps; attack/release = time
    until the gain stays within 10 % (in dB) of its new value."""
    wx, wy = seg_of(x, s), seg_of(y, s)
    ex, ey = envelope(wx), envelope(wy)
    g = 20 * np.log10(np.maximum(ey, 1e-9) / np.maximum(ex, 1e-9))
    ms = RATE // 1000
    out = {"trace": []}
    for i in range(0, len(g), 5 * ms):
        out["trace"].append([round(i / RATE * 1000, 1), round(float(g[i]), 2)])
    for name, at in (("attack", s["at"][0]), ("release", s["at"][1])):
        a = int(at * RATE)
        before = float(np.median(g[a - int(0.1 * RATE):a - 5 * ms]))
        after = float(np.median(g[a + int(0.25 * RATE):a + int(0.35 * RATE)]))
        change = after - before
        res = {"before_db": round(before, 2), "after_db": round(after, 2), "change_db": round(change, 2), "ms": None}
        if abs(change) >= 0.5:
            tol = max(0.1 * abs(change), 0.1)
            seg = g[a:a + int(0.35 * RATE)]
            off = np.nonzero(np.abs(seg - after) > tol)[0]
            res["ms"] = round((off[-1] + 1) / RATE * 1000, 1) if len(off) else 0.0
            # still moving at the end of the window: the time is at least this
            res["capped"] = bool(len(off) and off[-1] + 1 >= len(seg) - ms)
            # beyond the new value: lower than it after a drop, higher after a rise
            res["overshoot_db"] = round(max(0.0, float(after - np.min(seg) if change < 0 else np.max(seg) - after)), 2)
        out[name] = res
    return out


def burst_analysis(x, y, s):
    """Gain of the tone over time around one burst, read over one period
    (40 samples, no harmonics) centred at each moment. before = quiet tone
    before the burst; end = last period of the burst against before; on =
    t ms after the burst start against end (how the gain moves into the
    burst); off = t ms after the burst end against before (how it comes
    back). trace: gain against before, ms from the burst start."""
    per = int(round(RATE / s["f"]))
    wx, wy = seg_of(x, s), seg_of(y, s)
    ph = np.exp(-2j * np.pi * s["f"] * np.arange(len(wx)) / RATE)
    box = np.ones(per) / per
    zx, zy = np.convolve(wx * ph, box, "valid"), np.convolve(wy * ph, box, "valid")
    g = 20 * np.log10(np.maximum(np.abs(zy), 1e-12) / np.maximum(np.abs(zx), 1e-12))
    at = lambda c: float(g[min(max(c - per // 2, 0), len(g) - 1)])   # window centred at sample c
    a, b = burst_span(s["ms"])
    ms = RATE / 1000
    before = float(np.median(g[a - int(0.1 * RATE):a - int(5 * ms) - per]))
    end = at(b - per // 2) - before
    on = [[t, round(at(a + int(round(t * ms))) - before - end, 2)] for t in BURST_ON_MS if a + int(round(t * ms)) + per // 2 <= b - per // 2]
    off = [[t, round(at(b + int(round(t * ms))) - before, 2)] for t in BURST_OFF_MS if b + int(round(t * ms)) + per // 2 < len(wx)]
    marks = sorted({*range(-20, 51), *range(int((b - a) / ms), int((b - a) / ms) + 51), *range(0, int((b - a) / ms) + 401, 5)})
    trace = [[t, round(at(a + int(round(t * ms))) - before, 2)] for t in marks if a + int(round(t * ms)) + per // 2 < len(wx)]
    return {"level": s["level"], "ms": s["ms"], "burst_ms": round((b - a) / ms, 2), "before_db": round(before, 2),
            "end_db": round(end, 2), "on": on, "off": off, "trace": trace}


def lone_analysis(x, y, s):
    """Gain of the probe tone over one period around a burst from silence:
    ref = the last LONE_REF s of the probe; end = last period of the burst
    against ref; on = t ms after the burst start against end; off = t ms
    after the burst end against ref; before (with a gap) = the probe tone
    before the gap against ref. trace: gain against ref, ms from the burst
    start."""
    per = int(round(RATE / s["f"]))
    wx, wy = seg_of(x, s), seg_of(y, s)
    ph = np.exp(-2j * np.pi * s["f"] * np.arange(len(wx)) / RATE)
    box = np.ones(per) / per
    zx, zy = np.convolve(wx * ph, box, "valid"), np.convolve(wy * ph, box, "valid")
    g = 20 * np.log10(np.maximum(np.abs(zy), 1e-12) / np.maximum(np.abs(zx), 1e-12))
    at = lambda c: float(g[min(max(c - per // 2, 0), len(g) - 1)])
    a, b = lone_span(s)
    ms = RATE / 1000
    end_probe = len(wx) - int(0.005 * RATE) - per
    ref = float(np.median(g[end_probe - int(LONE_REF * RATE):end_probe]))
    end = at(b - per // 2) - ref
    on = [[t, round(at(a + int(round(t * ms))) - ref - end, 2)] for t in BURST_ON_MS if a + int(round(t * ms)) + per // 2 <= b - per // 2]
    off = [[t, round(at(b + int(round(t * ms))) - ref, 2)] for t in LONE_OFF_MS if b + int(round(t * ms)) + per // 2 < end_probe]
    out = {"level": s["level"], "ms": s["ms"], "probe": s["probe"], "pause": s["pause"], "burst_ms": round((b - a) / ms, 2),
           "ref_db": round(ref, 2), "end_db": round(end, 2), "on": on, "off": off}
    if s["pause"] is not None:
        e = int(round(LONE_PRE * RATE / per)) * per
        out["before_db"] = round(float(np.median(g[e - int(0.1 * RATE):e - int(5 * ms) - per])) - ref, 2)
    out["trace"] = [[t, round(at(a + int(round(t * ms))) - ref, 2)] for t in range(0, int((end_probe - a) / ms), 5)]
    return out


def impulse_analysis(x, y, s):
    wy = seg_of(y, s) / (10 ** (s["level"] / 20))
    e = wy ** 2
    peak = int(np.argmax(e))
    # Schroeder backwards integration: decay to -60 dB of the energy
    sch = np.cumsum(e[::-1])[::-1]
    sch_db = 10 * np.log10(np.maximum(sch / max(sch[0], 1e-30), 1e-30))
    below = np.nonzero(sch_db < -60)[0]
    return {"peak_ms": round(peak / RATE * 1000, 2),
            "decay60_ms": round(float(below[0]) / RATE * 1000, 1) if len(below) else None,
            "peak_db": round(db(float(np.max(np.abs(wy)))), 2)}


def imd_analysis(x, y, s):
    """Intermodulation products against the level of the INPUT tone (from
    the calibration): a filter after the nonlinearity that removes the tones
    themselves (high cut below 19 kHz) does not inflate the value."""
    sx = spectrum(seg_of(x, s, offset=0.15, length=WIN / RATE))
    sy = spectrum(seg_of(y, s, offset=0.15, length=WIN / RATE))
    b = lambda f: int(round(f * WIN / RATE))
    if s["test"] == "smpte":
        side = sum(sy[b(s["f2"] + k * s["f1"])] ** 2 for k in (-2, -1, 1, 2))
        return {"test": "smpte", "imd_db": round(10 * math.log10(max(side, 1e-24) / max(sx[b(s["f2"])] ** 2, 1e-24)), 2)}
    d = s["f2"] - s["f1"]
    prod = sy[b(d)] ** 2 + sy[b(s["f1"] - d)] ** 2 + (sy[b(s["f2"] + d)] ** 2 if b(s["f2"] + d) < len(sy) else 0)
    return {"test": "ccif", "imd_db": round(10 * math.log10(max(prod, 1e-24) / max(sx[b(s["f1"])] ** 2, 1e-24)), 2)}


def latency(x, y, layout, max_lag=0.12):
    """Lag of y against x in samples (cross-correlation on the loud noise)."""
    s = [q for q in layout if q["kind"] == "noise"][-1]
    a, n = int(s["start"] * RATE), int(min(s["length"], 1.0) * RATE)
    m = int(max_lag * RATE)
    xs, ys = x[a:a + n], y[a:a + n + m]
    size = 1 << int(math.ceil(math.log2(len(ys) + len(xs))))
    c = np.fft.irfft(np.fft.rfft(ys, size) * np.conj(np.fft.rfft(xs, size)), size)[:m]
    return int(np.argmax(np.abs(c)))


def analyse(cal, ren, layout):
    """cal/ren: (samples x 2) renders without and with the plugin."""
    lat = latency(cal.mean(axis=1), ren.mean(axis=1), layout)
    ren = np.vstack([ren[lat:], np.zeros((lat, ren.shape[1]))])[:len(cal)]
    x, y = cal.mean(axis=1), ren.mean(axis=1)
    side = (ren[:, 0] - ren[:, 1]) / 2
    m = {"latency_samples": lat, "levels": [], "tones": [], "sweeps": [], "imd": [], "bursts": [], "response": {}}
    if any(s["kind"] == "lone" for s in layout):
        m["lone"] = []
    levels = [s for s in layout if s["kind"] == "level"]
    for s in layout:
        k = s["kind"]
        if k == "level":
            m["levels"].append(tone_analysis(x, y, s))
        elif k == "tone":
            m["tones"].append(tone_analysis(x, y, s))
        elif k == "sweep":
            m["sweeps"].append(sweep_analysis(x, y, s))
        elif k == "imd":
            m["imd"].append(imd_analysis(x, y, s))
        elif k == "step":
            m["step"] = step_analysis(x, y, s)
        elif k == "burst":
            m["bursts"].append(burst_analysis(x, y, s))
        elif k == "lone":
            m["lone"].append(lone_analysis(x, y, s))
        elif k == "impulse":
            m["impulse"] = impulse_analysis(x, y, s)
        elif k == "noise":
            m["response"]["lo" if s["level"] < -20 else "hi"] = response(x, y, s)
            if s["level"] >= -20:
                m["side_db"] = round(db(np.sqrt(np.mean(seg_of(side, s) ** 2))) - db(np.sqrt(np.mean(seg_of(y, s) ** 2))), 2)
        elif k == "music":
            mx, my = seg_of(x, s), seg_of(y, s)
            bx, by = dict(band_levels(mx)), dict(band_levels(my))
            m["music"] = {"rms_db": round(db(np.sqrt(np.mean(my ** 2))), 2),
                          "gain_db": round(db(np.sqrt(np.mean(my ** 2))) - db(np.sqrt(np.mean(mx ** 2))), 2),
                          "peak_db": round(db(np.max(np.abs(my))), 2),
                          "crest_db": round(db(np.max(np.abs(my))) - db(np.sqrt(np.mean(my ** 2))), 2),
                          "bands": [{"f": f, "db": round(10 * math.log10(max(by[f], 1e-30) / max(bx[f], 1e-30)), 2)}
                                    for f in bx]}
    m["shape"] = shape_curve(x, y, levels[-1])
    return m, ren


# ---------- unidaw ----------

def set_value(api, pid, name, v):
    if isinstance(v, str):
        r = api("setParameter", plugin=pid, name=name, text=v)
    elif isinstance(v, dict):
        r = api("setParameter", plugin=pid, name=name, real=v["real"])
    else:
        r = api("setParameter", plugin=pid, name=name, value=float(v))
    if not r.get("ok"):
        raise RuntimeError(f"setParameter {name}={v}: {r.get('error')}")
    return (r.get("set") or [{}])[0].get("text", "")


def label(v):
    if isinstance(v, dict):
        return f"{v['real']:g}"
    return v if isinstance(v, str) else f"{v:g}"


def settings_of(plan):
    """[(id, {param: value})] — base first."""
    out = [("base", {})]
    for g in plan.get("groups", []):
        if "grid" in g:
            names = list(g["grid"])
            combos = [{}]
            for n in names:
                combos = [dict(c, **{n: v}) for c in combos for v in g["grid"][n]]
            for c in combos:
                out.append((g["id"] + ":" + ",".join(f"{n}={label(v)}" for n, v in c.items()), c))
        else:
            for i, v in enumerate(g["values"]):
                sid = g["ids"][i] if g.get("ids") else f"{g['id']}:{g['param']}={label(v)}"
                out.append((sid, {g["param"]: v}))
    return out


def auto_plan(api, pid, name, fmt):
    params = api("listParameters", plugin=pid, limit=1000, samples=5).get("parameters", [])
    groups = []
    for p in params:
        if SKIP_PARAM.search(p["name"]):
            continue
        opts = p.get("options") or []
        if p.get("scale") in ("choice", "stepped") and opts:
            groups.append({"id": p["name"].lower(), "param": p["name"], "values": opts[:8]})
        else:
            groups.append({"id": p["name"].lower(), "param": p["name"], "values": [0, 0.25, 0.5, 0.75, 1]})
    return {"plugin": {"name": name, "format": fmt}, "base": {}, "groups": groups}


SCAN_WAIT = 180   # s; the scan child gives up on one file after 120 s


def wait_for_scan(api, log, timeout=SCAN_WAIT, poll=2.0):
    """Wait until listPlugins has no scanPending; return its last reply.
    A file slower than 10 s is scanned in the background (Windows plugins
    through Wine on a busy machine: 20-60 s) — addPlugin does not know it
    before the scan ends ("unknown plugin")."""
    end = time.time() + timeout
    told = False
    while True:
        r = api("listPlugins")
        pending = r.get("scanPending") or []
        if not pending or time.time() >= end:
            return r
        if not told:
            log(f"waiting for the plugin scan (slow to load): {', '.join(p['file'] for p in pending)}")
            told = True
        time.sleep(poll)


def scan_note(scan, name):
    """Why addPlugin does not know `name`: its file in scanErrors or
    scanPending (matched by the plugin name in the file name), else ''."""
    key = name.lower()
    hits = [f"{e['file']}: {e['error']}" for e in scan.get("scanErrors") or []
            if key in os.path.basename(e["file"]).lower()]
    hits += [f"{p['file']}: scan still running after {SCAN_WAIT} s" for p in scan.get("scanPending") or []
             if key in os.path.basename(p["file"]).lower()]
    return f" (plugin scan: {'; '.join(hits)})" if hits else ""


def prepare(api, workdir, signal_path, name, fmt, log=lambda s: print(s, file=sys.stderr, flush=True)):
    """Seed a project with the signal on track 0; return (pid, calibration render path)."""
    scan = wait_for_scan(api, log)
    proj = tempfile.mkdtemp(prefix="measure-", dir=workdir)  # measure: a temp folder outside --out
    api("treeClose")
    r = api("treeSeed", dir=proj, label="measure")
    if not r.get("ok"):
        raise RuntimeError(f"treeSeed: {r.get('error')}")
    api("treeSettings", autoBranch=False)
    # length first: a section that grows behind a clip inserts time there
    # and splits the clip (the seed section is 30 s, the signal longer)
    sig = read_wav(signal_path)[0]
    api("updateSection", name="Section 1", length=len(sig) / RATE)
    r = api("addClip", track=0, file=signal_path, section="Section 1")
    if not r.get("ok"):
        raise RuntimeError(f"addClip: {r.get('error')}")
    cal = os.path.join(proj, "calibration.wav")
    render(api, cal)
    check_calibration(sig, read_wav(cal)[0])
    return add_plugin(api, name, fmt, scan), cal, proj


def add_plugin(api, name, fmt, scan=None):
    """The plugin at the start of track 0, as a fresh instance; its id."""
    r = api("addPlugin", name=name, **({"format": fmt} if fmt else {}), track=0, at="start")
    if not r.get("ok"):
        raise RuntimeError(f"addPlugin {name}: {r.get('error')}{scan_note(scan or {}, name)}")
    return r["id"]


def check_calibration(sig, cal, sec=1.0):
    """The render without the plugin is the signal times one path gain:
    the level difference per second (where the signal sounds) stays within
    0.5 dB. Otherwise the signal did not arrive in one piece."""
    n = int(sec * RATE)
    x, y = sig.mean(axis=1), cal.mean(axis=1)[:len(sig)]
    d = []
    for a in range(0, len(x) - n + 1, n):
        lx = db(np.sqrt(np.mean(x[a:a + n] ** 2)))
        if lx > -60:
            d.append((a / RATE, db(np.sqrt(np.mean(y[a:a + n] ** 2))) - lx))
    spread = max(v for _, v in d) - min(v for _, v in d)
    if spread > 0.5:
        worst = min(d, key=lambda q: q[1])
        raise RuntimeError(f"calibration render does not match the signal: level differs by {spread:.1f} dB "
                           f"(at {worst[0]:.0f} s: {worst[1]:.1f} dB)")


def render(api, path):
    r = api("render", file=path, section="Section 1", tail=0.5, bitDepth=32, force=True)
    if not r.get("ok"):
        raise RuntimeError(f"render: {r.get('error')}")


def measure(api, name, fmt, plan, out, quick=False, log=print, silence_bursts=False):
    os.makedirs(os.path.join(out, "music"), exist_ok=True)
    sig, layout = build_signal(quick, silence_bursts=silence_bursts)
    sig_path = os.path.join(out, "signal.wav")
    write_wav(sig_path, sig)
    pid, cal_path, proj = prepare(api, tempfile.mkdtemp(prefix="measure-effect-"), sig_path, name, fmt, log)
    cal, _ = read_wav(cal_path)
    write_wav(os.path.join(out, "calibration.wav"), cal)
    plist = api("listParameters", plugin=pid, limit=1000).get("parameters", [])
    defaults = {p["name"]: p["value"] for p in plist}
    if plan is None:
        plan = auto_plan(api, pid, name, fmt)
    touched = set(plan.get("base", {}))
    for g in plan.get("groups", []):
        touched |= set(g["grid"]) if "grid" in g else {g["param"]}
    missing = sorted(n for n in touched if n not in defaults)
    if missing:
        raise RuntimeError(f"unknown parameters: {missing}; known: {sorted(defaults)[:60]}")
    music = next(s for s in layout if s["kind"] == "music")
    tmp = os.path.join(proj, "render.wav")
    result = {"tool": "measure_effect", "version": VERSION, "created": datetime.datetime.now().isoformat(timespec="seconds"),
              "plugin": {"name": name, "format": fmt}, "rate": RATE, "quick": quick,
              "silenceBursts": silence_bursts, "layout": layout,
              "plan": plan, "thresholds": THRESHOLDS, "settings": []}
    todo = settings_of(plan)
    for i, (sid, over) in enumerate(todo):
        if i:
            # every setting starts from a fresh instance: a plugin that
            # couples parameters inside (e.g. auto gain moves its output
            # when the drive changes) sounds the same for the same values
            # whatever was measured before
            r = api("removePlugin", plugin=pid)
            if not r.get("ok"):
                raise RuntimeError(f"removePlugin {pid}: {r.get('error')}")
            pid = add_plugin(api, name, fmt)
        # only the values of this setting: a default sent after a coupled
        # parameter can undo what the plugin set inside (auto gain)
        vals = dict(plan.get("base", {}), **over)
        texts = {n: set_value(api, pid, n, vals[n]) for n in sorted(vals)}
        if touched - set(vals):
            now = {p["name"]: p.get("text", "") for p in api("listParameters", plugin=pid, limit=1000).get("parameters", [])}
            texts.update({n: now.get(n, "") for n in touched - set(vals)})
        texts = dict(sorted(texts.items()))
        render(api, tmp)
        ren, rate = read_wav(tmp)
        if rate != RATE:
            raise RuntimeError(f"render rate {rate}")
        m, aligned = analyse(cal, ren, layout)
        write_wav(os.path.join(out, "music", re.sub(r"[^A-Za-z0-9=,.+-]+", "_", sid) + ".wav"), seg_of(aligned, music))
        result["settings"].append({"id": sid, "params": over, "texts": texts, "metrics": m})
        log(f"[{i + 1}/{len(todo)}] {sid}: gain@-18 {next((t['gain_db'] for t in m['tones'] if t['f'] == 1000 and t['level'] == -18), None)} dB, "
            f"THD@0 dBFS {m['levels'][-1]['thd_pct']} %")
        if sid == "base":
            # repeatability: the base setting twice
            render(api, tmp)
            m2, _ = analyse(cal, read_wav(tmp)[0], layout)
            result["scatter"] = scatter(m, m2)
    api("treeClose")
    shutil.rmtree(os.path.dirname(proj), ignore_errors=True)
    with open(os.path.join(out, "measurement.json"), "w") as f:
        json.dump(result, f, indent=1)
    with open(os.path.join(out, "report.md"), "w") as f:
        f.write(report(result, out))
    return result


# ---------- compare ----------

def flat(m):
    """Metric -> (threshold key, value) for compare."""
    out = {}
    for t in m["levels"] + m["tones"]:
        k = f"{t['f']}Hz@{t['level']}dB"
        out[f"gain {k}"] = ("gain_db", t["gain_db"])
        for h in range(2, 11):
            if f"h{h}" in t:
                out[f"h{h} {k}"] = ("h2_h5_dbc" if h <= 5 else "h6_h10_dbc", t[f"h{h}"])
        # below -36 dBFS input the rest is near the noise of the plugin and
        # not repeatable (one plugin: 18 dB between two runs at -48 dBFS)
        if t["level"] >= -36:
            out[f"inharm {k}"] = ("inharm_dbc", t["inharm_dbc"])
    for sw in m.get("sweeps", []):
        for p in sw["points"]:
            k = f"sweep {p['f']}Hz@{sw['level']}dB"
            out[f"gain {k}"] = ("gain_db", p["gain_db"])
            for h in range(2, 11):
                if f"h{h}" in p:
                    out[f"h{h} {k}"] = ("h2_h5_dbc" if h <= 5 else "h6_h10_dbc", p[f"h{h}"])
    for which, key in (("lo", "response_lo_db"), ("hi", "response_hi_db")):
        for b in m["response"].get(which, []):
            lo, hi = THRESHOLDS[key]["band"]
            out[f"response {which} {b['f']:g}Hz"] = (key if lo <= b["f"] <= hi else ("response_edge_db" if which == "lo" else key), b["db"])
    for q in m["imd"]:
        out[f"imd {q['test']}"] = ("imd_db", q["imd_db"])
    for k in ("attack", "release"):
        v = m.get("step", {}).get(k, {})
        out[f"{k} gain change"] = ("gain_db", v.get("change_db"))
        if v.get("ms") is not None:
            out[f"{k} ms"] = ("time_ms", v["ms"])
    for q in m.get("bursts", []):
        k = f"burst {q['level']}dB {q['ms']}ms"
        out[f"{k} end"] = ("burst_db", q["end_db"])
        for t, v in q["on"]:
            out[f"{k} on {t}ms"] = ("burst_db", v)
        for t, v in q["off"]:
            out[f"{k} off {t}ms"] = ("burst_db", v)
    for q in m.get("lone", []):
        k = f"lone {q['level']}dB {q['ms']}ms probe {q['probe']}dB" + (f" pause {q['pause']}ms" if q["pause"] is not None else "")
        out[f"{k} end"] = ("lone_db", q["end_db"])
        if "before_db" in q:
            out[f"{k} before"] = ("lone_db", q["before_db"])
        for t, v in q["on"]:
            out[f"{k} on {t}ms"] = ("lone_db", v)
        for t, v in q["off"]:
            out[f"{k} off {t}ms"] = ("lone_db", v)
    if "music" in m:
        out["music rms"] = ("music_rms_db", m["music"]["rms_db"])
        for b in m["music"]["bands"]:
            lo, hi = THRESHOLDS["music_band_db"]["band"]
            if lo <= b["f"] <= hi:
                out[f"music band {b['f']:g}Hz"] = ("music_band_db", b["db"])
    for i, p in enumerate(m.get("shape", [])):
        if p["out"] is not None:
            out[f"shape in={p['in']:+.2f}"] = ("shape", p["out"])
    return out


def judge(key, a, b, th):
    t = th[key]
    if a is None or b is None:
        return None
    floor = t.get("floor")
    if floor is not None and a < floor and b < floor:
        return True
    if t["kind"] == "max":
        return b <= a + t["limit"]
    if t["kind"] == "rel":
        return abs(b - a) <= max(t["limit"] * abs(a), t.get("min", 0))
    return abs(b - a) <= t["limit"]


def scatter(m1, m2):
    """Largest difference per threshold key between two renders of the same setting."""
    f1, f2 = flat(m1), flat(m2)
    out = {}
    for k, (key, a) in f1.items():
        b = f2.get(k, (None, None))[1]
        if a is not None and b is not None:
            out[key] = round(max(out.get(key, 0.0), abs(b - a)), 4)
    return out


def compare(a, b, th=None):
    th = th or THRESHOLDS
    sb = {s["id"]: s for s in b["settings"]}
    rows = []
    for s in a["settings"]:
        if s["id"] not in sb:
            continue
        fa, fb = flat(s["metrics"]), flat(sb[s["id"]]["metrics"])
        for k, (key, va) in fa.items():
            vb = fb.get(k, (None, None))[1]
            ok = judge(key, va, vb, th)
            if ok is not None:
                rows.append({"setting": s["id"], "metric": k, "key": key, "a": va, "b": vb,
                             "diff": round(vb - va, 3), "ok": ok})
    return rows


# ---------- report ----------

def svg_chart(title, series, xlabel, ylabel, logx=False):
    """series: [(name, [(x, y)])] -> small SVG line chart."""
    W, H, L, B, R = 760, 300, 55, 40, 200   # R: legend column right of the plot
    pts = [(x, y) for _, s in series for x, y in s if y is not None]
    if not pts:
        return ""
    tx = (lambda v: math.log10(v)) if logx else (lambda v: v)
    xs, ys = [tx(p[0]) for p in pts], [p[1] for p in pts]
    x0, x1 = min(xs), max(xs)
    if x1 - x0 < 1e-9:
        x1 = x0 + 1
    y0, y1 = min(ys), max(ys)
    if y1 - y0 < 1e-6:
        y0, y1 = y0 - 1, y1 + 1
    pad = (y1 - y0) * 0.05
    y0, y1 = y0 - pad, y1 + pad
    px = lambda v: L + (tx(v) - x0) / (x1 - x0) * (W - L - R)
    py = lambda v: H - B - (v - y0) / (y1 - y0) * (H - B - 25)
    colors = ["#1f6feb", "#d73a49", "#2da44e", "#bf8700", "#8250df", "#0a7ea4", "#cf222e", "#57606a"]
    o = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" font-family="sans-serif" font-size="11">',
         f'<rect width="{W}" height="{H}" fill="white"/><text x="{W / 2}" y="15" text-anchor="middle" font-size="13">{title}</text>',
         f'<line x1="{L}" y1="{H - B}" x2="{W - R}" y2="{H - B}" stroke="#888"/><line x1="{L}" y1="25" x2="{L}" y2="{H - B}" stroke="#888"/>',
         f'<text x="{(W - R + L) / 2}" y="{H - 5}" text-anchor="middle">{xlabel}</text>',
         f'<text x="12" y="{H / 2}" transform="rotate(-90 12 {H / 2})" text-anchor="middle">{ylabel}</text>']
    for k in range(5):
        v = y0 + (y1 - y0) * k / 4
        o.append(f'<text x="{L - 4}" y="{py(v) + 4:.1f}" text-anchor="end">{v:.1f}</text>')
    ticks = [20, 100, 1000, 10000] if logx else [x0 + (x1 - x0) * k / 4 for k in range(5)]
    for v in ticks:
        if (tx(v) >= x0 and tx(v) <= x1):
            o.append(f'<text x="{px(v):.1f}" y="{H - B + 14}" text-anchor="middle">{v:g}</text>')
    for i, (name, s) in enumerate(series):
        c = colors[i % len(colors)]
        dash = ' stroke-dasharray="5,3"' if i >= len(colors) else ""
        p = " ".join(f"{px(x):.1f},{py(y):.1f}" for x, y in s if y is not None)
        o.append(f'<polyline fill="none" stroke="{c}" stroke-width="1.6"{dash} points="{p}"/>')
        o.append(f'<line x1="{W - R + 12}" y1="{27 + 13 * i}" x2="{W - R + 30}" y2="{27 + 13 * i}" stroke="{c}" stroke-width="2"{dash}/>')
        o.append(f'<text x="{W - R + 34}" y="{31 + 13 * i}" fill="{c}">{name}</text>')
    o.append("</svg>")
    return "\n".join(o)


def groups_of(result):
    """{group id: [setting]} plus base."""
    g = {}
    for s in result["settings"]:
        g.setdefault(s["id"].split(":")[0], []).append(s)
    return g


def report(result, out):
    p = result["plugin"]
    lines = [f"# Measurement: {p['name']} ({p.get('format') or 'auto'})", "",
             f"- Tool: tools/measure_effect.py, version {result['version']}, {result['created']}",
             f"- Settings: {len(result['settings'])}; lag against the calibration (cross-correlation, includes the delay of filters): "
             f"{sorted({s['metrics']['latency_samples'] for s in result['settings']})} samples",
             "- IMD: products against the level of the input tone; attack/release: time until the gain stays within 10 % "
             "of its new value (window 350 ms, \">=\" = still moving at its end); bursts: gain of the tone over one period, "
             "against the quiet tone before the burst.",
             "- Signal: 220 Hz in level steps, tones 100 Hz / 1 kHz / 5 kHz at -18 and -6 dBFS, "
             f"exponential sine sweeps {SWEEP_RANGE[0]:g} Hz-{SWEEP_RANGE[1]:g} Hz at {' / '.join(str(v) for v in SWEEP_LEVELS)} dBFS "
             f"(harmonics read at {', '.join(str(v) for v in SWEEP_POINTS)} Hz), IMD SMPTE (60 Hz + 7 kHz 4:1) "
             "and CCIF (19 + 20 kHz), level step -30 / -6 / -30 dBFS at 1 kHz, short bursts (3-100 ms, -18 / -6 / 0 dBFS) on a "
             "-30 dBFS tone at 1102.5 Hz, impulse -20 dBFS, white noise -36 and -12 dBFS RMS, "
             "generated music clip (kick, snare, hats, bass, chords).",
             "- All values against the calibration render without the plugin (same track, same main).", ""]
    if "scatter" in result:
        lines += ["## Repeatability (base rendered twice)", "",
                  "| metric | largest difference |", "|---|---|"]
        lines += [f"| {k} | {v} |" for k, v in sorted(result["scatter"].items())] + [""]
    lines += ["## Summary per setting", "",
              "| setting | values | gain 1k@-18 | H2/H3 1k@-6 dBc | THD 220@-12 / @0 % | out 220@0 dBFS | resp 100 / 10k (lo) | inharm 5k@-6 | IMD smpte / ccif | attack / release ms | music gain / crest |",
              "|---|---|---|---|---|---|---|---|---|---|---|"]
    ms = lambda v: None if not v or v.get("ms") is None else (">=" if v.get("capped") else "") + str(v["ms"])
    for s in result["settings"]:
        m = s["metrics"]
        t = lambda f, lv: next((q for q in m["tones"] if q["f"] == f and q["level"] == lv), {})
        lv = lambda L: next((q for q in m["levels"] if q["level"] == L), m["levels"][-1])
        r = {b["f"]: b["db"] for b in m["response"].get("lo", [])}
        imd = {q["test"]: q["imd_db"] for q in m["imd"]}
        st = m.get("step", {})
        vals = ", ".join(f"{k}={v}" for k, v in s["texts"].items() if k in s["params"]) or "defaults"
        lines.append(f"| {s['id']} | {vals} | {t(1000, -18).get('gain_db')} | {t(1000, -6).get('h2')} / {t(1000, -6).get('h3')} | "
                     f"{lv(-12).get('thd_pct')} / {m['levels'][-1]['thd_pct']} | {m['levels'][-1]['out_db']} | "
                     f"{r.get(100)} / {r.get(10000)} | {t(5000, -6).get('inharm_dbc')} | {imd.get('smpte')} / {imd.get('ccif')} | "
                     f"{ms(st.get('attack'))} / {ms(st.get('release'))} | "
                     f"{m.get('music', {}).get('gain_db')} / {m.get('music', {}).get('crest_db')} |")
    lines.append("")
    charts = os.path.join(out, "charts")
    os.makedirs(charts, exist_ok=True)
    for gid, ss in groups_of(result).items():
        if gid == "base":
            ss = [s for s in result["settings"] if s["id"] == "base"]
        parts = [dict(kv.split("=", 1) for kv in s["id"].split(":", 1)[-1].split(",") if "=" in kv) for s in ss]
        same = {k for k in parts[0] if all(p.get(k) == parts[0][k] for p in parts)} if len(parts) > 1 else set()
        name = lambda s: ",".join(kv for kv in s["id"].split(":", 1)[-1].split(",") if kv.split("=", 1)[0] not in same) or s["id"]
        made = []
        for fn, title, series, xl, yl, logx in (
            ("level", "Level curve (220 Hz)", [(name(s), [(q["level"], q["out_db"]) for q in s["metrics"]["levels"]]) for s in ss], "input dBFS", "output dBFS", False),
            ("h2", "H2 against level (220 Hz)", [(name(s), [(q["level"], q.get("h2")) for q in s["metrics"]["levels"]]) for s in ss], "input dBFS", "dBc", False),
            ("h3", "H3 against level (220 Hz)", [(name(s), [(q["level"], q.get("h3")) for q in s["metrics"]["levels"]]) for s in ss], "input dBFS", "dBc", False),
            ("sweep-h2", "H2 against frequency (sweep at -6 dBFS)", [(name(s), [(p["f"], p.get("h2")) for sw in s["metrics"].get("sweeps", []) if sw["level"] == -6 for p in sw["points"]]) for s in ss], "Hz", "dBc", True),
            ("sweep-h3", "H3 against frequency (sweep at -6 dBFS)", [(name(s), [(p["f"], p.get("h3")) for sw in s["metrics"].get("sweeps", []) if sw["level"] == -6 for p in sw["points"]]) for s in ss], "Hz", "dBc", True),
            ("resp-lo", "Frequency response, -36 dBFS", [(name(s), [(b["f"], b["db"]) for b in s["metrics"]["response"]["lo"]]) for s in ss], "Hz", "dB", True),
            ("resp-hi", "Frequency response, -12 dBFS", [(name(s), [(b["f"], b["db"]) for b in s["metrics"]["response"]["hi"]]) for s in ss], "Hz", "dB", True),
            ("shape", "Transfer curve, 220 Hz at 0 dBFS", [(name(s), [(p["in"], p["out"]) for p in s["metrics"]["shape"]]) for s in ss], "input", "output", False),
            ("step", "Gain after the level steps (1 kHz)", [(name(s), [tuple(v) for v in s["metrics"]["step"]["trace"]]) for s in ss], "ms", "dB", False),
            ("burst", "Gain around the 30 ms burst at -6 dBFS (1102.5 Hz)",
             [(name(s), [tuple(v) for q in s["metrics"].get("bursts", []) if (q["level"], q["ms"]) == (-6, 30) for v in q["trace"]]) for s in ss],
             "ms", "dB", False)):
            svg = svg_chart(title, series, xl, yl, logx)
            if svg:
                f = re.sub(r"[^A-Za-z0-9-]+", "_", gid) + f"-{fn}.svg"
                with open(os.path.join(charts, f), "w") as fh:
                    fh.write(svg)
                made.append(f"![{title}](charts/{f})")
        lines += [f"## Group {gid}", ""] + made + [""]
        lines += ["| setting | input dBFS | out dBFS | " + " | ".join(f"H{h} dBc" for h in range(2, 8)) + " | THD % |",
                  "|---|---|---|" + "---|" * 7]
        for s in ss:
            for q in s["metrics"]["levels"]:
                if q["level"] in (-24, -12, 0):
                    lines.append(f"| {s['id']} | {q['level']} | {q['out_db']} | " + " | ".join(str(q.get(f'h{h}')) for h in range(2, 8))
                                 + f" | {q['thd_pct']} |")
        lines.append("")
    lines += ["## Proposed thresholds (compare)", "", "| key | limit | kind | floor | what |", "|---|---|---|---|---|"]
    for k, t in THRESHOLDS.items():
        lines.append(f"| {k} | {t['limit']} | {t['kind']} | {t.get('floor', '')} | {t['why']} |")
    return "\n".join(lines) + "\n"


def compare_report(a, b, rows):
    bad = [r for r in rows if not r["ok"]]
    lines = [f"# Compare: {a['plugin']['name']} vs {b['plugin']['name']}", "",
             f"- Settings in both: {len({r['setting'] for r in rows})}; checks: {len(rows)}; failed: {len(bad)}", ""]
    per = {}
    for r in rows:
        per.setdefault(r["key"], [0, 0])
        per[r["key"]][0] += 1
        per[r["key"]][1] += 0 if r["ok"] else 1
    lines += ["| key | checks | failed |", "|---|---|---|"] + [f"| {k} | {v[0]} | {v[1]} |" for k, v in per.items()] + [""]
    if bad:
        lines += ["## Failed", "", "| setting | metric | A | B | diff |", "|---|---|---|---|---|"]
        lines += [f"| {r['setting']} | {r['metric']} | {r['a']} | {r['b']} | {r['diff']} |" for r in bad[:300]]
    return "\n".join(lines) + "\n"


# ---------- main ----------

def connect(args, workdir):
    import profile_plugin as pp
    if args.port:
        return pp.Dawd(args.port), None
    port = pp.free_port(7700)
    proc = pp.start_dawd(port, workdir)
    return pp.Dawd(port), proc


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for c in ("plan", "measure"):
        p = sub.add_parser(c)
        p.add_argument("--plugin", required=True)
        p.add_argument("--format")
        p.add_argument("--port", type=int)
        if c == "measure":
            p.add_argument("--plan")
            p.add_argument("--out", required=True)
            p.add_argument("--quick", action="store_true", help="fewer level steps, shorter noise and music")
            p.add_argument("--silence-bursts", action="store_true",
                           help="add bursts from silence and after short gaps, each followed by a quiet probe tone (key lone_db)")
    p = sub.add_parser("compare")
    p.add_argument("a")
    p.add_argument("b")
    p.add_argument("--thresholds", help="JSON with keys of THRESHOLDS to override")
    p.add_argument("--report")
    p = sub.add_parser("report")
    p.add_argument("measurement")
    args = ap.parse_args()

    if args.cmd == "compare":
        a, b = json.load(open(args.a)), json.load(open(args.b))
        th = dict(THRESHOLDS)
        if args.thresholds:
            for k, v in json.load(open(args.thresholds)).items():
                th[k] = dict(th.get(k, {}), **v)
        rows = compare(a, b, th)
        text = compare_report(a, b, rows)
        if args.report:
            open(args.report, "w").write(text)
        print(text)
        sys.exit(0 if rows and all(r["ok"] for r in rows) else 1)
    if args.cmd == "report":
        r = json.load(open(args.measurement))
        open(os.path.join(os.path.dirname(args.measurement), "report.md"), "w").write(report(r, os.path.dirname(args.measurement)))
        return

    workdir = tempfile.mkdtemp(prefix="measure-effect-")
    api, proc = connect(args, workdir)
    try:
        if args.cmd == "plan":
            sig, _ = build_signal(True)
            sp = os.path.join(workdir, "signal.wav")
            write_wav(sp, sig)
            pid, _, _ = prepare(api, workdir, sp, args.plugin, args.format)
            print(json.dumps(auto_plan(api, pid, args.plugin, args.format), indent=1))
        else:
            plan = json.load(open(args.plan)) if args.plan else None
            measure(api, args.plugin, args.format, plan, os.path.abspath(args.out), args.quick,
                    log=lambda s: print(s, flush=True), silence_bursts=args.silence_bursts)
            print(f"report: {os.path.join(os.path.abspath(args.out), 'report.md')}")
    finally:
        if proc:
            try:
                api("quit")
            except Exception:
                pass
            proc.wait(timeout=30)


if __name__ == "__main__":
    main()
