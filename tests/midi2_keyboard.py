#!/usr/bin/env python3
"""A MIDI keyboard for the tests: an ALSA sequencer client that only sends.

  python3 tests/midi2_keyboard.py --name "unidaw test 123" [--midi1]

Without --midi1 a MIDI 2.0 endpoint (UMP) with one function block, with --midi1
a plain MIDI 1.0 port. First line out: {"ready": true}. Then one JSON list per
line on stdin, played at once: [[seconds from now, word, word?], ...] with
Universal MIDI Packets (MIDI 1.0 messages: 0x2..., one word; MIDI 2.0: 0x4...,
two words); answers {"played": n} after the last one. Ends with stdin.
Needs libasound with UMP (1.2.10) and a kernel with SND_SEQ_UMP: exit 3 without.
"""
import argparse
import ctypes as C
import json
import struct
import sys
import time

ap = argparse.ArgumentParser()
ap.add_argument("--name", required=True)
ap.add_argument("--midi1", action="store_true")
args = ap.parse_args()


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
need(A.snd_seq_open(C.byref(seq), b"default", 3, 0), "snd_seq_open")
port = 1   # port of the first group of an endpoint

if args.midi1:
    A.snd_seq_set_client_name(seq, args.name.encode())
    # read + subscribe to read; MIDI generic + synth
    port = need(A.snd_seq_create_simple_port(seq, args.name.encode(), (1 << 0) | (1 << 5), (1 << 1) | (1 << 10)), "port")
else:
    def info(kind, **values):
        p = C.c_void_p()
        need(getattr(A, f"snd_ump_{kind}_info_malloc")(C.byref(p)), "malloc")
        for k, v in values.items():
            getattr(A, f"snd_ump_{kind}_info_set_{k}")(p, v.encode() if isinstance(v, str) else C.c_uint(v))
        return p

    need(A.snd_seq_create_ump_endpoint(seq, info("endpoint", name=args.name, protocol_caps=0x300, protocol=0x200, num_blocks=1), 1), "endpoint")
    need(A.snd_seq_create_ump_block(seq, 0, info("block", name="Keys", direction=3, first_group=0, num_groups=1, active=1)), "block")



def legacy(word):
    """A MIDI 1.0 word as the sequencer event a USB keyboard sends"""
    status, ch, d1, d2 = word >> 20 & 15, word >> 16 & 15, word >> 8 & 127, word & 127
    kind = {8: 7, 9: 6, 10: 8, 11: 10, 13: 12, 14: 13}[status]
    if kind in (6, 7, 8):
        data = struct.pack("5B7x", ch, d1, d2, 0, 0)
    else:
        data = struct.pack("B3xIi", ch, d1 if kind == 10 else 0, d2 if kind == 10 else d1 if kind == 12 else (d2 << 7 | d1) - 8192)
    return struct.pack("4B8x4B", kind, 0, 0, 253, 0, port, 254, 253) + data


print(json.dumps({"ready": True}), flush=True)

for line in sys.stdin:
    t0 = time.monotonic()
    events = json.loads(line)
    for at, *words in events:
        time.sleep(max(0.0, t0 + at - time.monotonic()))
        if args.midi1:
            ev = legacy(words[0])
            need(A.snd_seq_event_output_direct(seq, C.create_string_buffer(ev, len(ev))), "send")
            continue
        words = (words + [0, 0, 0])[:4]
        # flags 1 << 5 = UMP, queue 253 = direct, to the subscribers (254:253)
        ev = struct.pack("4B8x4B4I", 0, 1 << 5, 0, 253, 0, port, 254, 253, *words)
        need(A.snd_seq_ump_event_output_direct(seq, C.create_string_buffer(ev, len(ev))), "send")
    print(json.dumps({"played": len(events)}), flush=True)
