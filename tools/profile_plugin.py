#!/usr/bin/env python3
"""Measure the profile of a plugin: what each parameter audibly does.

    tools/profile_plugin.py "Surge XT" --format VST3 [--port 7461] [--query cutoff] [--max 400]
    tools/profile_plugin.py --core            # the whole core set (dawd/plugin-profiles/coreset.json)

Starts its own dawd instance (--interface-sim --no-audio, under bwrap without
/dev/snd: touches neither the Fireface nor /dev/snd/seq; own config folder) or
uses --port of a running one. Per plugin:

- Test signal: instruments play the test phrase (version 3, 2026-10-27):
  legato line with overlap (glide with mono/portamento), long note
  (filter envelope, vibrato, LFO, beating), staccato in two
  velocity steps, chord with bass; effects get noise, clicks,
  noise bursts with level jumps and a sine sweep (then silence,
  so that reverb/delay tails can be measured).
- Effects: additionally from the bursts burstOnset (onset against the rest of
  the loud part), burstEarly/burstLate (quiet part right after the drop
  or shortly before the next burst, against the loud one) — attack/release of
  compressor and limiter, hold/hysteresis of a gate.
- Instruments: additionally describeTimbre {voice} (the same measurement as
  matchSound/tuneSound): sustain, sweep (filter movement in the note), vibrato,
  beating (level fluctuation in the note), correlation; from the render: velocity
  (level of the loud against the quiet staccato notes), glide (share of the
  legato transitions with portamento) and glide time (glideMs) and detune (width of the partials in the
  long note, cents) — 2026-10-27.
- Per parameter five values (0, .25, .5, .75, 1), each rendered and measured
  with dawd (analyze {file}: LUFS, spectrum, stereo); envelope (attack,
  decay) from the render. Afterwards back to the starting value.
- Parameters of the same kind (digits, scene A/B) are measured once, the
  others refer to it (sameAs). Parameters that share a name ("Model (2)",
  "Model (3)") are measured one by one.
- Parameters without measurable effect are measured again after matching
  switches (On/Enable/Active, for 4OSC the settings) are switched on:
  needs = what must be on for it. Built-in effects bring their own list of
  such settings (CONTEXTS: Speed needs Rate = Free). Likewise amount controls in neutral position
  (turn up) and thresholds on the wrong side of the test signal (above
  0.2 set low: ratio, attack, release of a compressor do not act
  otherwise; below set high: a gate never closes otherwise).

Result: dawd/plugin-profiles/<format>-<uid>.json — pluginInfo shows it
under "measured" and per parameter as "does"/"needs". measured.version =
VERSION for instruments (2: new phrase and switch detection, 3: rest before
the staccato), EFFECT_VERSION for effects (4: bursts); --skip-current skips
profiles with their current version. A
run writes <slug>.partial.json every 10 parameters and continues there.
"""
import argparse
import datetime
import json
import math
import os
import random
import re
import secrets
import signal
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import urllib.request
import wave

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
UNIDAW_BIN = os.path.join(ROOT, "dawd", "build", "unidaw_artefacts", "Release", "unidaw")
PROFILES = os.path.join(ROOT, "dawd", "plugin-profiles")
# Where the results go (trial runs: UNIDAW_PROFILE_OUT=<folder>, otherwise
# the profiles of the repo the tool runs from)
OUT = os.environ.get("UNIDAW_PROFILE_OUT") or PROFILES
POINTS = [0.0, 0.25, 0.5, 0.75, 1.0]

# Thresholds: from here on a change counts as audible (unit per measure)
THRESH = {"lufs": 1.0, "brightness": 0.25, "low": 2.0, "high": 2.0, "width": 3.0,
          "tail": 0.15, "attack": 25.0, "pitch": 0.5,
          # Version 2 (instruments, from describeTimbre; thresholds chosen):
          "sustain": 3.0, "sweep": 0.15, "glide": 0.5, "vibrato": 15.0, "beating": 2.0,
          "correlation": 0.2, "velocity": 2.0,
          # glide: two of the four legato transitions; detune: renders of the same
          # preset scatter ~1 ct (2026-10-27)
          "detune": 5.0,
          # glideMs: glide time over the whole note step (legato_glide);
          # the share alone falls again once the glide outlasts the note (4OSC
          # Legato 500 ms: share 1 → 0.5 while the time keeps rising)
          "glideMs": 20.0,
          # effects, bursts (decision 2026-10-27; like lufs 1 dB)
          "burstOnset": 1.0, "burstEarly": 1.0, "burstLate": 1.0}
VERSION = 3
# Effect profiles: 4 = test signal with bursts (2026-10-27). Older
# effect profiles carry no version or version 3
EFFECT_VERSION = 4
FLOOR = -40.0   # band/width shares below this count as "nothing" (otherwise almost empty energy makes noise in dB)
UNITS = {"lufs": "LU", "brightness": "oct", "low": "dB", "high": "dB", "width": "dB",
         "tail": "s", "attack": "ms", "pitch": "st",
         "sustain": "dB", "sweep": "oct", "glide": "share", "vibrato": "ct", "beating": "dB",
         "correlation": "", "velocity": "dB", "detune": "ct", "glideMs": "ms",
         "burstOnset": "dB", "burstEarly": "dB", "burstLate": "dB"}

# Test phrase of the instruments, version 3 (120 BPM, beat = 0.5 s).
# 2026-10-18 P2: the old phrase (chord, short and long note) hardly excited
# portamento, unison, LFOs and filter envelopes.
#   0–2   legato line C4 E4 G4 E4, 0.55 beat each (25 ms overlap)
#   2–4   long note A3 (1 s), then 0.25 s rest
#   4.5–5.5 staccato C5, velocity 50 50 120 120
#   5.5–7.5 chord C3 E3 G3 with bass C2
# Version 3 (decision 2026-10-27): in version 2 A3 (1.25 s) ended
# exactly at the first staccato, and loud followed quiet — the tails lay in
# the quiet windows, velocity measured 4OSC at 12.6 instead of 22.6 dB
PHRASE = ([{"pitch": p, "beat": i * 0.5, "beats": 0.55, "velocity": 100} for i, p in enumerate((60, 64, 67, 64))]
          + [{"pitch": 57, "beat": 2.0, "beats": 2.0, "velocity": 100}]
          + [{"pitch": 72, "beat": 4.5 + i * 0.25, "beats": 0.15, "velocity": v} for i, v in enumerate((50, 50, 120, 120))]
          + [{"pitch": p, "beat": 5.5, "beats": 2.0, "velocity": 90} for p in (36, 48, 52, 55)])
PHRASE_STIM = (0.0, 3.75)
# Attack only on the first note (until the onset of the second, 0.25 s): after that
# the overlapping legato notes add up — with a long release the peak
# rose until the fourth note, "attack" then measured 500 ms (amp release)
PHRASE_ATTACK = 0.25
PHRASE_SIGNAL = ("MIDI v3: legato line C4 E4 G4 E4 (overlapping), long A3 1 s, rest 0.25 s, staccato C5 velocity 50 50 120 120, "
                 "chord C2+C3 E3 G3 1 s (120 BPM)")
# A drum kit does not play a melody: a knob is measured on hits of its own drum
# (the first word(s) of its name), the knobs of the whole kit on a short beat
KITS = {"Clatter": {"Kick": 36, "Snare": 38, "Clap": 39, "Rim": 37, "Closed Hat": 42, "Open Hat": 46, "Tom": 45, "Cymbal": 49, "Bell": 56}}
KIT_BEAT = [(36, 0.0, 120), (42, 1.0, 100), (38, 2.0, 120), (36, 3.0, 60), (42, 4.0, 50)]   # key, beat, velocity
KIT_SIGNAL = "MIDI: two hits of the drum, velocity 120 and 60, 1 s apart; knobs of the whole kit on kick, hat, snare (120 BPM)"
STACCATO = [(2.25 + i * 0.125, v) for i, v in enumerate((50, 50, 120, 120))]   # seconds, velocity
SKIP = re.compile(r"^(dry level|wet level|bypass|m\d+:|midi cc|program|pitch ?bend|mod ?wheel|aftertouch)"
                  # display only (LSP: overlays, graphs, level visibility; x42: peak hold)
                  r"|^(show |pause graph|clear graph|reset peak|graph zoom|fft reactivity|filter select|inspect"
                  r"|automatically inspect|quantize note|hue \d)|visibility (left|right)$|graph enable (left|right)$"
                  # Surge XT Effects: meaning depends on FX Type — sweep says nothing
                  r"|^fx parameter \d+$", re.I)
SWITCH = re.compile(r"\b(on|enable|enabled|active|power)\b", re.I)


def switch_name(name):
    """Switch name also with "_" (Helm: filter_on, reverb_on)."""
    return bool(SWITCH.search(name.replace("_", " ")))


# Preset folders of the plugins as in dawd/source/Presets.cpp (presetsFor). Catalogs
# store paths relative to them: no user name in the repo, and the catalog fits
# on every machine (dawd looks for the file when loading: matchesCatalogPath).
PRESET_ROOTS = [os.path.expanduser(p) for p in (
    "~/.local/share/surge-xt", "/usr/share/surge-xt", "/usr/local/share/surge-xt", "~/Documents/Surge XT",
    "~/.local/share/DigitalSuburban/Dexed", "~/Documents/DigitalSuburban/Dexed",
    "~/.u-he", "~/.vst3/presets", "/usr/share/vst3/presets", "/usr/local/share/vst3/presets",
    "~/sfz", "~/.local/share/sfz", "~/Documents/SFZ")]


def catalog_path(path):
    """Preset file for the catalog: relative to the preset folder of the plugin
    (patches_factory/..., Cartridges/..., <folder>/x.sfz). Outside the
    known folders: parent folder + file name."""
    for root in PRESET_ROOTS:
        if path.startswith(root + os.sep):
            return os.path.relpath(path, root)
    if not os.path.isabs(path):
        return path
    return os.path.join(os.path.basename(os.path.dirname(path)), os.path.basename(path))


class Dawd:
    def __init__(self, port):
        self.base = f"http://127.0.0.1:{port}"
        self.port = port

    def token(self):
        """Token of the localhost API: UNIDAW_TOKEN (own instance, start_dawd),
        otherwise the file of a running dawd with default config."""
        if os.environ.get("UNIDAW_TOKEN"):
            return os.environ["UNIDAW_TOKEN"]
        try:
            with open(os.path.expanduser(f"~/.config/unidaw/api-token-{self.port}")) as f:
                return f.read().strip()
        except OSError:
            return ""

    def __call__(self, op, **kw):
        req = urllib.request.Request(self.base + "/command", data=json.dumps({"op": op, **kw}).encode(),
                                     headers={"Content-Type": "application/json",
                                              "Authorization": "Bearer " + self.token()})
        with urllib.request.urlopen(req, timeout=900) as r:
            return json.load(r)


def free_port(start):
    """First free port from start: two runs must not share a dawd
    (otherwise both turn the same parameters). Measuring tools start at
    7700 — 74xx belongs to the suites (UNIDAW_TEST_PORT 7411/7451 and +1/+20)."""
    for port in range(start, start + 40):
        with socket.socket() as s:
            try:
                s.bind(("127.0.0.1", port))
                return port
            except OSError:
                continue
    raise RuntimeError(f"no free port from {start}")


def start_dawd(port, workdir):
    # own instance: set the token (it inherits it, Dawd.token reads it)
    os.environ.setdefault("UNIDAW_TOKEN", secrets.token_hex(32))
    cfg = os.path.join(workdir, "config")
    os.makedirs(cfg, exist_ok=True)
    cmd = [UNIDAW_BIN, "--port", str(port), "--config", cfg, "--interface-sim", "--no-audio",
           "--log", os.path.join(workdir, "events.jsonl")]
    # --no-audio opens no device, but the engine still enumerates MIDI
    # (/dev/snd/seq) and cards at startup — an open seq blocks
    # reloading the Fireface driver. bwrap hides /dev/snd completely.
    if shutil.which("bwrap"):
        cmd = ["bwrap", "--dev-bind", "/", "/", "--tmpfs", "/dev/snd", "--die-with-parent"] + cmd
    proc = subprocess.Popen(cmd,
                            cwd=workdir, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    for _ in range(100):
        try:
            urllib.request.urlopen(f"http://127.0.0.1:{port}/health", timeout=1)
            return proc
        except Exception:
            time.sleep(0.2)
    proc.kill()
    sys.exit("dawd did not come up")


# Bursts in the effect test signal (version 4, decision 2026-10-27):
# from BURST_START every BURST_CYCLE s a loud part (BURST_LOUD s, level like the
# noise at the start) and a quiet part BURST_QUIET_DB below it. Without
# level jumps limiter release and gate hold/hysteresis showed no
# effect: the limiter controls steady noise evenly, the gate stays
# open. The bursts lie before the sweep: the signal ends as in version 3
# with the sweep up to 8 kHz (Dragonfly High Cross/High Mult act on the
# tail of the highs; with the bursts at the end they lost their effect)
EFFECT_LENGTH = 5.0
BURST_START, BURST_CYCLE, BURST_LOUD, BURSTS, BURST_QUIET_DB = 1.5, 0.25, 0.1, 4, -40.0
SWEEP_START = BURST_START + BURSTS * BURST_CYCLE
EFFECT_STIM = (0.0, SWEEP_START + 1.0)
EFFECT_SIGNAL = ("audio v4: pink noise 1 s, clicks, 4 noise bursts (100 ms loud, 150 ms 40 dB quieter), "
                 "sine sweep 80 Hz–8 kHz, then silence")


def burst_samples(rate):
    """The bursts from BURST_START: own noise (seed 2), so that noise
    and clicks stay as in version 3; burst_db uses it to find the offset in the
    render."""
    rnd = random.Random(2)
    b = [0.0] * 3
    quiet = 10 ** (BURST_QUIET_DB / 20)
    out = []
    for i in range(int(BURSTS * BURST_CYCLE * rate)):
        w = rnd.uniform(-1, 1)
        b[0] = 0.997 * b[0] + 0.029591 * w
        b[1] = 0.985 * b[1] + 0.032534 * w
        b[2] = 0.950 * b[2] + 0.048056 * w
        loud = (i / rate) % BURST_CYCLE < BURST_LOUD
        out.append(0.9 * (b[0] + b[1] + b[2] + 0.2 * w) * (1.0 if loud else quiet))
    return out


def write_effect_signal(path, rate=44100):
    """0–1 s pink noise, 1–1.5 s clicks, 1.5–2.5 s bursts (BURST_*),
    2.5–3.5 s sine sweep 80 Hz–8 kHz, then silence. Noise, clicks and
    sweep are the same as in version 3, the sweep 1 s later."""
    random.seed(1)
    n = int(EFFECT_LENGTH * rate)
    out = [0.0] * n
    b = [0.0] * 3
    for i in range(int(1.0 * rate)):
        w = random.uniform(-1, 1)
        b[0] = 0.997 * b[0] + 0.029591 * w
        b[1] = 0.985 * b[1] + 0.032534 * w
        b[2] = 0.950 * b[2] + 0.048056 * w
        out[i] = 0.9 * (b[0] + b[1] + b[2] + 0.2 * w)
    for k in range(4):
        s0 = int((1.0 + k * 0.125) * rate)
        for i in range(int(0.004 * rate)):
            out[s0 + i] += 0.8 * math.exp(-i / (0.001 * rate)) * (1 if i % 2 else -1)
    s0, length = int(SWEEP_START * rate), int(1.0 * rate)
    phase = 0.0
    for i in range(length):
        f = 80 * (8000 / 80) ** (i / length)
        phase += 2 * math.pi * f / rate
        out[s0 + i] += 0.4 * math.sin(phase)
    s0 = int(BURST_START * rate)
    for i, v in enumerate(burst_samples(rate)):
        out[s0 + i] = v
    with wave.open(path, "w") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(b"".join(struct.pack("<h", int(max(-1, min(1, v)) * 32767)) for v in out))


def read_wav(path):
    try:
        import numpy as np
    except ImportError:
        np = None
    if np is not None:
        with wave.open(path) as w:
            ch, rate, n, sw = w.getnchannels(), w.getframerate(), w.getnframes(), w.getsampwidth()
            raw = w.readframes(n)
        if sw == 3:
            b = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3)
            v = (b[:, 0].astype(np.int32) | (b[:, 1].astype(np.int32) << 8) | (b[:, 2].astype(np.int32) << 16))
            v = np.where(v >= 1 << 23, v - (1 << 24), v).astype(np.float64) / 8388608.0
        elif sw == 2:
            v = np.frombuffer(raw, dtype="<i2").astype(np.float64) / 32768.0
        else:
            v = np.frombuffer(raw, dtype="<i4").astype(np.float64) / 2147483648.0
        return v.reshape(-1, ch).mean(axis=1).tolist(), rate
    with wave.open(path) as w:
        ch, rate, n = w.getnchannels(), w.getframerate(), w.getnframes()
        sw = w.getsampwidth()
        raw = w.readframes(n)
    if sw == 2:
        vals = struct.unpack("<%dh" % (len(raw) // 2), raw)
        scale = 32768.0
    elif sw == 3:
        vals = [int.from_bytes(raw[i:i + 3], "little", signed=True) for i in range(0, len(raw), 3)]
        scale = 8388608.0
    else:
        vals = struct.unpack("<%di" % (len(raw) // 4), raw)
        scale = 2147483648.0
    mono = [sum(vals[i + c] for c in range(ch)) / (ch * scale) for i in range(0, len(vals), ch)]
    return mono, rate


def envelope_stats(path, stim_start, stim_end, attack_window=1.0):
    """Attack (ms until -3 dB below the peak from the onset, within
    attack_window s) and decay (s from the end of the stimulus until 50 dB below
    the peak)."""
    x, rate = read_wav(path)
    hop = int(0.005 * rate)
    env = []
    for i in range(0, len(x) - hop, hop):
        seg = x[i:i + hop]
        env.append(math.sqrt(sum(v * v for v in seg) / hop) + 1e-12)
    db = [20 * math.log10(e) for e in env]
    if not db or max(db) < -90:
        return {"attack": None, "tail": None, "peak": -100.0}
    peak = max(db)
    i0 = int(stim_start / 0.005)
    onset = next((i for i in range(i0, len(db)) if db[i] > peak - 40), i0)
    # attack only in the first onset (attack_window from the onset, own peak) — otherwise
    # a later, louder note would count as "attack"
    n = int(round(attack_window / 0.005))
    win = db[onset:onset + n]
    local = max(win) if win else peak
    top = next((i for i in range(onset, min(len(db), onset + n)) if db[i] > local - 3), onset)
    end = int(stim_end / 0.005)
    last = end
    for i in range(end, len(db)):
        if db[i] > peak - 50:
            last = i
    return {"attack": round((top - onset) * 5.0, 1), "tail": round((last - end) * 0.005, 2), "peak": round(peak, 1)}


def burst_lag(x, rate, lo=-0.2, hi=0.25):
    """Offset of the bursts in the render (s): cross-correlation of the waveform with
    the bursts of the source (burst_samples), lo … hi. An offset by a whole
    period only fits three of the four bursts and loses. Without a clear
    peak (above 8x the median, e.g. reverb 100 % wet) or without numpy: 0."""
    try:
        import numpy as np
    except ImportError:
        return 0.0
    src = np.asarray(burst_samples(rate))
    a = int((BURST_START + lo) * rate)
    seg = np.asarray(x[max(0, a):a + len(src) + int((hi - lo) * rate)], dtype=float)
    if a < 0 or len(seg) < len(src) + int((hi - lo) * rate) or not seg.any():
        return 0.0
    n = 1 << int(math.ceil(math.log2(len(seg) + len(src))))
    corr = np.abs(np.fft.irfft(np.fft.rfft(seg, n) * np.conj(np.fft.rfft(src, n)), n)[:len(seg) - len(src) + 1])
    i = int(np.argmax(corr))
    if corr[i] <= 8 * float(np.median(corr)):
        return 0.0
    return (i + a) / rate - BURST_START


def burst_db(path):
    """Bursts of the effect test signal, per burst against the loud part
    (50–100 ms after the onset), averaged, dB: burstOnset = first 5 ms
    (attack: a slow compressor lets the onset through), burstEarly =
    5–60 ms after the drop (release: the control is still recovering; gate:
    release), burstLate = 90–150 ms after the drop (gate closed or still open
    via hold/hysteresis; reverb/delay fill the gap).
    The windows follow the offset of the bursts in the render (burstLag, ms):
    latency compensation lags one step behind in the render — after a
    latency change (LSP Limiter Lookahead, LSP EQ Equalizer mode back to
    IIR) the render was off by -93 … +10 ms, otherwise the windows measured
    nonsense (burst_lag)."""
    x, rate = read_wav(path)
    pre = [0.0]
    for v in x:
        pre.append(pre[-1] + v * v)

    def energy(a, b):
        i, j = max(0, int(a * rate)), max(0, min(len(x), int(b * rate)))
        return pre[j] - pre[i] if j > i else 0.0

    def db(a, b):
        return 10 * math.log10(energy(a, b) / max(1, int(b * rate) - int(a * rate)) + 1e-18)

    starts = [BURST_START + k * BURST_CYCLE for k in range(BURSTS)]
    lag = burst_lag(x, rate)
    out = {"burstOnset": [], "burstEarly": [], "burstLate": []}
    for c0 in starts:
        c = c0 + lag
        loud = db(c + 0.05, c + BURST_LOUD)
        out["burstOnset"].append(db(c, c + 0.005) - loud)
        out["burstEarly"].append(db(c + BURST_LOUD + 0.005, c + BURST_LOUD + 0.06) - loud)
        out["burstLate"].append(db(c + BURST_LOUD + 0.09, c + BURST_CYCLE) - loud)
    # completely silent (gate closed, reduction -inf) counts as -90 dB, not -180
    res = {k: round(sum(max(-90.0, d) for d in v) / len(v), 2) for k, v in out.items()}
    res["burstLag"] = round(lag * 1000)
    return res


def velocity_db(path):
    """Level of the staccato notes with velocity 120 against those with 50 (each the
    first 60 ms, dB) — how strongly the instrument reacts to velocity."""
    x, rate = read_wav(path)

    def rms(t):
        seg = x[int(t * rate):int((t + 0.06) * rate)]
        return math.sqrt(sum(v * v for v in seg) / max(1, len(seg))) + 1e-9

    hi = [rms(t) for t, v in STACCATO if v > 100]
    lo = [rms(t) for t, v in STACCATO if v <= 100]
    return round(20 * math.log10((sum(hi) / len(hi)) / (sum(lo) / len(lo))), 2)


# Long note A3 (onset 1.0 s) and the legato transitions of the phrase (old
# note, new note, onset, next onset in s) — for detune and glide
# (2026-10-27)
# Measuring window in the long note: 0.25 s after the onset (a slow
# portamento has arrived by then) until 0.05 s before the release
LONG_NOTE = next((n["beat"] * 0.5 + 0.25, (n["beat"] + n["beats"]) * 0.5 - 0.05) for n in PHRASE if n["pitch"] == 57)
LEGATO = [(60, 64, 0.25, 0.5), (64, 67, 0.5, 0.75), (67, 64, 0.75, 1.0), (64, 57, 1.0, 1.4)]


def detune_cents(x, rate):
    """Detuning (unison detune, chorus, detuned oscillators) in the long
    note A3 (LONG_NOTE):
    spectrum onto a 1-cent grid from 600 Hz to 2 kHz (there the
    partials lie far enough apart), peaks up to 30 dB below the strongest
    and at least 15 dB above the noise floor; per peak the half width
    (cents) of the middle 80 % of the energy in ±50 ct, median. Detuning
    widens every partial by the same number of cents, level movement (tremolo,
    decay) only by a few Hz. One oscillator ~1 ct, Surge Unison Detune
    5/15 ct → ~5/15. Vibrato counts too. None without two clear peaks
    (noise, drums, faded out) or without numpy. The level beating
    beatingDb (describeTimbre) does not separate detuned sounds: it mainly
    measures the decay at the end of the note. Counterpart in dawd: partialWidths
    (VoiceAnalysis.cpp) → describeTimbre ensemble.detuneCents, there with
    windows from the detected notes (4OSC phrase: 1.5/6/13 against
    1/6/13 here). A change of the method belongs in both."""
    try:
        import numpy as np
    except ImportError:
        return None
    seg = np.asarray(x[int(LONG_NOTE[0] * rate):int(LONG_NOTE[1] * rate)], dtype=float)
    if len(seg) < rate // 2:
        return None
    nfft = 1 << int(math.ceil(math.log2(len(seg) * 4)))
    spec = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), nfft)) ** 2
    freqs = np.fft.rfftfreq(nfft, 1.0 / rate)
    lo, half = 600.0, 50
    m = (freqs >= lo * 2 ** (-half / 1200)) & (freqs < 2000.0 * 2 ** (half / 1200))
    cents = np.round(1200 * np.log2(freqs[m] / lo)).astype(int) + half
    raw = np.bincount(cents, weights=spec[m])
    grid = np.maximum(0.0, raw - 2.0 * np.percentile(raw, 25))
    if grid.sum() <= 0:
        return None
    box = np.ones(41)
    sm, rsm = np.convolve(grid, box, "same"), np.convolve(raw, box, "same")
    floor = np.percentile(rsm, 25)
    widths = []
    for i in range(half, len(sm) - half):
        if sm[i] >= sm.max() * 1e-3 and sm[i] == sm[i - half:i + half + 1].max() and rsm[i] >= floor * 10 ** 1.5:
            cum = np.cumsum(grid[i - half:i + half + 1])
            cum /= cum[-1]
            widths.append((np.searchsorted(cum, 0.9) - np.searchsorted(cum, 0.1)) / 2)
    return round(float(np.median(widths)), 1) if len(widths) >= 2 else None


def legato_glide(x, rate):
    """Glide in the four legato transitions of the phrase: 5 ms steps from
    the onset to the next one; pitch per step = maximum of the sum over 8
    harmonics (window 23 ms) on a 10-cent grid from the old to the
    new note. A transition glides if at least 3 audible steps
    (15 ms) in a row lie in between, at least 80 ct away from both notes,
    and move steadily toward the new note (0–150 ct per step,
    ≥ 50 ct together) — a note step jumps, a mix of old and
    new note stands still or jumps, portamento runs through. Result: (share
    of gliding transitions, median of the glide time in ms) or (None, None) without
    numpy. Counterpart in dawd: legatoGlideMs (VoiceAnalysis.cpp) →
    describeVoice glideShare (share of the detected legato transitions); here
    the transitions of the phrase (LEGATO). A change of the method belongs in
    both. The glide time is scaled up to the whole note step like in dawd
    (decision 2026-10-29, glideMs = setting with linear portamento): the
    speed of the measured middle part, over the whole step (4OSC 80 ms:
    ~80 ms; before 2026-12-17 the catalogs held the middle part, ~45 ms)."""
    try:
        import numpy as np
    except ImportError:
        return None, None
    x = np.asarray(x, dtype=float)
    win, nfft, hop = 1024, 4096, 0.005
    w = np.hanning(win)
    glides, times = 0, []
    for a, b, t0, t1 in LEGATO:
        target = (b - a) * 100
        sign = 1 if target > 0 else -1
        cents = np.arange(min(0, target) - 50, max(0, target) + 51, 10.0)
        f = 440.0 * 2 ** ((a - 69) / 12) * 2 ** (cents / 1200)
        steps = []
        for i in range(int((t1 - t0) / hop)):
            s = int((t0 - 0.01 + i * hop) * rate) - win // 2
            seg = x[max(0, s):s + win]
            if s < 0 or len(seg) < win:
                continue
            spec = np.abs(np.fft.rfft(seg * w, nfft))
            sal = np.zeros(len(f))
            for k in range(1, 9):
                sal += np.interp(f * k * nfft / rate, np.arange(len(spec)), spec, right=0.0) / math.sqrt(k)
            j = int(np.argmax(sal))
            steps.append((cents[j], sal[j]))
        loud = max((v for _, v in steps), default=0.0)
        best, run = (0, 0.0), []
        for c, v in steps:
            inside = v > 0.1 * loud and abs(c) >= 80 and abs(c - target) >= 80 and min(0, target) < c < max(0, target)
            if inside and run and 0 <= (c - run[-1]) * sign <= 150:
                run.append(c)
            else:
                run = [c] if inside else []
            if run and (len(run), abs(run[-1] - run[0])) > best:
                best = (len(run), abs(run[-1] - run[0]))
        if best[0] >= 3 and best[1] >= 50:
            glides += 1
            times.append(abs(target) / (best[1] / ((best[0] - 1) * hop * 1000)))
    return glides / len(LEGATO), (round(float(np.median(times))) if times else None)


def timbre_metrics(api, path):
    """The measurement of matchSound/tuneSound (describeTimbre with voice) on the
    test phrase: grid 120 BPM from 0, without CLAP timeline."""
    t = api("describeTimbre", file=path, bpm=120, firstDownbeat=0, voice=True, timeline=False)
    if not t.get("ok"):
        return {}
    tb, v = t.get("timbre", {}), t.get("voice", {})
    env, st, flt, ens = tb.get("envelope", {}), tb.get("stereo", {}), tb.get("filter", {}), tb.get("ensemble", {})
    # the tool measures glide and detune itself on the phrase (
    # 2026-10-27): with the known times of the phrase
    # instead of the detected notes. dawd has measured
    # the same since 2026-10-27 (detuneCents, glideShare) —
    # the catalogs keep these values, without re-measurement
    x, rate = read_wav(path)
    glide, glide_ms = legato_glide(x, rate)
    out = {"sustain": env.get("sustainDb"), "sweep": flt.get("noteSweepOct"), "glide": glide,
           "vibrato": (v.get("vibratoCents") or 0.0) if (v.get("vibratoShare") or 0) >= 0.3 else 0.0,
           "beating": ens.get("beatingDb"), "detune": detune_cents(x, rate), "correlation": st.get("correlation"),
           "glideMs": glide_ms, "vibratoHz": v.get("vibratoHz"), "beatingHz": ens.get("beatingHz")}
    return {k: v for k, v in out.items() if v is not None}


def metrics(api, path, stim, embed=False, voice=False):
    """embed: also the CLAP vector (m["clap"]) and the sound features
    (m["sound"]) — for catalogs that findPresets searches by sound.
    voice: the measures of version 2 (instruments with PHRASE)."""
    a = api("analyze", file=path, **({"embed": True} if embed else {}))
    if not a.get("ok"):
        raise RuntimeError(a.get("error"))
    bands = [b for b in a.get("bands", []) if b.get("db") is not None]
    pw = [10 ** (b["db"] / 10) for b in bands]
    tot = sum(pw) or 1e-12
    centroid = sum(math.log2(b["hz"] / 1000.0) * p for b, p in zip(bands, pw)) / tot
    low = 10 * math.log10(sum(p for b, p in zip(bands, pw) if b["hz"] <= 125) / tot + 1e-12)
    high = 10 * math.log10(sum(p for b, p in zip(bands, pw) if b["hz"] >= 4000) / tot + 1e-12)
    env = envelope_stats(path, *stim, attack_window=PHRASE_ATTACK if tuple(stim) == PHRASE_STIM else 1.0)
    silent = bool(a.get("silent")) or a.get("lufs") is None or a["lufs"] < -60
    m = {"lufs": a.get("lufs") if a.get("lufs") is not None else -70.0, "silent": silent}
    if not silent:
        # spectrum/envelope only with an audible signal — silence has no timbre
        m.update({"brightness": round(centroid, 3), "low": round(max(FLOOR, low), 2), "high": round(max(FLOOR, high), 2),
                  "width": max(FLOOR, (a.get("stereo") or {}).get("widthDb", -100.0)),
                  "tail": env["tail"], "attack": env["attack"]})
        if a.get("clap"):
            m["clap"], m["sound"] = a["clap"], a.get("sound")
        if voice:
            m.update(timbre_metrics(api, path))
            m["velocity"] = velocity_db(path)
        if tuple(stim) == EFFECT_STIM:
            m.update(burst_db(path))
    return m


def change(base, m):
    """Per measure the change against the base, normalized to the threshold."""
    out = {}
    for k, th in THRESH.items():
        if k not in m or m.get(k) is None or base.get(k) is None:
            continue
        d = m[k] - base[k]
        if k == "width" and (m[k] <= -99 and base[k] <= -99):
            continue
        out[k] = (d, abs(d) / th)
    return out


NOISE = {}   # per measure the scatter of the base (repeated renders)


def describe(points):
    """points: [(v, text, metrics)] -> effect per measure (range, direction)."""
    does = []
    for k, th0 in THRESH.items():
        th = max(th0, 2.0 * NOISE.get(k, 0.0))
        vals = [(v, t, m.get(k)) for v, t, m in points if m.get(k) is not None]
        if len(vals) < 2:
            continue
        lo = min(vals, key=lambda x: x[2])
        hi = max(vals, key=lambda x: x[2])
        span = hi[2] - lo[2]
        if span < th:
            continue
        first, last = vals[0][2], vals[-1][2]
        steps = [b[2] - a[2] for a, b in zip(vals, vals[1:])]
        mono = all(s >= -th / 2 for s in steps) or all(s <= th / 2 for s in steps)
        if not mono and span < 2 * th:
            continue   # small, undirected fluctuation: measurement noise
        does.append({"metric": k, "unit": UNITS[k], "span": round(span, 2),
                     "atMin": round(first, 2), "atMax": round(last, 2),
                     "direction": ("up" if last > first else "down") if mono else "varies",
                     "ratio": round(span / th, 1)})
    does.sort(key=lambda d: -d["ratio"])
    return does


def directed(does):
    """Only directed effects — under switched-on effects a lot fluctuates.
    Strong undirected ones (ratio from 5, like strength "strong") count too:
    Pulse Width is symmetric around 50 % (1 % and 99 % sound the same, with
    Wave = square 11 LU difference to the middle) and otherwise counted as without effect."""
    return [d for d in does if d["direction"] != "varies" or d["ratio"] >= 5]


def strength(does):
    r = max((d["ratio"] for d in does), default=0)
    return "none" if r == 0 else "weak" if r < 2 else "medium" if r < 5 else "strong"


AMOUNT = re.compile(r"\b(gain|ratio|depth|amount|mix|drive|feedback)\b", re.I)
# Threshold when turning along: above 0.2 to THRESHOLD_LOW (built-in Compressor
# -19 dB, LSP as linear factor -20 dB), below to THRESHOLD_HIGH (LSP
# Gate: Curve threshold 0.063 does not close in the quiet burst parts, 0.3
# does)
THRESHOLD_LOW, THRESHOLD_HIGH = 0.1, 0.3


# Built-in effects whose controls depend on a choice or another knob (Speed
# only with Rate = Free): settings tried in this order for a parameter without
# effect, before the general search — that one only knows switches and
# amounts. Text = option of a choice, number = displayed value
_MOTION = [{"Motion": "Wave"}, {"Motion": "Wave", "Rate": "Free"}, {"Motion": "Random"}, {"Motion": "Follow"}, {"Motion": "Hit Envelope"}]
CONTEXTS = {
    "Hit Shaper": [{"Attack": 100}],
    "Girder": [{"Onset": -40}],
    "Ripple": [{"Rate": "Free"}, {"Depth Follow": 100}, {"Rate": "Free", "Rate Follow": 3}],
    "Sway": [{"Rate": "Free"}, {"Motion": "Steps Right"}, {"Span Follow": -180}],
    "Prowl": _MOTION, "Twin Prowl": _MOTION,
    "Eddy": _MOTION,
    "Clangor": [{"Source": "Radio"}, {"Source": "Radio", "Dial": -0.5}, {"Source": "Radio", "Receiver": "Sync"}, {"Source": "Follow"},
                {"Source": "Follow", "Focus": "On"}],
    "Oxbow": [{"Wobble": 50}],
    "Skein": [{"Travel": 60}, {"Motion": "Through", "Travel": 0, "Stack": "Unison", "Strands": 1, "Regen": 0, "Blend": 100},
              {"Motion": "Walk", "Travel": 100, "Stack": "Octaves", "Strands": 1, "Speed": 1, "Blend": 100}],
    "Refrain": [{"Sync 1": "Free"}, {"Layout": "Dual"}, {"Layout": "Rhythm"}],
    "Broadsheet": [{"Drift": 100}, {"Duck At": -30, "Fade": 10}, {"Bass Cut": 300}, {"Bell 1 Gain": 12}],
    "Rotunda": [{"Gap": 200}, {"Shape": "Swell", "Sway": 100}],
    "Shard": [{"Grain Sync": "Free"}, {"Delay Sync": "Free"}, {"Duck": -40}],
    "Stairwell": [{"Sync": "Free"}],
    "Saturator": [{"Lowpass": 3000}],
    "Tone Drive": [{"Middle": 8}],
    "Crest Clipper": [{"Ceiling": -7}],
    "Gravel": [{"Rate": 6000}, {"Bits": 5}],
    "Rung": [{"Cutoff Sweep": 40}],
    "Trellis": [{"Unison": 4}, {"Glide": 200}],
    "Scree": [{"Unison": 4}, {"Glide": 200}, {"Spray": 0, "Scatter": 0}, {"Smooth": 40}, {"Sub Level": 100}],
    "Tracery": [{"Unison": 4}, {"Glide": 200}, {"Morph": 100}, {"Comb": 80}, {"Shimmer": 80}, {"Spectrum A": "Drawn"}, {"Level": 0, "Noise Level": 100}],
    "Filigree": [{"Unison": 4}, {"Glide": 200}, {"Bend 1": 50}, {"Bend 2": 50}, {"Level 3": 100}, {"Level 3": 100, "Level 4": 50}, {"Sustain 1": 0}],
    "Marquetry": [{"Unison": 4}, {"Glide": 200}, {"Unison": 4, "Position 1": 40}, {"Warp 1": "Pinch"}, {"Level 2": 100}, {"Level 2": 100, "Warp 2": "Pinch"}, {"Noise Level": 60}],
    "Sinew": [{"Unison": 4}, {"Glide": 200}, {"Breath Level": 50}, {"Strike Grit": 60}, {"Level 2": 100}, {"Level 2": 100, "Breath Level": 50}],
    # "Swap": (module, other one): the second module takes the place of the first
    "Pergola": [{"Unison": 4}, {"Glide": 200}, {"Trivet Level 2": 80, "Trivet Pitch 2": 7}, {"Trivet Level 3": 80, "Trivet Pitch 3": 7}, {"Trivet Noise": 50},
                *({"Swap": ("Trivet", m), **more} for m, more in (
                    ("Twine", {}), ("Twine", {"Twine Mix": 0}), ("Twine", {"Twine Mix": 0, "Twine Pulse 1": "On", "Twine Saw 1": "Off"}), ("Twine", {"Twine Pitch 2": 7}), ("Tally", {}), ("Tally", {"Tally Pulse": "Width"}),
                    ("Yoke", {}), ("Yoke", {"Yoke Wave 1": "Pulse"}), ("Yoke", {"Yoke Level 2": 50}), ("Facet", {}), ("Facet", {"Facet Mix": 50, "Facet Pitch 2": 7}))),
                {"Swap": ("Weir", "Skim")}, {"Swap": ("Weir", "Skim"), "Skim Cutoff": 500},
                *({"Swap": ("Trestle", m)} for m in ("Terrace", "Junction", "Thistle", "Fulcrum"))],
}


def is_neutral(p):
    """Control that currently does nothing: all the way down or display 0 (Gain 0 dB)."""
    if p["value"] <= 0.05:
        return True
    m = re.match(r"\s*[+-]?(\d+(?:\.\d+)?)", str(p.get("text", "")))
    return bool(m) and float(m.group(1)) == 0.0


def group_key(name):
    """Parameters with the same key are measured once (sameAs). A number in
    brackets at the end comes from unidaw: it counts parameters that share a
    name ("Model", "Model (2)") and can do different things — each one is its
    own group."""
    if re.search(r" \(\d+\)$", name):
        return name
    k = re.sub(r"^[AB] ", "", name)
    return re.sub(r"\d+", "#", k)


def summary(does):
    names = {"lufs": "loudness", "brightness": "brightness", "low": "lows", "high": "highs",
             "width": "stereo width", "tail": "tail/decay", "attack": "attack", "pitch": "pitch",
             "sustain": "sustain", "sweep": "filter sweep", "glide": "glide", "glideMs": "glide time", "vibrato": "vibrato",
             "beating": "level beating", "detune": "detune", "correlation": "L/R correlation", "velocity": "velocity response",
             "burstOnset": "burst onset", "burstEarly": "level right after a burst", "burstLate": "level between bursts"}
    parts = []
    for d in does[:3]:
        arrow = {"up": "↑", "down": "↓", "varies": "↕"}[d["direction"]]
        parts.append(f"{names[d['metric']]} {arrow} {d['span']} {d['unit']}")
    return ", ".join(parts)


def profile(api, name, fmt, workdir, query=None, max_params=600, log=print, partial=None):
    proj = tempfile.mkdtemp(prefix="profile-", dir=workdir)
    api("treeClose")
    if not api("treeSeed", dir=proj, label="profile").get("ok"):
        raise RuntimeError("treeSeed failed")
    api("treeSettings", autoBranch=False)
    api("updateSection", name="Section 1", length=4)   # effects: EFFECT_LENGTH below

    info = api("pluginInfo", name=name, **({"format": fmt} if fmt else {}), limit=1)
    if not info.get("ok"):
        raise RuntimeError(info.get("error"))
    instrument = kit = None
    pl = [p for p in api("listPlugins").get("plugins", []) if p["name"] == info["name"] and p["format"] == info["format"]]
    cls = pl[0]["class"] if pl else "audioFx"

    if cls == "instrument":
        t = api("createTrack", type="midi", instrument=info["name"], format=info["format"])
        pid, track = t["id"], t["index"]
        kit = KITS.get(info["name"]) if info["format"] == "builtin" else None

        def play(name, notes):
            if name != playing[0]:
                if playing[0]:
                    api("deleteClip", track=track, name=playing[0])
                r = api("addMidiClip", track=track, section="Section 1", startBeat=0, lengthBeats=8, notes=notes, name=name)
                if not r.get("ok"):
                    raise RuntimeError(r.get("error"))
                playing[0] = name

        def play_for(param):   # the notes that let this knob sound
            drum = next((d for d in kit or {} if param.startswith(d + " ")), None)
            if drum:
                play(drum, [{"pitch": kit[drum], "beat": b, "beats": 0.25, "velocity": v} for b, v in ((0, 120), (2, 60))])
            elif kit:
                play("Beat", [{"pitch": k, "beat": b, "beats": 0.25, "velocity": v} for k, b, v in KIT_BEAT])
            else:
                play("Phrase", PHRASE)

        playing = [None]
        play_for("")
        stim = (0.0, 2.0) if kit else PHRASE_STIM
        signal = KIT_SIGNAL if kit else PHRASE_SIGNAL
        instrument = True
    else:
        # name with version: a reused --workdir would otherwise have the old signal
        sig = os.path.join(workdir, f"effect-signal-v{EFFECT_VERSION}.wav")
        if not os.path.exists(sig):
            write_effect_signal(sig)
        api("addClip", track=0, file=sig, section="Section 1")
        pid = api("addPlugin", name=info["name"], format=info["format"], track=0, at="start")["id"]
        api("updateSection", name="Section 1", length=EFFECT_LENGTH)
        stim = EFFECT_STIM
        signal = EFFECT_SIGNAL

    out = os.path.join(proj, "m.wav")
    version = VERSION if instrument else EFFECT_VERSION

    def render():
        r = api("render", file=out, section="Section 1", tail=2, force=True)
        if not r.get("ok"):
            raise RuntimeError(r.get("error"))
        return metrics(api, out, stim, voice=bool(instrument) and not kit)

    # base three times: the scatter raises the thresholds (random phases, unison)
    bases = [render() for _ in range(3)]
    base = bases[0]
    NOISE.clear()
    for k in THRESH:
        vals = [b[k] for b in bases if b.get(k) is not None]
        if len(vals) == 3:
            NOISE[k] = max(vals) - min(vals)
    # limit: otherwise listParameters only returns 80 (Helm has 139, Diva ~280 —
    # the run of 2026-10-26 only saw Helm up to poly_lfo_waveform)
    params = api("listParameters", plugin=pid, samples=5, limit=1000)
    plist = [p for p in params.get("parameters", []) if not SKIP.search(p["name"])]
    allp = list(plist)   # switches and amount controls from all, also with --query
    settings = params.get("settings", [])
    if query:
        plist = [p for p in plist if all(w in p["name"].lower() for w in query.lower().split())]

    groups, order = {}, []
    for p in plist:
        k = group_key(p["name"])
        if k not in groups:
            groups[k] = p["name"]
            order.append(p)
    order = order[:max_params]
    # Switches: On/Enable/… in the name, or a choice that currently stands on "Off"
    # (LSP EQ: "Filter type 0" = Off, the band only acts with a type)
    # or a pure Off/On switch that is off (x42-eq: "Highpass")
    # LV2 without value texts (Helm: filter_on, scale linear, text "0"): a
    # switch name that stands at 0 counts too (2026-10-18 P2: Helm
    # cutoff "no audible effect", because filter_on was never switched on)
    def lv2_toggle(p):
        return switch_name(p["name"]) and p.get("scale") not in ("stepped", "choice") and p["value"] <= 0.001 \
            and str(p.get("text", "")).strip() in ("0", "0.0", "0.000000", "off", "Off")

    # A choice set to "External" (LSP Sidechain Compressor: Sidechain type)
    # waits for a key signal the profile does not have — the
    # compressor never acts; it counts as a switch, "on" = first other option
    switches = [p for p in allp if (p.get("scale") in ("stepped", "choice") or lv2_toggle(p))
                and (switch_name(p["name"]) or (str(p.get("text", "")).lower() == "off" and len(p.get("options") or []) > 2)
                     or ([o.lower() for o in p.get("options") or []] == ["off", "on"] and str(p.get("text", "")).lower() == "off")
                     or (str(p.get("text", "")).lower() == "external" and len(p.get("options") or []) > 1))
                and not re.search(r"\b(mute|solo|listen|bypass|freeze|invert|phase|reset|link)\b", p["name"], re.I)]
    # Amount controls in neutral position (Gain 0 dB, Ratio 0): as long as they
    # stand there, frequency/bandwidth or threshold/attack do not act
    amounts = [q for q in allp if q.get("scale") not in ("stepped", "choice") and AMOUNT.search(q["name"])
               and not re.search(r"\b(input|output|dry|wet|makeup)\b", q["name"], re.I) and is_neutral(q)]
    # Thresholds above the test signal (built-in Compressor -6 dB, LSP
    # Limiter 0 dB; the noise is at -9 dB RMS, peaks 0 dB): ratio,
    # attack, release only act when the threshold lies below — turn along like an
    # amount control, but to the other side (mostly down;
    # a gate needs it above the quiet part of the bursts)
    thresholds = [q for q in allp if q.get("scale") not in ("stepped", "choice") and re.search(r"\bthreshold\b", q["name"], re.I)]
    levers = amounts + thresholds
    log(f"{info['name']} ({info['format']}): {len(params.get('parameters', []))} parameters, "
        f"{len(order)} to measure, {len(switches)} switches, signal: {signal}")

    def sweep(p):
        if kit:
            play_for(p["name"])
        orig = p["value"]
        pts = []
        for v in POINTS:
            r = api("setParameter", plugin=pid, name=p["name"], value=v)
            text = (r.get("set") or [{}])[0].get("text", "")
            pts.append((v, text, render()))
        api("setParameter", plugin=pid, name=p["name"], value=orig)
        return pts

    def on_text(s):
        """Choice with "Off" first: the first option after it (Bell instead of the last)."""
        opts = s.get("options") or []
        if str(s.get("text", "")).lower() == "external":
            return next((o for o in opts if o.lower() != "external"), None)
        return opts[1] if len(opts) > 2 and opts[0].lower() == "off" else None

    def turn_on(switch_list, on=True):
        prev = []
        for s in switch_list:
            prev.append((s["name"], s["value"]))
            if on and on_text(s):
                api("setParameter", plugin=pid, name=s["name"], text=on_text(s))
            else:
                api("setParameter", plugin=pid, name=s["name"], value=1.0 if on else 0.0)
        return prev

    # Continue: what an aborted run has already measured
    measured, t0 = {}, time.time()
    if partial and os.path.exists(partial):
        try:
            old = json.load(open(partial))
            if old.get("version") == version and old.get("signal") == signal:
                measured = old.get("parameters", {})
                log(f"  resuming: {len(measured)} parameters from {partial}")
        except ValueError:
            pass
    todo = [p for p in order if p["name"] not in measured]
    done_before = len(order) - len(todo)
    for i, p in enumerate(todo, start=done_before):
        pts = sweep(p)
        does = describe(pts)
        entry = {"scale": p.get("scale"), "points": [[v, t] for v, t, _ in pts]}
        contexts = CONTEXTS.get(info["name"], []) if info["format"] == "builtin" else []
        # a module that waits for its swap: only what brings it in
        waiting = [c for c in contexts if "Swap" in c and p["name"].startswith(c["Swap"][1] + " ")]
        for ctx in waiting or contexts:
            if does:
                break
            if p["name"] in ctx:
                continue
            texts, ctx = [], dict(ctx)
            old, new = ctx.pop("Swap", ("", ""))
            if new:
                if not p["name"].startswith(new + " "):
                    continue
                r = api("setCable", plugin=pid, swap=old, **{"with": new})
                if not r.get("ok"):
                    raise RuntimeError(f"swap {old} for {new}: {r.get('error')}")
                texts.append(f"{new} in the place of {old} (setCable swap)")
            for nm, v in ctx.items():
                r = api("setParameter", plugin=pid, name=nm, **({"text": v} if isinstance(v, str) else {"real": v}))
                if not r.get("ok"):
                    raise RuntimeError(f"{nm} = {v}: {r.get('error')}")
                texts.append(f"{nm} = {(r.get('set') or [{}])[0].get('text', '')}")
            does = directed(describe(sweep(p)))
            if new:
                api("setCable", plugin=pid, swap=new, **{"with": old})
            for q in allp:
                if q["name"] in ctx or (new and q["name"].startswith((old + " ", new + " "))):
                    api("setParameter", plugin=pid, name=q["name"], value=q["value"])
            if does:
                entry["needs"] = texts
        if not does and not waiting and (switches or settings or levers):
            # Dependency: first the switch with the most similar name, then all
            words = set(re.findall(r"[a-z]+", p["name"].lower())) - {"on", "enable", "active", "level", "mix", "amount"}
            near = [s for s in switches if s["name"] != p["name"] and words & set(re.findall(r"[a-z]+", s["name"].lower()))]
            near.sort(key=lambda s: -len(words & set(re.findall(r"[a-z]+", s["name"].lower()))))
            # otherwise the switch with the same number (LSP: "Frequency 0" → "Filter type 0")
            num_p = re.findall(r"\d+$", p["name"])
            near = near or [s for s in switches if s["name"] != p["name"] and num_p and re.findall(r"\d+$", s["name"]) == num_p]
            tried = []
            if near:
                tried.append([near[0]])
            if switches:
                tried.append(switches)
            for combo in tried:
                prev = turn_on(combo)
                d2 = directed(describe(sweep(p)))
                for nm, val in prev:
                    api("setParameter", plugin=pid, name=nm, value=val)
                if d2 and len(combo) > 3:
                    # all on works: which one alone is enough? (Helm: cutoff
                    # needs filter_on, not arp_on) — checked one by one only for the controls
                    # that only act this way
                    for sw in combo:
                        prev = turn_on([sw])
                        d1 = directed(describe(sweep(p)))
                        for nm, val in prev:
                            api("setParameter", plugin=pid, name=nm, value=val)
                        if d1:
                            combo, d2 = [sw], d1
                            break
                if d2:
                    entry["needs"] = ([s["name"] + (f" = {on_text(s)}" if on_text(s) else "") for s in combo]
                                      if len(combo) <= 3 else ["other switches on"])
                    does = d2
                    break
            if not does and levers:
                # first same number or same word, then all (if there
                # are few); after that the thresholds one by one (needs names only
                # the necessary one; only same or no number, at most 4 —
                # LSP Multiband has 8 bands) and finally everything together
                num = re.findall(r"\d+$", p["name"])
                pw = set(re.findall(r"[a-z]+", p["name"].lower())) - {"frequency", "freq", "time", "level", "gain"}
                same_num = [q for q in amounts if q["name"] != p["name"] and num and re.findall(r"\d+$", q["name"]) == num]
                same_word = [q for q in amounts if q["name"] != p["name"] and pw & set(re.findall(r"[a-z]+", q["name"].lower()))]
                rest = [q for q in amounts if q["name"] != p["name"]]
                low = [q for q in thresholds if q["name"] != p["name"] and re.findall(r"\d+$", q["name"]) in ([], num)][:4]
                both = (rest if len(rest) <= 8 else []) + low
                combos = []
                for c in (same_num, same_word, rest if len(rest) <= 8 else [], *[[q] for q in low], both):
                    if c and c not in combos:
                        combos.append(c)
                # each amount alone, then together with the next switch
                # (LSP EQ: band needs Filter type = Bell and Gain ≠ 0)
                tries = [(c, sw) for c in combos for sw in ([None] + near[:1])]
                for combo, sw in tries:
                    texts, prev = [], turn_on([sw]) if sw else []
                    if sw:
                        texts.append(sw["name"] + (f" = {on_text(sw)}" if on_text(sw) else ""))
                    for q in combo:
                        r = api("setParameter", plugin=pid, name=q["name"],
                                value=(THRESHOLD_LOW if q["value"] > 0.2 else THRESHOLD_HIGH) if q in thresholds
                                else 0.9 if q["value"] >= 0.3 else 0.75)
                        texts.append(f"{q['name']} = {(r.get('set') or [{}])[0].get('text', '')}")
                    d4 = directed(describe(sweep(p)))
                    for q in combo:
                        api("setParameter", plugin=pid, name=q["name"], value=q["value"])
                    for nm, val in prev:
                        api("setParameter", plugin=pid, name=nm, value=val)
                    if d4:
                        entry["needs"] = texts if len(texts) <= 3 else ["other amounts up (gain, ratio, …)"]
                        does = d4
                        break
            if not does and settings:
                # 4OSC & co.: settings (waveform, effects on) — first the ones
                # with the same number or same word, then all
                def wave_for(st):
                    opts = st.get("options", [])
                    want = "square" if "pulse" in p["name"].lower() else "sawUp"
                    return want if want in opts else next((o for o in opts if o not in ("none", "sine")), None)

                num = re.findall(r"\d+$", p["name"])
                pw = set(re.findall(r"[a-z]+", p["name"].lower()))

                def named_option(st):
                    """Option with the word of the parameter: 4OSC "Legato" (glide
                    time) only glides with Voice Mode = legato, not mono"""
                    return next((o for o in st.get("options", []) if str(o).lower() in pw), None)

                def as_setting(st):
                    if st["kind"] == "bool":
                        return True
                    if st["kind"] == "choice":
                        return wave_for(st) if "wave" in st["name"].lower() else named_option(st) or next(
                            (o for o in st.get("options", []) if o not in ("none", str(st["value"]))), None)
                    return None

                same_num = [st for st in settings if num and re.findall(r"\d+$", st["name"]) == num and "lfo" not in st["name"].lower()]
                same_word = [st for st in settings if pw & set(re.findall(r"[a-z]+", st["name"].lower())) - {"on", "1", "2", "3", "4"}
                             or (st["kind"] == "choice" and named_option(st) not in (None, str(st["value"])))]
                combos = [c for c in (same_num, same_word, settings) if c]
                # turn up related amount controls (Reverb Mix to Reverb Width) along
                mixes = [q for q in plist if q["name"] != p["name"] and q["value"] < 0.05
                         and re.search(r"\b(mix|amount|level)\b", q["name"], re.I)
                         and pw & set(re.findall(r"[a-z]+", q["name"].lower())) - {"mix", "amount", "level"}]
                for combo in combos:
                    vals = {st["name"]: as_setting(st) for st in combo if as_setting(st) is not None}
                    if not vals:
                        continue
                    api("setParameter", plugin=pid, settings=vals)
                    for q in mixes:
                        api("setParameter", plugin=pid, name=q["name"], value=0.5)
                    d3 = directed(describe(sweep(p)))
                    api("setParameter", plugin=pid, settings={st["name"]: st["value"] for st in settings})
                    for q in mixes:
                        api("setParameter", plugin=pid, name=q["name"], value=q["value"])
                    if d3:
                        needs = [f"{k} = {v}" for k, v in vals.items()] if len(vals) <= 3 else ["settings on (waves, effects)"]
                        entry["needs"] = needs + [f"{q['name']} > 0" for q in mixes]
                        does = d3
                        break
        entry["does"] = does
        entry["strength"] = strength(does)
        entry["summary"] = summary(does) if does else "no audible effect with the test signal"
        measured[p["name"]] = entry
        if partial and (i + 1) % 10 == 0:
            with open(partial + ".tmp", "w") as f:
                json.dump({"version": version, "signal": signal, "parameters": measured}, f, ensure_ascii=False)
            os.replace(partial + ".tmp", partial)
        eta = (time.time() - t0) / (i + 1 - done_before) * (len(order) - i - 1)
        log(f"  [{i + 1}/{len(order)}] {p['name']}: {entry['summary']}" + (f" (needs {entry['needs']})" if "needs" in entry else "")
            + f"  ~{eta / 60:.1f} min left")

    for p in plist:
        k = group_key(p["name"])
        if p["name"] not in measured and groups.get(k) in measured:
            measured[p["name"]] = {"sameAs": groups[k]}

    api("treeClose")
    return {
        "plugin": {k: info.get(k) for k in ("name", "format", "uid", "vendor", "version")},
        "generated": datetime.datetime.now().isoformat(timespec="seconds"),
        "measured": {
            "version": version, "signal": signal, "points": POINTS, "thresholds": {k: max(v, 2.0 * NOISE.get(k, 0.0)) for k, v in THRESH.items()},
            "units": UNITS, "noise": dict(NOISE),
            "baseline": base, "parameters": measured,
            "switches": [s["name"] for s in switches],
        },
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("name", nargs="?")
    ap.add_argument("--format")
    ap.add_argument("--port", type=int)
    ap.add_argument("--query")
    ap.add_argument("--max", type=int, default=600)
    ap.add_argument("--core", action="store_true")
    ap.add_argument("--skip-existing", action="store_true")
    ap.add_argument("--skip-current", action="store_true", help="skip profiles already measured with this version")
    ap.add_argument("--only", choices=("instruments", "effects"), help="with --core: only these")
    ap.add_argument("--start-port", type=int, default=7700, help="first port to try for the own dawd")
    ap.add_argument("--workdir", help="folder for the own dawd (config, log, renders); default a temp folder")
    args = ap.parse_args()
    # SIGTERM (tools/remeasure_all.sh on abort) like Ctrl-C: finally
    # ends the own dawd via quit
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))

    workdir = args.workdir or tempfile.mkdtemp(prefix="dawd-profile-")
    os.makedirs(workdir, exist_ok=True)
    proc = None
    port = args.port
    if not port:
        port = free_port(args.start_port)
        proc = start_dawd(port, workdir)
    api = Dawd(port)
    def open_info():
        # pluginInfo needs an open edit — profile() closes its own at the end
        api("treeClose")
        api("treeSeed", dir=tempfile.mkdtemp(prefix="info-", dir=workdir), label="info")

    try:
        # a fresh instance does not know a slow plugin (Wine) before its scan
        # ends; imported here because measure_effect imports this module
        import measure_effect
        measure_effect.wait_for_scan(api, print)
        if args.core:
            targets = [(c["name"], c["format"] if c["format"] != "builtin" else None)
                       for c in json.load(open(os.path.join(PROFILES, "coreset.json")))["plugins"]]
            if args.only:
                classes = {(p["name"], p["format"]): p.get("class") for p in api("listPlugins", all=True).get("plugins", [])}
                want = args.only == "instruments"
                targets = [(n, f) for n, f in targets
                           if (classes.get((n, f or "builtin")) == "instrument") == want]
        elif args.name:
            targets = [(args.name, args.format)]
        else:
            ap.error("name or --core")
        for name, fmt in targets:
            open_info()
            info = api("pluginInfo", name=name, **({"format": fmt} if fmt else {}), limit=1)
            if not info.get("ok"):
                print(f"skip {name}: {info.get('error')}")
                continue
            path = os.path.join(OUT, info["profileId"] + ".json")
            if args.skip_existing and os.path.exists(path):
                print(f"skip {name}: {path} exists")
                continue
            if args.skip_current and os.path.exists(path):
                try:
                    m = json.load(open(path)).get("measured", {})
                    current = VERSION if str(m.get("signal", "")).startswith("MIDI") else EFFECT_VERSION
                    if m.get("version") == current:
                        print(f"skip {name}: {path} has version {current}")
                        continue
                except ValueError:
                    pass
            t_start = time.time()
            partial = os.path.join(OUT, info["profileId"] + ".partial.json")
            result = profile(api, name, fmt, workdir, args.query, args.max, partial=partial)
            if not result["measured"]["parameters"]:
                # Sampler/Drum Kit: the sound comes from the samples, not from parameters
                print(f"skip {name}: no parameters to measure")
                continue
            if os.path.exists(path):   # the module map comes from tools/profile_modules.py
                old = json.load(open(path))
                result.update({k: old[k] for k in ("modules",) if k in old})
            with open(path + ".tmp", "w") as f:
                json.dump(result, f, indent=1, ensure_ascii=False)
            os.replace(path + ".tmp", path)
            if os.path.exists(partial):
                os.remove(partial)
            print(f"wrote {path} ({(time.time() - t_start) / 60:.1f} min)", flush=True)
    finally:
        if proc:
            try:
                api("quit")
            except Exception:
                pass
            proc.wait(timeout=10)


if __name__ == "__main__":
    main()
