#!/usr/bin/env python3
"""Stand-in for pw-record in the suite (UNIDAW_CAPTURE_CMD): fake_capture.py
<source.wav> <target.wav>. Writes the source (s24 stereo) as a "running
capture" to target — header with size 0 like a writer that is not
finished yet — and waits for the signal. dawd repairs the header on
stop (repairWavHeader); if the source is missing, the program ends at once
with a message (the path "capture ended by itself"). If <source>.crash
lies next to it, it ends once after writing with a message (like
pw-record on a PipeWire restart) and deletes the marker — dawd starts it
again (reconnect). If <source>.slow lies next to it, it comes up only after
1 s, like a program start under load."""
import os
import signal
import struct
import sys
import time

src, dest = sys.argv[1], sys.argv[2]
signal.signal(signal.SIGINT, lambda *_: sys.exit(0))

if os.path.exists(src + ".slow"):
    time.sleep(1)

if not os.path.exists(src):
    print(f"no source: {src}", file=sys.stderr)
    sys.exit(1)

with open(src, "rb") as f:
    data = f.read()
pos = data.index(b"data") + 8
fmt = data[data.index(b"fmt ") + 8:]
channels, rate = struct.unpack("<HI", fmt[2:8])
block = struct.unpack("<H", fmt[12:14])[0]

with open(dest, "wb") as out:
    out.write(b"RIFF" + struct.pack("<I", 0) + b"WAVE")
    out.write(b"fmt " + struct.pack("<IHHIIHH", 16, 1, channels, rate, rate * block, block, block * 8 // channels))
    out.write(b"data" + struct.pack("<I", 0))
    out.write(data[pos:])
    out.flush()
    if os.path.exists(src + ".crash"):
        os.remove(src + ".crash")
        print("remote error: id=0 seq:126 res:-32 (Broken pipe): connection error", file=sys.stderr)
        sys.exit(1)
    while True:
        time.sleep(0.05)
