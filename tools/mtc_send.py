#!/usr/bin/env python3
"""MIDI Timecode (MTC) source for trying and testing MTC chase (midiChase).

Sends through the ALSA sequencer to a port (default 14:0, Midi Through):
a full frame at --start (locate), then quarter frames in real time for
--seconds (play), then nothing (stop: the chasing transport stops 100 ms
after the last quarter frame). --seconds 0 sends only the full frame.

    python3 tools/mtc_send.py --start 10 --seconds 8
    python3 tools/mtc_send.py --start 01:00:00:00 --fps 25 --seconds 4

Needs libasound (alsa-lib) and /dev/snd/seq, no other package. Prints one
line per phase; exit 0 when all was sent.
"""
import argparse
import ctypes
import ctypes.util
import sys
import time

FPS_TYPE = {24: 0, 25: 1, 30: 3}   # MTC rate codes (2 = 29.97 drop frame, not offered)


class _Ext(ctypes.Structure):   # snd_seq_ev_ext_t is packed: the pointer in two halves (64-bit)
    _fields_ = [("len", ctypes.c_uint), ("ptr_lo", ctypes.c_uint), ("ptr_hi", ctypes.c_uint)]


class _Ctrl(ctypes.Structure):
    _fields_ = [("channel", ctypes.c_ubyte), ("unused", ctypes.c_ubyte * 3),
                ("param", ctypes.c_uint), ("value", ctypes.c_int)]


class _Data(ctypes.Union):
    _fields_ = [("ext", _Ext), ("ctrl", _Ctrl)]


class _Event(ctypes.Structure):   # snd_seq_event_t, 28 bytes
    _fields_ = [("type", ctypes.c_ubyte), ("flags", ctypes.c_ubyte), ("tag", ctypes.c_ubyte),
                ("queue", ctypes.c_ubyte), ("time", ctypes.c_uint * 2),
                ("source", ctypes.c_ubyte * 2), ("dest", ctypes.c_ubyte * 2), ("data", _Data)]


assert ctypes.sizeof(_Event) == 28

QFRAME, SYSEX = 22, 130              # SND_SEQ_EVENT_QFRAME, SND_SEQ_EVENT_SYSEX
LENGTH_VARIABLE = 1 << 2             # SND_SEQ_EVENT_LENGTH_VARIABLE
QUEUE_DIRECT = 253


class MtcSender:
    def __init__(self, dest=(14, 0), fps=24):
        if fps not in FPS_TYPE:
            raise ValueError("fps must be 24, 25 or 30")
        self.fps, self.dest = fps, dest
        self.lib = ctypes.CDLL(ctypes.util.find_library("asound") or "libasound.so.2")
        self.seq = ctypes.c_void_p()
        if self.lib.snd_seq_open(ctypes.byref(self.seq), b"default", 1, 0) < 0:   # SND_SEQ_OPEN_OUTPUT
            raise OSError("cannot open the ALSA sequencer")
        self.lib.snd_seq_set_client_name(self.seq, b"unidaw MTC test source")
        # caps READ | SUBS_READ, type MIDI_GENERIC | APPLICATION
        self.port = self.lib.snd_seq_create_simple_port(self.seq, b"MTC", 1 | (1 << 5), (1 << 1) | (1 << 20))
        if self.port < 0:
            raise OSError("cannot create a sequencer port")

    def close(self):
        self.lib.snd_seq_close(self.seq)

    def _send(self, ev):
        ev.queue = QUEUE_DIRECT
        ev.source[1] = self.port
        ev.dest[0], ev.dest[1] = self.dest
        if self.lib.snd_seq_event_output_direct(self.seq, ctypes.byref(ev)) < 0:
            raise OSError("sending to %d:%d failed" % self.dest)

    def _split(self, frame):
        f = frame % self.fps
        s = frame // self.fps
        return s // 3600 % 24, s // 60 % 60, s % 60, f

    def full_frame(self, seconds):
        h, m, s, f = self._split(round(seconds * self.fps))
        data = bytes([0xF0, 0x7F, 0x7F, 0x01, 0x01, FPS_TYPE[self.fps] << 5 | h, m, s, f, 0xF7])
        buf = ctypes.create_string_buffer(data, len(data))
        ev = _Event(type=SYSEX, flags=LENGTH_VARIABLE)
        addr = ctypes.addressof(buf)
        ev.data.ext.len, ev.data.ext.ptr_lo, ev.data.ext.ptr_hi = len(data), addr & 0xFFFFFFFF, addr >> 32
        self._send(ev)

    def quarter_frame(self, piece, frame):
        h, m, s, f = self._split(frame)
        nibble = (f & 15, f >> 4, s & 15, s >> 4, m & 15, m >> 4, h & 15,
                  (h >> 4) | FPS_TYPE[self.fps] << 1)[piece]
        ev = _Event(type=QFRAME)
        ev.data.ctrl.value = piece << 4 | nibble
        self._send(ev)

    def run(self, start, seconds):
        """Quarter frames from start for seconds in real time (piece 0 on even frames)."""
        frame0 = round(start * self.fps)
        frame0 -= frame0 % 2
        step = 1.0 / (4 * self.fps)
        t0 = time.perf_counter()
        n = 0
        while n * step < seconds:
            wait = t0 + n * step - time.perf_counter()
            if wait > 0:
                time.sleep(wait)
            piece = n % 8
            self.quarter_frame(piece, frame0 + (n - piece) // 4)
            n += 1
        return frame0 / self.fps + n * step


def parse_time(text):
    if ":" in text:
        h, m, s, f = (int(x) for x in text.split(":"))
        return h, m, s, f
    return float(text)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--start", default="0", help="seconds or hh:mm:ss:ff (default 0)")
    ap.add_argument("--seconds", type=float, default=5.0, help="how long to play (0 = only locate)")
    ap.add_argument("--fps", type=int, default=24, choices=sorted(FPS_TYPE))
    ap.add_argument("--port", default="14:0", help="ALSA client:port (default 14:0, Midi Through)")
    a = ap.parse_args()
    start = parse_time(a.start)
    if isinstance(start, tuple):
        h, m, s, f = start
        start = h * 3600 + m * 60 + s + f / a.fps
    client, port = (int(x) for x in a.port.split(":"))
    try:
        snd = MtcSender((client, port), a.fps)
    except OSError as e:
        print(f"mtc_send: {e}", file=sys.stderr)
        return 1
    try:
        snd.full_frame(start)
        print(f"locate {start:.3f} s ({a.fps} fps) to {a.port}", flush=True)
        if a.seconds > 0:
            time.sleep(0.2)   # the chasing side locates before it plays
            end = snd.run(start, a.seconds)
            print(f"played to {end:.3f} s, stop", flush=True)
    finally:
        snd.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
