#!/usr/bin/env python3
"""Measure an instrument with test notes: notes in, audio out. Pitch,
harmonics, velocity, envelope per note length, legato, polyphony, drift,
the response of a filter against a reference setting, CPU time per voice.
Any instrument is measured the same way, so two instruments (or one module
of each) can be compared against thresholds.

    tools/measure_instrument.py plan --plugin NAME [--format VST3] [--port P] > plan.json
    tools/measure_instrument.py measure --plugin NAME [--format VST3] [--plan plan.json] --out DIR [--port P] [--quick] [--repeats N] [--no-cpu]
    tools/measure_instrument.py compare A/measurement.json B/measurement.json [--thresholds t.json] [--report out.md]
    tools/measure_instrument.py report DIR/measurement.json

The sibling of tools/measure_effect.py for effects; the plan has the same
form (base, groups with values or grid, ids; see there). measure starts
its own unidaw instance or uses --port of a running one. Every setting
gets a fresh project with a fresh instance and only its own values.

Analogue-style instruments never sound the same twice (free-running
oscillators, drift, random per note), so a null test between two renders
says nothing. Every setting is therefore rendered --repeats times
(default 3), each time on a fresh instance after another number of
unmeasured notes (some instruments start their random numbers the same way
every time), and every metric is kept as mean, standard deviation and
count. compare allows the threshold plus SE_K standard errors of the
difference; more repeats make it sharper. Scatter of B counts only up to
twice that of A, so an erratic B does not pass by its scatter. How much an
instrument varies is a metric of its own (spread_*, drift_*), compared as
a ratio.

Test notes (segments), all of them unless the plan names some:

    pitch     single notes from C1 to C7: tuning, level, harmonics 1-16, noise
    velocity  C3 from soft to loud: level and brightness
    length    C3 from 20 ms to 3 s: attack, level over time, release
    repeat    the same note several times: spread of level, pitch, harmonics
    hold      one long note: drift of pitch and level, fine spectrum
    legato    C3 to G3, overlapping and detached: glide time, dip at the change
    poly      1 to 12 notes at once: how many sound, how the level grows

Measure one module at a time: "base" switches everything else off (filter
open, gate as amplifier envelope, no effects, no modulation), a group
turns the knobs of the module. More fields of the plan:

    {"plugin": {...}, "base": {...},
     "transpose": -12,             the instrument sounds this many semitones off the note
     "holdPitch": 45,              note of the hold segment
     "gap": 1.0,                   seconds after each note (longer for long releases)
     "segments": ["pitch", "hold"],
     "groups": [{"id": "cutoff", "param": "Cutoff", "values": [0.2, 0.5, 1],
                 "segments": ["hold"], "reference": "cutoff:Cutoff=1", "cpu": true}]}

reference: id of the setting with the module out of the way (e.g. the
filter open). The hold spectrum of each setting of the group against it is
the response of the module: 1/6-octave bands, cutoff, slope, resonance
peak. A noise source fills every band; with a pitched source only bands
with a harmonic count. The reference needs the hold segment too.

CPU: CPU time (user + system) of unidaw and its plugin processes while a
chord of 1, 2, 4 ... voices is rendered, the best of three rounds; the
slope is the load per voice in percent of one core at real time. Base
only, and settings of groups with "cpu": true. Other programs on the
machine slow the cores down: compare two instruments only from
measurements taken under the same load (the load average is in the result).

Results in --out: measurement.json, report.md with SVG charts and
audio/<id>.wav (the first render of each setting). Needs numpy.
"""
import argparse
import datetime
import json
import math
import os
import re
import shutil
import sys
import tempfile

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import measure_effect as me  # noqa: E402

VERSION = 1
RATE = me.RATE
SEGMENTS = ("pitch", "velocity", "length", "repeat", "hold", "legato", "poly")
LEAD = 0.3                     # s before the first note
GAP = 1.0                      # s after each note
VEL = 100
C3 = 48
PITCHES, PITCHES_QUICK = (24, 36, 48, 60, 72, 84, 96), (36, 60, 84)
VELOCITIES, VELOCITIES_QUICK = (1, 16, 32, 48, 64, 80, 96, 112, 127), (32, 80, 127)
LENGTHS, LENGTHS_QUICK = (0.02, 0.05, 0.1, 0.3, 1.0, 3.0), (0.05, 1.0)
REPEATS, REPEATS_QUICK = 8, 4
HOLD, HOLD_QUICK = 8.0, 4.0
HOLD_PITCH = 45
CHORDS, CHORDS_QUICK = (1, 2, 4, 8, 12), (1, 4, 12)   # semitones from C3: in one octave no harmonic hits a fundamental
LEGATO_TO = 7                  # semitones; below an octave the pitch track is unambiguous
LEGATO_HOLD, LEGATO_OVERLAP, LEGATO_PAUSE = 0.7, 0.05, 0.03
HARMONICS = 16
ENV_MS = (2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000)
CPU_VOICES, CPU_HOLD, CPU_HOLD_QUICK, CPU_ROUNDS = (1, 2, 4, 8, 12), 10.0, 5.0, 3
SIXTHS = [25 * 2 ** (i / 6) for i in range(59)]        # 25 Hz ... 20 kHz
SE_K = 3.0

# Proposed thresholds (compare). Kind: abs — |b - a| <= limit; rel —
# |b - a| <= limit * |a|, at least min; ratio — the larger value at most
# limit times the smaller one. floor: values below it count as the floor.
THRESHOLDS = {
    "cents":        {"limit": 3.0, "kind": "abs", "why": "tuning per note"},
    "level_db":     {"limit": 1.0, "kind": "abs", "why": "RMS level per note and velocity"},
    "h1_h8_db":     {"limit": 1.5, "kind": "abs", "floor": -60, "why": "harmonics 1-8 against the level of the note"},
    "h9_h16_db":    {"limit": 3.0, "kind": "abs", "floor": -60, "why": "harmonics 9-16"},
    "rest_db":      {"limit": 3.0, "kind": "abs", "floor": -40, "why": "everything between the harmonics (noise, aliasing, beating)"},
    "side_db":      {"limit": 3.0, "kind": "abs", "floor": -50, "why": "stereo side against mid"},
    "centroid":     {"limit": 0.06, "kind": "rel", "why": "brightness (centre of the spectrum, one semitone)"},
    "attack_ms":    {"limit": 0.2, "kind": "rel", "min": 3.0, "why": "note start until 3 dB below the loudest moment"},
    "env_db":       {"limit": 1.5, "kind": "abs", "floor": -50, "why": "level over time against the loudest moment"},
    "release_ms":   {"limit": 0.2, "kind": "rel", "min": 8.0, "why": "note end until 20 and 40 dB below"},
    "glide_ms":     {"limit": 0.2, "kind": "rel", "min": 10.0, "why": "10 to 90 % of the way between two notes"},
    "dip_db":       {"limit": 2.0, "kind": "abs", "floor": -40, "why": "lowest level at the change between two notes"},
    "voices":       {"limit": 0.0, "kind": "abs", "why": "sounding notes of a chord"},
    "poly_db":      {"limit": 1.0, "kind": "abs", "why": "level of a chord against one note"},
    "spread_cents": {"limit": 1.8, "kind": "ratio", "floor": 0.5, "why": "standard deviation of the pitch over equal notes"},
    "spread_db":    {"limit": 1.8, "kind": "ratio", "floor": 0.3, "why": "standard deviation of level and harmonics over equal notes"},
    "drift_cents":  {"limit": 2.0, "kind": "ratio", "floor": 0.5, "why": "standard deviation of the pitch within a long note"},
    "drift_db":     {"limit": 2.0, "kind": "ratio", "floor": 0.3, "why": "standard deviation of the level within a long note"},
    "response_db":  {"limit": 1.0, "kind": "abs", "floor": -50, "why": "module against its reference setting, 1/6 octaves"},
    "cutoff":       {"limit": 0.03, "kind": "rel", "why": "-3 dB point of that response (half a semitone)"},
    "slope_db":     {"limit": 2.0, "kind": "abs", "why": "dB per octave above the cutoff"},
    "peak_db":      {"limit": 1.0, "kind": "abs", "why": "resonance peak of that response"},
}


def hz(pitch):
    return 440.0 * 2 ** ((pitch - 69) / 12)


def cents(f, ref):
    return 1200 * math.log2(f / ref)


# ---------- test notes ----------

def build_notes(quick=False, segments=None, gap=GAP, hold_pitch=HOLD_PITCH, lead_in=0):
    """(notes, layout, length in s). A note is {pitch, start, length,
    velocity} as addMidiClip takes it; a layout entry has kind, start (first
    note on), hold (until the last note off), end (next note on) and what
    was played. lead_in: so many unmeasured notes first. An instrument whose
    random numbers start the same in every fresh instance would play the same
    "random" notes in every render; after another number of notes it is
    somewhere else in its sequence."""
    want = segments or SEGMENTS
    unknown = sorted(set(want) - set(SEGMENTS))
    if unknown:
        raise ValueError(f"unknown segments: {unknown}; known: {list(SEGMENTS)}")
    notes = [{"pitch": C3 + 12, "start": round(LEAD + i * 0.31, 6), "length": 0.1, "velocity": VEL} for i in range(lead_in)]
    layout = []
    pos = LEAD + (lead_in * 0.31 + gap if lead_in else 0)

    def put(kind, played, hold, **meta):
        nonlocal pos
        for pitch, at, length, vel in played:
            notes.append({"pitch": pitch, "start": round(pos + at, 6), "length": round(length, 6), "velocity": vel})
        layout.append({"kind": kind, "start": round(pos, 6), "hold": round(hold, 6), "end": round(pos + hold + gap, 6), **meta})
        pos += hold + gap

    for kind in SEGMENTS:
        if kind not in want:
            continue
        if kind == "pitch":
            for p in PITCHES_QUICK if quick else PITCHES:
                put(kind, [(p, 0, 1.0, VEL)], 1.0, pitch=p)
        elif kind == "velocity":
            for v in VELOCITIES_QUICK if quick else VELOCITIES:
                put(kind, [(C3, 0, 0.6, v)], 0.6, pitch=C3, velocity=v)
        elif kind == "length":
            for s in LENGTHS_QUICK if quick else LENGTHS:
                put(kind, [(C3, 0, s, VEL)], s, pitch=C3)
        elif kind == "repeat":
            for i in range(REPEATS_QUICK if quick else REPEATS):
                put(kind, [(C3, 0, 0.6, VEL)], 0.6, pitch=C3, index=i)
        elif kind == "hold":
            s = HOLD_QUICK if quick else HOLD
            put(kind, [(hold_pitch, 0, s, VEL)], s, pitch=hold_pitch)
        elif kind == "legato":
            for name, second in (("overlap", LEGATO_HOLD - LEGATO_OVERLAP), ("detached", LEGATO_HOLD + LEGATO_PAUSE)):
                put(kind, [(C3, 0, LEGATO_HOLD, VEL), (C3 + LEGATO_TO, second, 1.0, VEL)], second + 1.0,
                    pitch=C3, to=C3 + LEGATO_TO, change=second, mode=name)
        elif kind == "poly":
            for n in CHORDS_QUICK if quick else CHORDS:
                put(kind, [(C3 + i, 0, 1.0, VEL) for i in range(n)], 1.0, pitch=C3, notes=n)
    return notes, layout, pos


# ---------- analysis ----------

def cut(y, start, length):
    a = max(int(round(start * RATE)), 0)
    return y[a:a + int(round(length * RATE))]


def rms_db(x):
    return me.db(math.sqrt(float(np.mean(np.square(x))) if len(x) else 0.0))


def power_spectrum(x):
    """(bin width in Hz, power per bin) with a Blackman-Harris window (main
    lobe +-4 bins, side lobes at -92 dB); the sum over the bins is the mean
    square of x."""
    u = 2 * np.pi * np.arange(len(x)) / (len(x) - 1)
    w = 0.35875 - 0.48829 * np.cos(u) + 0.14128 * np.cos(2 * u) - 0.01168 * np.cos(3 * u)
    p = np.abs(np.fft.rfft(x * w)) ** 2 * 2 / (len(x) * np.sum(w ** 2))
    return RATE / len(x), p


def fundamental(x, f):
    """Frequency of the partial near f (+-1.5 semitones), by a parabola
    through the peak of the zero-padded spectrum."""
    n = 1 << int(math.ceil(math.log2(len(x) * 8)))
    s = np.abs(np.fft.rfft(x * np.hanning(len(x)), n))
    a, b = int(f * 2 ** (-1.5 / 12) * n / RATE), int(f * 2 ** (1.5 / 12) * n / RATE) + 1
    k = a + int(np.argmax(s[a:b + 1]))
    l, c, r = (math.log(max(float(s[j]), 1e-30)) for j in (k - 1, k, k + 1))
    d = l - 2 * c + r
    return (k + (0.5 * (l - r) / d if abs(d) > 1e-12 else 0.0)) * RATE / n


def tone_of(x, f):
    """Level, harmonics and rest of a steady stretch of one note at nominal
    f. cents and harmonics are None if the sound has no pitch there (less
    than half of the energy on the harmonics). Harmonics in dB against the
    level of the note, so a missing fundamental does not shift the others."""
    out = {"level_db": round(rms_db(x), 3), "cents": None, "rest_db": None, "centroid": None, "harmonics": {}}
    if out["level_db"] < -90:
        return out
    width, p = power_spectrum(x)
    fr = np.arange(len(p)) * width
    audible = fr >= 15
    total = float(np.sum(p[audible]))
    out["centroid"] = round(float(np.sum(fr[audible] * p[audible]) / total), 1)
    f0 = fundamental(x, f)
    tonal = 0.0
    for h in range(1, int(RATE / 2 / f0) + 1):
        # main lobe, or +-10 cents: a drifting partial smears with its number
        reach = min(max(4.0, 0.006 * h * f0 / width), 0.25 * f0 / width)
        a, b = int(round(h * f0 / width - reach)), int(round(h * f0 / width + reach))
        e = float(np.sum(p[max(a, 0):b + 1]))
        tonal += e
        if h <= HARMONICS and h * f0 < 0.45 * RATE:
            out["harmonics"][h] = round(10 * math.log10(max(e / total, 1e-12)), 2)
    if tonal < 0.5 * total:
        out["harmonics"] = {}
        return out
    out["cents"] = round(cents(f0, f), 3)
    out["rest_db"] = round(10 * math.log10(max(1 - tonal / total, 1e-12)), 2)
    return out


def envelope(x, f):
    """Amplitude over time: analytic signal, averaged over one period of f
    (at least 2 ms)."""
    pad = int(0.02 * RATE)
    e = me.envelope(np.concatenate([np.zeros(pad), x, np.zeros(pad)]), max(2.0, 1000.0 / f))
    return e[pad:pad + len(x)]


def note_shape(y, s, f):
    """Attack, level over time and release of one note."""
    x = cut(y, s["start"], s["end"] - s["start"])
    e = envelope(x, f)
    off = min(int(round(s["hold"] * RATE)), len(e) - 1)
    # a short note may peak after its end (slow attack stages)
    top = float(np.max(e))
    out = {"attack_ms": None, "env": [], "release20_ms": None, "release40_ms": None, "trace": []}
    if me.db(top) < -90:
        return out
    out["attack_ms"] = round(int(np.argmax(e >= top * 10 ** (-3 / 20))) / RATE * 1000, 2)
    for ms in ENV_MS:
        i = int(ms / 1000 * RATE)
        if i < off:
            out["env"].append([ms, round(me.db(e[i] / top), 2)])
    ref = float(np.mean(e[max(0, off - int(0.02 * RATE)):off + 1]))
    for down in (20, 40):
        below = np.nonzero(e[off:] < ref * 10 ** (-down / 20))[0]
        if len(below) and ref > 1e-6:
            out[f"release{down}_ms"] = round(float(below[0]) / RATE * 1000, 2)
    hop = max(1, len(e) // 200)
    out["trace"] = [[round(i / RATE * 1000, 1), round(me.db(e[i] / top, -80), 1)] for i in range(0, len(e), hop)]
    return out


def drift(x, f):
    """Pitch and level within a steady note: the fundamental is moved to
    0 Hz and averaged over 100 ms; its phase steps are the pitch."""
    n = np.arange(len(x))
    win = np.hanning(int(0.1 * RATE))
    size = 1 << int(math.ceil(math.log2(len(x) + len(win))))
    z = np.fft.ifft(np.fft.fft(x * np.exp(-2j * np.pi * f * n / RATE), size) * np.fft.fft(win / np.sum(win), size))[:len(x)]
    z = z[len(win):]
    hop = int(0.05 * RATE)
    z = z[::hop]
    step = np.angle(z[1:] * np.conj(z[:-1])) * RATE / hop / (2 * np.pi)
    c = 1200 * np.log2(np.maximum(1 + step / f, 1e-3))
    lv = 20 * np.log10(np.maximum(np.abs(z), 1e-9))
    return {"cents_sd": round(float(np.std(c)), 3), "db_sd": round(float(np.std(lv)), 3),
            "trace": [[round(i * 0.05, 2), round(float(v), 2)] for i, v in enumerate(c - np.mean(c))]}


def bands(x):
    """Power in 1/6 octaves (dB), None where the window is too short."""
    width, p = power_spectrum(x)
    out = []
    for fc in SIXTHS:
        a, b = int(math.ceil(fc * 2 ** (-1 / 12) / width)), int(math.ceil(fc * 2 ** (1 / 12) / width))
        ok = b > a and b < len(p)
        out.append(round(10 * math.log10(max(float(np.sum(p[a:b])), 1e-20)), 2) if ok else None)
    return out


def legato(y, s, f1, f2):
    """Glide time and level dip at the change from f1 to f2. The pitch comes
    from the autocorrelation in a range below one octave."""
    lo, hi = f1 * 2 ** (-1.5 / 12), f2 * 2 ** (1.5 / 12)
    lag0, lag1 = int(RATE / hi), int(math.ceil(RATE / lo))
    win, hop = int(2 * RATE / f1), int(0.0025 * RATE)
    at = s["start"] + s["change"]
    x = cut(y, at - 0.2, 0.2 + 0.9)
    total = cents(f2, f1)
    track = []
    for i in range(0, len(x) - win - lag1 - 1, hop):
        a = x[i:i + win]
        ea = float(np.dot(a, a))
        if ea < 1e-10 * win:
            continue
        r = []
        for lag in range(lag0, lag1 + 1):
            b = x[i + lag:i + lag + win]
            r.append(float(np.dot(a, b)) / math.sqrt(ea * float(np.dot(b, b)) + 1e-20))
        k = int(np.argmax(r))
        if r[k] < 0.6:
            continue
        d = 0.0
        if 0 < k < len(r) - 1:
            q = r[k - 1] - 2 * r[k] + r[k + 1]
            d = 0.5 * (r[k - 1] - r[k + 1]) / q if abs(q) > 1e-12 else 0.0
        # the pitch belongs to the middle of the compared stretch
        track.append(((i + (win + lag0 + k) / 2) / RATE - 0.2, cents(RATE / (lag0 + k + d), f1)))
    out = {"mode": s["mode"], "glide_ms": None, "dip_db": None,
           "trace": [[round(t * 1000, 1), round(c, 1)] for t, c in track[::2]]}
    after = [q for q in track if q[0] >= -0.03]
    if track and after:
        t10 = next((t for t, c in after if c > 0.1 * total), None)
        t90 = next((t for t, c in after if c > 0.9 * total), None)
        if t10 is not None and t90 is not None:
            out["glide_ms"] = round((t90 - t10) * 1000, 1)
    e = envelope(x, f1)
    m = int(0.2 * RATE)
    before = float(np.median(e[int(0.05 * RATE):m - int(0.06 * RATE)]))
    if before > 1e-5:
        out["dip_db"] = round(me.db(float(np.min(e[m - int(0.04 * RATE):m + int(0.1 * RATE)])) / before), 2)
    return out


def sounding(x, n, f1):
    """How many of the n semitones from f1 up sound: fundamentals at most
    30 dB below the loudest one."""
    width, p = power_spectrum(x)
    lv = []
    for i in range(n):
        c = f1 * 2 ** (i / 12) / width
        reach = max(2.0, 0.012 * c)
        lv.append(float(np.max(p[int(round(c - reach)):int(round(c + reach)) + 1])))
    return int(sum(v > max(lv) * 1e-3 for v in lv)) if max(lv) > 1e-12 else 0


def null_depth(a, b):
    """What is left of b after subtracting a, best shift and gain (dB
    against b): how far a null test between two equal notes gets. The slope
    of a takes the part of the shift below one sample."""
    n = min(len(a), len(b))
    a, b = a[:n], b[:n]
    size = 1 << int(math.ceil(math.log2(2 * n)))
    c = np.fft.irfft(np.fft.rfft(b, size) * np.conj(np.fft.rfft(a, size)), size)
    m = int(0.01 * RATE)
    lag = int(np.argmax(np.abs(np.concatenate([c[-m:], c[:m + 1]])))) - m
    a2, b2 = (a[:n - lag], b[lag:]) if lag >= 0 else (a[-lag:], b[:n + lag])
    basis = np.stack([a2, np.gradient(a2)], axis=1)
    g = np.linalg.lstsq(basis, b2, rcond=None)[0]
    return round(rms_db(b2 - basis @ g) - rms_db(b2), 1)


def analyse(ren, layout, transpose=0):
    """Metrics of one render (samples x 2) of the notes of build_notes."""
    y = ren.mean(axis=1)
    side = (ren[:, 0] - ren[:, 1]) / 2 if ren.shape[1] > 1 else np.zeros(len(y))
    m = {}
    f_of = lambda p: hz(p + transpose)
    one = None
    bleed = -200.0
    for s in layout:
        k, f = s["kind"], f_of(s["pitch"])
        if s is not layout[0]:
            bleed = max(bleed, rms_db(cut(y, s["start"] - 0.02, 0.018)) - rms_db(cut(y, s["start"], s["hold"])))
        if k in ("pitch", "velocity", "repeat"):
            x = cut(y, s["start"] + 0.2, s["hold"] - 0.2)
            t = tone_of(x, f)
            t["side_db"] = round(rms_db(cut(side, s["start"] + 0.2, s["hold"] - 0.2)) - t["level_db"], 2) if t["level_db"] > -90 else None
            t.update({q: s[q] for q in ("pitch", "velocity", "index") if q in s})
            m.setdefault(k, []).append(t)
            if k == "repeat":
                m.setdefault("_waves", []).append(x)
        elif k == "length":
            m.setdefault(k, []).append({"seconds": s["hold"], **note_shape(y, s, f)})
        elif k == "hold":
            x = cut(y, s["start"] + 0.5, s["hold"] - 0.5)
            t = tone_of(x, f)
            m["hold"] = {**t, "bands": bands(x),
                         "drift": drift(x, f * 2 ** (t["cents"] / 1200)) if t["cents"] is not None else None}
        elif k == "legato":
            m.setdefault(k, []).append(legato(y, s, f, f_of(s["to"])))
        elif k == "poly":
            x = cut(y, s["start"] + 0.2, s["hold"] - 0.2)
            lv = rms_db(x)
            one = lv if s["notes"] == 1 else one
            m.setdefault(k, []).append({"notes": s["notes"], "level_db": round(lv, 2), "sounding": sounding(x, s["notes"], f),
                                        "against_one_db": round(lv - one, 2) if one is not None and one > -90 else None})
    waves = m.pop("_waves", [])
    if waves:
        sd = lambda v: round(float(np.std(v, ddof=1)), 3) if len(v) > 1 else None
        r = m["repeat"]
        have = [t for t in r if t["cents"] is not None]
        hs = {}
        for h in range(1, HARMONICS + 1):
            v = [t["harmonics"][h] for t in have if h in t["harmonics"]]
            if len(v) == len(r) and np.mean(v) > THRESHOLDS["h1_h8_db"]["floor"]:
                hs[h] = sd(v)
        m["spread"] = {"level_db": sd([t["level_db"] for t in r]), "cents": sd([t["cents"] for t in have]) if have else None,
                       "harmonics_db": hs,
                       "null_db": round(float(np.mean([null_depth(a, b) for a, b in zip(waves, waves[1:])])), 1)}
    m["bleed_db"] = round(bleed, 1)
    return m


def flat(m):
    """Metric -> (threshold key, value) for one render."""
    out = {}

    def tone(name, t):
        out[f"cents {name}"] = ("cents", t["cents"])
        out[f"level {name}"] = ("level_db", t["level_db"])
        out[f"rest {name}"] = ("rest_db", t["rest_db"])
        out[f"centroid {name}"] = ("centroid", t["centroid"])
        for h, v in t["harmonics"].items():
            out[f"h{h} {name}"] = ("h1_h8_db" if int(h) <= 8 else "h9_h16_db", v)
        if "side_db" in t:
            out[f"side {name}"] = ("side_db", t["side_db"])
    for t in m.get("pitch", []):
        tone(f"note {t['pitch']}", t)
    for t in m.get("velocity", []):
        out[f"level velocity {t['velocity']}"] = ("level_db", t["level_db"])
        out[f"centroid velocity {t['velocity']}"] = ("centroid", t["centroid"])
    for q in m.get("length", []):
        k = f"{q['seconds'] * 1000:g} ms note"
        out[f"attack {k}"] = ("attack_ms", q["attack_ms"])
        for ms, v in q["env"]:
            out[f"env {ms} ms {k}"] = ("env_db", v)
        for d in (20, 40):
            out[f"release -{d} dB {k}"] = ("release_ms", q[f"release{d}_ms"])
    if "spread" in m:
        out["spread level"] = ("spread_db", m["spread"]["level_db"])
        out["spread cents"] = ("spread_cents", m["spread"]["cents"])
        for h, v in m["spread"]["harmonics_db"].items():
            out[f"spread h{h}"] = ("spread_db", v)
    if "hold" in m:
        tone("hold", m["hold"])
        d = m["hold"]["drift"]
        out["drift cents"] = ("drift_cents", d and d["cents_sd"])
        out["drift level"] = ("drift_db", d and d["db_sd"])
    for q in m.get("legato", []):
        out[f"glide {q['mode']}"] = ("glide_ms", q["glide_ms"])
        out[f"dip {q['mode']}"] = ("dip_db", q["dip_db"])
    for q in m.get("poly", []):
        out[f"voices of {q['notes']}"] = ("voices", q["sounding"])
        if q["notes"] > 1:
            out[f"chord of {q['notes']}"] = ("poly_db", q["against_one_db"])
    for f, v in m.get("response", {}).get("bands", []):
        out[f"response {f:g} Hz"] = ("response_db", v)
    if "response" in m:
        for name, key in (("cutoff_hz", "cutoff"), ("slope_db", "slope_db"), ("peak_db", "peak_db")):
            out[name.rsplit("_", 1)[0]] = (key, m["response"][name])
    return out


def response(hold, ref):
    """Response of a module: 1/6-octave levels of a setting against its
    reference, only where the reference sounds (at most 60 dB below its
    loudest band). The numbers read it as a low pass (the bands count for
    any shape): passband = median of the lowest octave; cutoff: from there
    on it stays 3 dB below the passband; slope: fit from 15 to 50 dB below;
    peak: highest band against the passband."""
    top = max((v for v in ref if v is not None), default=None)
    b = [(f, h - r) for f, h, r in zip(SIXTHS, hold, ref) if h is not None and r is not None and r > top - 60]
    out = {"bands": [[round(f, 1), round(v, 2)] for f, v in b], "cutoff_hz": None, "slope_db": None, "peak_db": None, "peak_hz": None}
    if len(b) < 6:
        return out
    base = float(np.median([v for _, v in b[:6]]))
    f_peak, v_peak = max(b, key=lambda q: q[1])
    out["peak_db"], out["peak_hz"] = round(v_peak - base, 2), round(f_peak, 1)
    above = [i for i, (_, v) in enumerate(b) if v >= base - 3]
    i = above[-1]
    if i < len(b) - 1:
        (f1, v1), (f2, v2) = b[i], b[i + 1]
        out["cutoff_hz"] = round(f1 * (f2 / f1) ** ((v1 - (base - 3)) / max(v1 - v2, 1e-9)), 1)
        fall = [(math.log2(f), v) for f, v in b[i + 1:] if base - 50 <= v <= base - 15]
        if len(fall) >= 4:
            out["slope_db"] = round(float(np.polyfit(*zip(*fall), 1)[0]), 2)
    return out


def summarise(runs):
    """[metrics of each render] -> metric: {key, mean, sd, n}; mean None if
    fewer than half of the renders have the value."""
    fl = [flat(m) for m in runs]
    out = {}
    for k in dict.fromkeys(k for f in fl for k in f):
        key = next(f[k][0] for f in fl if k in f)
        v = [f[k][1] for f in fl if k in f and f[k][1] is not None]
        ok = len(v) * 2 >= len(fl) and v
        out[k] = {"key": key, "mean": round(float(np.mean(v)), 4) if ok else None,
                  "sd": round(float(np.std(v, ddof=1)), 4) if ok and len(v) > 1 else 0.0, "n": len(v)}
    return out


# ---------- unidaw ----------

def tree_cpu(pid):
    """CPU seconds (user + system) of a process and everything below it, per
    process: {(pid, start time): seconds}."""
    kids, used = {}, {}
    for p in os.listdir("/proc"):
        if not p.isdigit():
            continue
        try:
            with open(f"/proc/{p}/stat") as f:
                s = f.read().rsplit(")", 1)[1].split()
        except OSError:
            continue
        kids.setdefault(int(s[1]), []).append(int(p))
        used[int(p)] = (int(p), int(s[19])), (int(s[11]) + int(s[12])) / os.sysconf("SC_CLK_TCK")
    tree, todo = {}, [pid]
    while todo:
        p = todo.pop()
        if p in used:
            key, sec = used[p]
            tree[key] = sec
        todo += kids.get(p, [])
    return tree


def cpu_since(before, pid):
    """CPU seconds of the tree since `before` (a tree_cpu). A process that
    ended in between (a plugin scan) does not count: its time is gone from
    /proc, and the difference of two sums would be too small or negative."""
    return sum(sec - before.get(key, 0.0) for key, sec in tree_cpu(pid).items())


def ok(r, what):
    if not r.get("ok"):
        raise RuntimeError(f"{what}: {r.get('error')}")
    return r


class Instrument:
    """A fresh project with one MIDI track and a fresh instance; play()
    renders notes through it."""

    def __init__(self, api, workdir, name, fmt, scan=None):
        self.api = api
        self.dir = tempfile.mkdtemp(prefix="measure-", dir=workdir)
        api("treeClose")
        ok(api("treeSeed", dir=self.dir, label="measure"), "treeSeed")
        api("treeSettings", autoBranch=False)
        r = api("createTrack", type="midi", instrument=name, **({"format": fmt} if fmt else {}))
        if not r.get("ok"):
            raise RuntimeError(f"createTrack {name}: {r.get('error')}{me.scan_note(scan or {}, name)}")
        self.pid, self.track = r["id"], r["index"]
        self.clip = False

    def texts(self):
        """name -> displayed text of every parameter and setting (choices of
        a built-in synth such as its waves are settings)."""
        r = self.api("listParameters", plugin=self.pid, limit=2000)
        return {**{p["name"]: p.get("text", "") for p in r.get("parameters", [])},
                **{s["name"]: str(s["value"]) for s in r.get("settings", [])}}

    def set(self, values):
        for n in sorted(values):
            me.set_value(self.api, self.pid, n, values[n])

    def load(self, notes, length):
        ok(self.api("updateSection", name="Section 1", length=length), "updateSection")
        ok(self.api("addMidiClip", track=self.track, section="Section 1", start=0, length=length, notes=notes, name="Notes"),
           "addMidiClip")

    def render(self):
        path = os.path.join(self.dir, "render.wav")
        ok(self.api("render", file=path, section="Section 1", tail=0.5, bitDepth=32, force=True), "render")
        x, rate = me.read_wav(path)
        if rate != RATE:
            raise RuntimeError(f"render rate {rate}")
        return x

    def close(self):
        self.api("treeClose")
        shutil.rmtree(self.dir, ignore_errors=True)


def measure_cpu(api, make, root_pid, voices, quick):
    """Load per voice: the slope of the CPU time over the voices of a held
    chord. make() gives an Instrument with the setting. The rounds go
    through all chords in turn, so a busy moment does not hit one chord
    only; the smallest time of each counts. A plugin scan that is still
    running does count: wait for it first (me.wait_for_scan)."""
    hold = CPU_HOLD_QUICK if quick else CPU_HOLD
    chords = [n for n in CPU_VOICES if n <= voices]
    best = {}
    for n in chords:
        t = make()
        t.load([{"pitch": C3 + i, "start": 0.0, "length": hold, "velocity": VEL} for i in range(n)], hold)
        t.render()                    # warm: caches, lazy tables
        for _ in range(CPU_ROUNDS):
            a = tree_cpu(root_pid)
            t.render()
            best[n] = min(best.get(n, math.inf), cpu_since(a, root_pid))
        t.close()
    pct = {n: round(100 * v / hold, 2) for n, v in best.items()}
    out = {"seconds": hold, "chords_pct": pct, "per_voice_pct": None, "fixed_pct": None,
           "load1": round(os.getloadavg()[0], 1), "cores": os.cpu_count()}
    if len(pct) > 1:
        slope, icpt = np.polyfit(list(pct), list(pct.values()), 1)
        out["per_voice_pct"], out["fixed_pct"] = round(float(slope), 2), round(float(icpt), 2)
    return out


def groups_by_setting(plan):
    """setting id -> its group ({} for base)."""
    out = {"base": {}}
    for g in plan.get("groups", []):
        for sid, _ in me.settings_of({"groups": [g]})[1:]:
            out[sid] = g
    return out


def check_plan(plan, known):
    groups = groups_by_setting(plan)
    touched = set(plan.get("base", {}))
    for g in plan.get("groups", []):
        touched |= set(g["grid"]) if "grid" in g else {g["param"]}
    missing = sorted(n for n in touched if n not in known)
    if missing:
        raise RuntimeError(f"unknown parameters: {missing}; known: {sorted(known)[:60]}")
    for sid, g in groups.items():
        build_notes(True, g.get("segments") or plan.get("segments"))
        ref = g.get("reference")
        if ref is None:
            continue
        if ref not in groups:
            raise RuntimeError(f"group {g['id']}: reference {ref!r} is no setting; settings: {list(groups)[:20]}")
        for q in (sid, ref):
            if "hold" not in (groups[q].get("segments") or plan.get("segments") or SEGMENTS):
                raise RuntimeError(f"{q}: a response needs the segment hold")
    return touched, groups


def measure(api, name, fmt, plan, out, quick=False, repeats=3, cpu=True, root_pid=None, log=print):
    """root_pid: process of unidaw, for the CPU time (None: no CPU)."""
    os.makedirs(os.path.join(out, "audio"), exist_ok=True)
    workdir = tempfile.mkdtemp(prefix="measure-instrument-")
    scan = me.wait_for_scan(api, log)
    first = Instrument(api, workdir, name, fmt, scan)
    known = first.texts()
    if plan is None:
        plan = me.auto_plan(api, first.pid, name, fmt)
    first.close()
    touched, groups = check_plan(plan, known)
    transpose = plan.get("transpose", 0)
    result = {"tool": "measure_instrument", "version": VERSION, "created": datetime.datetime.now().isoformat(timespec="seconds"),
              "plugin": {"name": name, "format": fmt}, "rate": RATE, "quick": quick, "repeats": repeats,
              "plan": plan, "thresholds": THRESHOLDS, "settings": []}
    todo = me.settings_of(plan)
    raw = {}
    for i, (sid, over) in enumerate(todo):
        g = groups[sid]
        vals = dict(plan.get("base", {}), **over)

        def make():
            t = Instrument(api, workdir, name, fmt)
            t.set(vals)
            return t
        runs = []
        for r in range(repeats):
            notes, layout, length = build_notes(quick, g.get("segments") or plan.get("segments"),
                                                plan.get("gap", GAP), plan.get("holdPitch", HOLD_PITCH), lead_in=r)
            inst = make()
            if r == 0:
                now = inst.texts()
                texts = {n: now.get(n, "") for n in sorted(touched)}
            inst.load(notes, length)
            x = inst.render()
            inst.close()
            runs.append(analyse(x, layout, transpose))
            if r == 0:
                me.write_wav(os.path.join(out, "audio", re.sub(r"[^A-Za-z0-9=,.+-]+", "_", sid) + ".wav"), x)
        raw[sid] = runs
        entry = {"id": sid, "params": over, "texts": texts, "metrics": {}, "detail": runs[0]}
        if cpu and root_pid and (sid == "base" or g.get("cpu")):
            heard = max((q["sounding"] for q in runs[0].get("poly", [])), default=4)
            entry["cpu"] = measure_cpu(api, make, root_pid, max(heard, 1), quick)
        result["settings"].append(entry)
        d = runs[0]
        bits = []
        if "spread" in d:
            bits.append(f"null between equal notes {d['spread']['null_db']} dB")
        if "cpu" in entry:
            bits.append(f"CPU per voice {entry['cpu']['per_voice_pct']} %")
        if d["bleed_db"] > -40:
            bits.append(f"notes run into each other ({d['bleed_db']} dB): raise \"gap\"")
        log(f"[{i + 1}/{len(todo)}] {sid}" + (": " + ", ".join(bits) if bits else ""))
    for s in result["settings"]:
        ref = groups[s["id"]].get("reference")
        if ref:
            # render by render: with the same notes before it an instrument
            # with repeatable random numbers plays the same noise in both,
            # and it drops out of the difference
            for m, q in zip(raw[s["id"]], raw[ref]):
                m["response"] = response(m["hold"]["bands"], q["hold"]["bands"])
            s["reference"] = ref
        s["metrics"] = summarise(raw[s["id"]])
    shutil.rmtree(workdir, ignore_errors=True)
    with open(os.path.join(out, "measurement.json"), "w") as f:
        json.dump(result, f, indent=1)
    with open(os.path.join(out, "report.md"), "w") as f:
        f.write(report(result, out))
    return result


# ---------- compare ----------

def judge(a, b, t):
    """a, b: {mean, sd, n} of one metric; True/False, None if neither has a
    value. A value on one side only (pitched against noise, a glide against
    none) is a fail."""
    if a["mean"] is None and b["mean"] is None:
        return None
    if a["mean"] is None or b["mean"] is None:
        return False
    va, vb = a["mean"], b["mean"]
    floor = t.get("floor")
    if floor is not None:
        va, vb = max(va, floor), max(vb, floor)
    if t["kind"] == "ratio":
        return max(va, vb) <= t["limit"] * min(va, vb)
    limit = max(t["limit"] * abs(va), t.get("min", 0)) if t["kind"] == "rel" else t["limit"]
    sb = min(b["sd"], max(2 * a["sd"], limit / SE_K))
    se = math.sqrt(a["sd"] ** 2 / max(a["n"], 1) + sb ** 2 / max(b["n"], 1))
    return abs(vb - va) <= limit + SE_K * se + 1e-9


def compare(a, b, th=None):
    th = th or THRESHOLDS
    none = {"mean": None, "sd": 0.0, "n": 0}
    sb = {s["id"]: s for s in b["settings"]}
    rows = []
    for s in a["settings"]:
        if s["id"] not in sb:
            continue
        ma, mb = s["metrics"], sb[s["id"]]["metrics"]
        for k in dict.fromkeys([*ma, *mb]):
            qa, qb = ma.get(k, none), mb.get(k, none)
            # harmonics and response bands exist only where the sound
            # reaches: missing on one side and inaudible on the other passes
            t = th[(ma.get(k) or mb[k])["key"]]
            here = qa if qb["mean"] is None else qb
            if None in (qa["mean"], qb["mean"]) and here["mean"] is not None and here["mean"] < t.get("floor", -math.inf):
                continue
            good = judge(qa, qb, t)
            if good is not None:
                rows.append({"setting": s["id"], "metric": k, "key": (ma.get(k) or mb[k])["key"], "a": qa["mean"], "b": qb["mean"],
                             "sd_a": qa["sd"], "sd_b": qb["sd"],
                             "diff": None if None in (qa["mean"], qb["mean"]) else round(qb["mean"] - qa["mean"], 3), "ok": good})
    return rows


def compare_report(a, b, rows):
    text = me.compare_report(a, b, rows)
    sb = {s["id"]: s for s in b["settings"]}
    cpu = [(s["id"], s["cpu"], sb[s["id"]]["cpu"]) for s in a["settings"] if "cpu" in s and "cpu" in sb.get(s["id"], {})]
    if cpu:
        text += "\n## CPU per voice (% of one core, no check)\n\n| setting | A | B | load A / B |\n|---|---|---|---|\n"
        text += "".join(f"| {i} | {x['per_voice_pct']} | {y['per_voice_pct']} | {x['load1']} / {y['load1']} |\n" for i, x, y in cpu)
    return text


# ---------- report ----------

def report(result, out):
    p = result["plugin"]
    lines = [f"# Measurement: {p['name']} ({p.get('format') or 'auto'})", "",
             f"- Tool: tools/measure_instrument.py, version {result['version']}, {result['created']}",
             f"- Settings: {len(result['settings'])}, each rendered {result['repeats']} times; values are means, ± the standard deviation over the renders.",
             "- Harmonics in dB against the level of the note; null: what is left between two equal notes after the best shift and gain.", ""]
    cell = lambda s, k, d=1: "" if s["metrics"].get(k, {}).get("mean") is None else \
        f"{s['metrics'][k]['mean']:.{d}f} ± {s['metrics'][k]['sd']:.{d}f}"
    lines += ["## Summary per setting", "",
              "| setting | values | cents C4 | level C4 | rest C4 | attack 1 s note | release -40 dB | spread cents / dB | null dB | drift cents | glide ms | voices of 12 | cutoff Hz | slope | peak dB | CPU per voice % |",
              "|" + "---|" * 16]
    for s in result["settings"]:
        vals = ", ".join(f"{k}={v}" for k, v in s["texts"].items() if k in s["params"]) or "base"
        sp = s["detail"].get("spread", {})
        lines.append(f"| {s['id']} | {vals} | {cell(s, 'cents note 60')} | {cell(s, 'level note 60')} | {cell(s, 'rest note 60')} | "
                     f"{cell(s, 'attack 1000 ms note')} | {cell(s, 'release -40 dB 1000 ms note')} | "
                     f"{cell(s, 'spread cents', 2)} / {cell(s, 'spread level', 2)} | {sp.get('null_db', '')} | {cell(s, 'drift cents', 2)} | "
                     f"{cell(s, 'glide overlap')} | {cell(s, 'voices of 12', 0)} | {cell(s, 'cutoff')} | {cell(s, 'slope')} | {cell(s, 'peak')} | "
                     f"{s.get('cpu', {}).get('per_voice_pct', '')} |")
    lines.append("")
    cpus = [s for s in result["settings"] if "cpu" in s]
    if cpus:
        lines += ["## CPU", "", "Percent of one core at real time (unidaw with its plugin processes), smallest of "
                  f"{CPU_ROUNDS} renders; fixed: what is left at zero voices.", "",
                  "| setting | per chord | per voice | fixed | load average |", "|---|---|---|---|---|"]
        lines += [f"| {s['id']} | " + ", ".join(f"{n}: {v}" for n, v in s["cpu"]["chords_pct"].items())
                  + f" | {s['cpu']['per_voice_pct']} | {s['cpu']['fixed_pct']} | {s['cpu']['load1']} on {s['cpu']['cores']} cores |" for s in cpus] + [""]
    charts = os.path.join(out, "charts")
    os.makedirs(charts, exist_ok=True)
    for gid, ss in me.groups_of(result).items():
        det = lambda s, k: s["detail"].get(k) or []
        name = lambda s: s["id"].split(":", 1)[-1]
        c3 = lambda s: next((t for t in det(s, "pitch") if t["pitch"] == 36), None)
        long = lambda s: max(det(s, "length"), key=lambda q: q["seconds"], default={"trace": []})
        made = []
        for fn, title, series, xl, yl, logx in (
            ("harmonics", "Harmonics of C2", [(name(s), sorted((int(h), v) for h, v in (c3(s) or {"harmonics": {}})["harmonics"].items())) for s in ss], "harmonic", "dB", False),
            ("velocity", "Level against velocity", [(name(s), [(t["velocity"], t["level_db"]) for t in det(s, "velocity") if t["level_db"] > -90]) for s in ss], "velocity", "dBFS", False),
            ("envelope", "Longest note of the length segment", [(name(s), long(s)["trace"]) for s in ss], "ms", "dB", False),
            ("glide", "Pitch at the overlapping change", [(name(s), next((q["trace"] for q in det(s, "legato") if q["mode"] == "overlap"), [])) for s in ss], "ms", "cents", False),
            ("drift", "Pitch within the long note", [(name(s), ((s["detail"].get("hold") or {}).get("drift") or {"trace": []})["trace"]) for s in ss], "s", "cents", False),
            ("response", "Response against the reference", [(name(s), [(float(k.split()[1]), v["mean"]) for k, v in s["metrics"].items() if k.startswith("response ")]) for s in ss], "Hz", "dB", True)):
            svg = me.svg_chart(title, series, xl, yl, logx)
            if svg:
                f = re.sub(r"[^A-Za-z0-9-]+", "_", gid) + f"-{fn}.svg"
                with open(os.path.join(charts, f), "w") as fh:
                    fh.write(svg)
                made.append(f"![{title}](charts/{f})")
        if made:
            lines += [f"## Group {gid}", ""] + made + [""]
    lines += ["## Proposed thresholds (compare)", "", "| key | limit | kind | floor | what |", "|---|---|---|---|---|"]
    lines += [f"| {k} | {t['limit']} | {t['kind']} | {t.get('floor', '')} | {t['why']} |" for k, t in THRESHOLDS.items()]
    return "\n".join(lines) + "\n"


# ---------- main ----------

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for c in ("plan", "measure"):
        p = sub.add_parser(c)
        p.add_argument("--plugin", required=True)
        p.add_argument("--format")
        p.add_argument("--port", type=int, help="a running unidaw (without CPU time: its process is not known)")
        if c == "measure":
            p.add_argument("--plan")
            p.add_argument("--out", required=True)
            p.add_argument("--quick", action="store_true", help="fewer and shorter notes")
            p.add_argument("--repeats", type=int, default=3, help="renders per setting (default 3)")
            p.add_argument("--no-cpu", action="store_true")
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
            with open(args.report, "w") as f:
                f.write(text)
        print(text)
        sys.exit(0 if rows and all(r["ok"] for r in rows) else 1)
    if args.cmd == "report":
        out = os.path.dirname(os.path.abspath(args.measurement))
        with open(args.measurement) as f:
            r = json.load(f)
        with open(os.path.join(out, "report.md"), "w") as f:
            f.write(report(r, out))
        return
    if args.cmd == "measure" and args.repeats < 1:
        ap.error("--repeats: at least 1")

    workdir = tempfile.mkdtemp(prefix="measure-instrument-")
    api, proc = me.connect(args, workdir)
    try:
        if args.cmd == "plan":
            scan = me.wait_for_scan(api, lambda s: print(s, file=sys.stderr, flush=True))
            t = Instrument(api, workdir, args.plugin, args.format, scan)
            print(json.dumps(me.auto_plan(api, t.pid, args.plugin, args.format), indent=1))
            t.close()
        else:
            plan = json.load(open(args.plan)) if args.plan else None
            out = os.path.abspath(args.out)
            measure(api, args.plugin, args.format, plan, out, args.quick, args.repeats, not args.no_cpu,
                    proc.pid if proc else None, log=lambda s: print(s, flush=True))
            print(f"report: {os.path.join(out, 'report.md')}")
    except (RuntimeError, ValueError) as e:
        raise SystemExit(str(e))
    finally:
        if proc:
            try:
                api("quit")
            except Exception:
                pass
            proc.wait(timeout=30)
        shutil.rmtree(workdir, ignore_errors=True)


if __name__ == "__main__":
    main()
