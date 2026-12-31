#!/usr/bin/env python3
"""A MIDI device for the test of the External MIDI module: an ALSA sequencer
client that only receives and prints one JSON line per message.

  python3 tests/midi2_sink.py --name "unidaw test 123" [--midi1 [--duplex] [--listen 14:0]]

Without --midi1 a MIDI 2.0 endpoint (UMP) with one function block, so the
messages arrive as they were sent, with --midi1 a plain MIDI 1.0 port (the
kernel converts for it). --duplex: the MIDI 1.0 port is input and output in
one, like most USB devices (it still sends nothing). --listen: it also gets
what arrives at that port, e.g. the Midi Through loopback.
First line: {"ready": true}; ends with SIGTERM.
Messages: {"t": seconds, "kind", "ch": 1..16, ...} with
  on/off {note, vel}, cc {cc, value}, bend {value}, pressure {value},
  noteBend/notePressure {note, value}, noteCc {note, cc, value},
  noteReset {note, flags}, rpn {bank, index, value}, else {"raw": [hex]}.
Values in MIDI 2.0: velocity 16 bit, everything else 32 bit.
Needs libasound with UMP (1.2.10) and a kernel with SND_SEQ_UMP: exit 3 without.
"""
import argparse
import ctypes as C
import json
import signal
import struct
import sys
import time

ap = argparse.ArgumentParser()
ap.add_argument("--name", required=True)
ap.add_argument("--midi1", action="store_true")
ap.add_argument("--duplex", action="store_true")
ap.add_argument("--listen", metavar="CLIENT:PORT")
args = ap.parse_args()
signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))


def out(**kw):
    print(json.dumps(kw), flush=True)


def need(rc, what):
    if rc < 0:
        print(f"{what}: {rc}", file=sys.stderr)
        sys.exit(3)
    return rc


try:
    A = C.CDLL("libasound.so.2")
    A.snd_seq_create_ump_endpoint
except (OSError, AttributeError) as e:
    print(e, file=sys.stderr)
    sys.exit(3)

seq = C.c_void_p()
need(A.snd_seq_open(C.byref(seq), b"default", 3, 1), "snd_seq_open")   # duplex, non-blocking

if args.midi1:
    A.snd_seq_set_client_name(seq, args.name.encode())
    # write + subscribe to write, with --duplex the same for read; MIDI generic + synth
    caps = (1 << 1) | (1 << 6) | ((1 << 0) | (1 << 5) if args.duplex else 0)
    mine = need(A.snd_seq_create_simple_port(seq, args.name.encode(), caps, (1 << 1) | (1 << 10)), "port")
    if args.listen:
        need(A.snd_seq_connect_from(seq, mine, *map(int, args.listen.split(":"))), "listen")
    read = A.snd_seq_event_input
else:
    def info(kind, **values):
        p = C.c_void_p()
        need(getattr(A, f"snd_ump_{kind}_info_malloc")(C.byref(p)), "malloc")
        for k, v in values.items():
            getattr(A, f"snd_ump_{kind}_info_set_{k}")(p, v.encode() if isinstance(v, str) else C.c_uint(v))
        return p

    need(A.snd_seq_create_ump_endpoint(seq, info("endpoint", name=args.name, protocol_caps=0x300, protocol=0x200, num_blocks=1), 1), "endpoint")
    need(A.snd_seq_create_ump_block(seq, 0, info("block", name="Synth", direction=3, first_group=0, num_groups=1, active=1)), "block")
    read = A.snd_seq_ump_event_input


def ump(w):
    kind, st, ch, d1, d2 = w[0] >> 28, w[0] >> 20 & 15, (w[0] >> 16 & 15) + 1, w[0] >> 8 & 127, w[0] & 127
    if kind == 2:
        return {8: dict(kind="off", ch=ch, note=d1, vel=d2), 9: dict(kind="on", ch=ch, note=d1, vel=d2),
                11: dict(kind="cc", ch=ch, cc=d1, value=d2), 13: dict(kind="pressure", ch=ch, value=d1),
                14: dict(kind="bend", ch=ch, value=d2 << 7 | d1)}.get(st) or dict(raw=[hex(w[0])])
    if kind == 4:
        v = w[1]
        m = {0: dict(kind="noteCc", ch=ch, note=d1, cc=w[0] & 255, value=v), 2: dict(kind="rpn", ch=ch, bank=d1, index=d2, value=v),
             6: dict(kind="noteBend", ch=ch, note=d1, value=v), 8: dict(kind="off", ch=ch, note=d1, vel=v >> 16),
             9: dict(kind="on", ch=ch, note=d1, vel=v >> 16), 10: dict(kind="notePressure", ch=ch, note=d1, value=v),
             11: dict(kind="cc", ch=ch, cc=d1, value=v), 13: dict(kind="pressure", ch=ch, value=v),
             14: dict(kind="bend", ch=ch, value=v), 15: dict(kind="noteReset", ch=ch, note=d1, flags=w[0] & 255)}.get(st)
        if m:
            return m
    return dict(raw=[hex(x) for x in w])


def legacy(b):
    ch = b[16] + 1
    param, value = struct.unpack("Ii", b[20:28])
    return {6: dict(kind="on", ch=ch, note=b[17], vel=b[18]), 7: dict(kind="off", ch=ch, note=b[17], vel=b[18]),
            10: dict(kind="cc", ch=ch, cc=param, value=value), 12: dict(kind="pressure", ch=ch, value=value),
            13: dict(kind="bend", ch=ch, value=value + 8192)}.get(b[0])


out(ready=True)
ev = C.c_void_p()
while True:
    rc = read(seq, C.byref(ev))
    if rc < 0 or not ev.value:
        time.sleep(0.001)
        continue
    if args.midi1:
        m = legacy(C.string_at(ev.value, 28))
    else:
        b = C.string_at(ev.value, 32)
        # flag 1 << 5 = a UMP event; the others are announcements of the system
        m = ump(struct.unpack("4I", b[16:32])) if b[1] & 32 else None
    if m:
        out(t=round(time.monotonic(), 4), **m)
