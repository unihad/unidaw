#!/usr/bin/env python3
"""Mackie Control simulator: a virtual MCU for trying unidaw without a device.

Opens an ALSA sequencer port "unidaw Mackie Sim" (input and output) and
serves a control page at http://127.0.0.1:7480/ — 8 channel strips with the
display text, V-Pot ring, Rec/Solo/Mute/Select LEDs and a fader, the master
fader, the transport, assignment (Pan, Send, Plug-in) and cursor buttons.
In unidaw choose "unidaw Mackie Sim" under
"Mackie in" in the settings (gear button). What unidaw sends back
(track names, fader positions, pan rings, LEDs) shows on the page; the
faders, the V-Pots (mouse wheel or the buttons) and the buttons send the MCU
messages a device sends.

    python3 tools/mackie_sim.py                 # own port, page on 7480
    python3 tools/mackie_sim.py --extenders 1   # plus an extender (XT)
    python3 tools/mackie_sim.py --http 7481
    python3 tools/mackie_sim.py --port 14:0     # through the Midi Through loopback

--extenders n (0..3) adds n extenders (Mackie Control XT) with their own
port each, "unidaw Mackie Sim XT 1" ..., 8 strips and a display each, on the
same page; in unidaw set "Extenders" and choose the port under "XT k in".

--port connects to an existing port instead (both directions); on a loopback
the simulator drops the echo of each message it sent itself. A loopback is
one port, and unidaw gives a port to one device: with extenders only one
device of the simulator is on it at a time (at the start the MCU), POST
/attach {xt} switches (xt 0 = the MCU).

The page uses a small JSON API that a test can drive as well: GET /state,
POST /press {button, channel?, xt?}, /fader {channel, value?, touch?, xt?}
(channel 9 = master fader of the MCU), /vpot {channel, steps, xt?}, /ready
{xt?}, /attach {xt?}. Without xt it is the MCU. Needs libasound (alsa-lib)
and /dev/snd/seq, no other package. Ends with Ctrl+C or SIGTERM (exit 0).
"""
import argparse
import ctypes
import ctypes.util
import errno
import json
import select
import signal
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# Button notes of the MCU (note on, velocity 0x7f = press / LED on)
CHANNEL_BUTTONS = {"rec": 0x00, "solo": 0x08, "mute": 0x10, "select": 0x18}
TRANSPORT = {"rewind": 0x5B, "forward": 0x5C, "stop": 0x5D, "play": 0x5E, "record": 0x5F}
# Assignment (what the V-Pots set) and cursor buttons, MCU only
ASSIGN = {"track": 0x28, "send": 0x29, "pan": 0x2A, "plugin": 0x2B}
CURSOR = {"up": 0x60, "down": 0x61, "left": 0x62, "right": 0x63}
TOUCH = 0x68                 # fader touch, notes 0x68..0x70 (0x70 = master)
VPOT_CC = 0x10               # V-Pot turn, CC 0x10..0x17 (bit 6 = counter-clockwise)
RING_CC = 0x30               # V-Pot ring, CC 0x30..0x37 from the host
ASSIGN_CC = (0x4B, 0x4A)     # assignment display, left and right character
ECHO_SEC = 1.5               # an echo on a loopback comes back within this
MCU_ID, XT_ID = 0x14, 0x15   # device id in the sysex of the MCU and of an extender
MAX_EXTENDERS = 3
INPUT_POOL = 2000             # events the kernel keeps for the reader (its maximum)
DISPLAY_WRITES = 8           # display sysex kept per device for GET /state


def device_ready(dev_id):
    return bytes([0xF0, 0x00, 0x00, 0x66, dev_id, 0x01, 0xF7])


class _Event(ctypes.Structure):   # snd_seq_event_t, 28 bytes; data is decoded by snd_midi_event
    _fields_ = [("type", ctypes.c_ubyte), ("flags", ctypes.c_ubyte), ("tag", ctypes.c_ubyte),
                ("queue", ctypes.c_ubyte), ("time", ctypes.c_uint * 2),
                ("source", ctypes.c_ubyte * 2), ("dest", ctypes.c_ubyte * 2), ("data", ctypes.c_ubyte * 12)]


class _PollFd(ctypes.Structure):
    _fields_ = [("fd", ctypes.c_int), ("events", ctypes.c_short), ("revents", ctypes.c_short)]


assert ctypes.sizeof(_Event) == 28

QUEUE_DIRECT, ADDRESS_SUBSCRIBERS, ADDRESS_UNKNOWN = 253, 254, 253
EV_NONE = 255


class AlsaPort:
    """One duplex sequencer port; raw MIDI bytes in and out via snd_midi_event."""

    def __init__(self, name, connect=None):
        self.lib = ctypes.CDLL(ctypes.util.find_library("asound") or "libasound.so.2")
        self.lock = threading.Lock()
        self.seq = ctypes.c_void_p()
        # SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK: the reader polls, the sender never blocks it
        if self.lib.snd_seq_open(ctypes.byref(self.seq), b"default", 3, 1) < 0:
            raise OSError("cannot open the ALSA sequencer (/dev/snd/seq)")
        self.lib.snd_seq_set_client_name(self.seq, name.encode())
        # The kernel keeps 200 events per client by default; unidaw starts the
        # device with about as many (LEDs, display, faders). A reader that runs
        # late under load would lose the last ones, the track names among them:
        # take the largest pool, and count what is lost anyway (overruns)
        self.lib.snd_seq_set_client_pool_input(self.seq, INPUT_POOL)
        self.overruns = 0
        # caps READ | WRITE | DUPLEX | SUBS_READ | SUBS_WRITE, type MIDI_GENERIC | APPLICATION
        self.port = self.lib.snd_seq_create_simple_port(self.seq, name.encode(), 1 | 2 | 0x10 | 0x20 | 0x40,
                                                        (1 << 1) | (1 << 20))
        if self.port < 0:
            raise OSError("cannot create a sequencer port")
        self.client = self.lib.snd_seq_client_id(self.seq)
        if connect:
            c, p = connect
            if self.lib.snd_seq_connect_to(self.seq, self.port, c, p) < 0 \
                    or self.lib.snd_seq_connect_from(self.seq, self.port, c, p) < 0:
                raise OSError("cannot connect to %d:%d" % connect)
        self.dec, self.enc = ctypes.c_void_p(), ctypes.c_void_p()
        self.lib.snd_midi_event_new(1024, ctypes.byref(self.dec))
        self.lib.snd_midi_event_new(1024, ctypes.byref(self.enc))
        self.lib.snd_midi_event_no_status(self.dec, 1)   # full status byte on every message
        self.lib.snd_seq_event_input.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.POINTER(_Event))]
        n = self.lib.snd_seq_poll_descriptors_count(self.seq, select.POLLIN)
        fds = (_PollFd * n)()
        self.lib.snd_seq_poll_descriptors(self.seq, fds, n, select.POLLIN)
        self.fds = [f.fd for f in fds]
        self.sysex = None   # sysex being joined
        self.own = lambda msg: False   # is this the echo of a message we sent (Link)?
        self.broken = 0     # sysex cut off by another message, pieces without a start

    def send(self, data):
        buf = ctypes.create_string_buffer(bytes(data), len(data))
        with self.lock:
            self.lib.snd_midi_event_reset_encode(self.enc)
            ev = _Event()
            ev.type = EV_NONE
            done = self.lib.snd_midi_event_encode(self.enc, buf, len(data), ctypes.byref(ev))
            if done < len(data) or ev.type == EV_NONE:
                raise ValueError("not one complete MIDI message: " + bytes(data).hex(" "))
            ev.queue = QUEUE_DIRECT
            ev.source[1] = self.port
            ev.dest[0], ev.dest[1] = ADDRESS_SUBSCRIBERS, ADDRESS_UNKNOWN
            if self.lib.snd_seq_event_output_direct(self.seq, ctypes.byref(ev)) < 0:
                raise OSError("sending failed")

    def read(self, timeout):
        """Messages that arrived within timeout seconds, as bytes."""
        poller = select.poll()
        for fd in self.fds:
            poller.register(fd, select.POLLIN)
        if not poller.poll(int(timeout * 1000)):
            return []
        out = []
        buf = ctypes.create_string_buffer(1024)
        with self.lock:
            while True:
                evp = ctypes.POINTER(_Event)()
                r = self.lib.snd_seq_event_input(self.seq, ctypes.byref(evp))
                if r == -errno.ENOSPC:   # the input pool ran over: events are lost
                    self.overruns += 1
                    continue
                if r < 0 or not evp:
                    break
                n = self.lib.snd_midi_event_decode(self.dec, buf, 1024, evp)
                if n > 0:
                    self._take(buf.raw[:n], out)
                if self.lib.snd_seq_event_input_pending(self.seq, 0) <= 0:
                    break
        return out

    def _take(self, data, out):
        # A sysex can arrive in several events (6 bytes each from a UMP
        # client like unidaw): join them up to F7. Any other status byte ends
        # an open sysex (MIDI 1.0); one sender never puts one in the middle
        # of its sysex, so that and a piece without its start count as
        # broken (two senders on the port). On a loopback the simulator is the
        # second sender: the echo of its own message leaves the sysex open
        if self.sysex is not None and 0x80 <= data[0] < 0xF0 and self.own(data):
            out.append(data)
            return
        if data[0] == 0xF0 or (self.sysex is not None and 0x80 <= data[0] < 0xF7):
            if self.sysex is not None:
                self.broken += 1
            self.sysex = bytearray() if data[0] == 0xF0 else None
        if self.sysex is not None and data[0] < 0xF8:
            self.sysex += data
            if data[-1] == 0xF7:
                out.append(bytes(self.sysex))
                self.sysex = None
        elif data[0] < 0x80 or data[0] == 0xF7:
            self.broken += 1
        else:
            out.append(data)

    def close(self):
        self.lib.snd_seq_close(self.seq)


def _canon(msg):
    # note on with velocity 0 or 1 and note off are the same "off" (the ALSA
    # path can turn velocity 0 into 1 or into a note off)
    if len(msg) == 3 and msg[0] & 0xF0 in (0x80, 0x90) and (msg[0] & 0xF0 == 0x80 or msg[2] <= 1):
        return bytes([0x80 | (msg[0] & 0x0F), msg[1], 0])
    return bytes(msg)


class Link:
    """A port and its echo filter (on a loopback each sent message comes back once)."""

    def __init__(self, port, echo_filter):
        self.port = port
        self.echo_filter = echo_filter
        self.lock = threading.Lock()
        self.sent = []                  # (time, canonical message)
        self.echoes = 0
        port.own = self.sent_by_us

    def sent_by_us(self, msg):
        with self.lock:
            now, c = time.monotonic(), _canon(msg)
            return any(t > now - ECHO_SEC and m == c for t, m in self.sent)

    def send(self, msg):
        if self.echo_filter:
            with self.lock:
                self.sent.append((time.monotonic(), _canon(msg)))
        self.port.send(msg)

    def is_echo(self, msg):
        if not self.echo_filter:
            return False
        with self.lock:
            now = time.monotonic()
            self.sent = [s for s in self.sent if now - s[0] < ECHO_SEC]
            c = _canon(msg)
            for i, s in enumerate(self.sent):
                if s[1] == c:
                    del self.sent[i]    # one sent message comes back once
                    self.echoes += 1
                    return True
        return False


class Device:
    """One surface: the MCU (xt 0, master fader and transport) or extender xt
    (8 strips). Holds what the host has sent to it, and sends what it does."""

    def __init__(self, sim, xt):
        self.sim = sim
        self.xt = xt
        self.label = "MCU" if xt == 0 else f"XT {xt}"
        self.dev_id = MCU_ID if xt == 0 else XT_ID
        self.link = None
        self.lock = threading.Lock()
        self.display = bytearray(b" " * 112)   # 2 rows of 56 characters
        self.faders = [0] * 9                  # 14 bit, 8 channels + master (MCU only)
        self.rings = [0] * 8                   # last ring value (CC 0x30+n)
        self.leds = {}                         # note -> velocity
        self.assignment = [" ", " "]           # two characters (MCU only)
        self.touched = set()
        self.received = self.out = 0
        self.last = ""
        self.writes = []                       # last display writes: what the host sent where

    def send(self, *msgs):
        if not self.sim.on_port(self):
            raise ValueError(f"the {self.label} is not on the port {self.sim.where}: POST /attach first")
        for m in msgs:
            with self.lock:
                self.out += 1
            self.link.send(m)
            if len(msgs) > 1:
                time.sleep(0.02)

    def receive(self, msg):
        with self.lock:
            self.received += 1
            self.last = msg.hex(" ")
            st = msg[0]
            if st == 0xF0 and msg[1:6] == bytes([0x00, 0x00, 0x66, self.dev_id, 0x12]) and len(msg) > 7:
                off, text = msg[6], msg[7:-1]
                self.writes = self.writes[-(DISPLAY_WRITES - 1):] + [{"offset": off, "text": text.decode("latin-1")}]
                for i, ch in enumerate(text):
                    if off + i < len(self.display):
                        self.display[off + i] = ch if 0x20 <= ch < 0x7F else 0x20
            elif st & 0xF0 in (0x80, 0x90) and len(msg) == 3:
                self.leds[msg[1]] = 0 if st & 0xF0 == 0x80 else msg[2]
            elif st & 0xF0 == 0xE0 and len(msg) == 3:
                ch = st & 0x0F
                if ch < self.channels() and ch not in self.touched:   # a touched motor fader stays in the hand
                    self.faders[ch] = msg[1] | (msg[2] << 7)
            elif st == 0xB0 and len(msg) == 3 and RING_CC <= msg[1] < RING_CC + 8:
                self.rings[msg[1] - RING_CC] = msg[2]
            elif st == 0xB0 and len(msg) == 3 and msg[1] in ASSIGN_CC:
                c = msg[2] & 0x3F              # 1..26 = letters, the rest like ASCII
                self.assignment[ASSIGN_CC.index(msg[1])] = chr(c + 0x40 if c < 0x20 else c)

    def channels(self):
        return 9 if self.xt == 0 else 8   # fader channels, 9 = master

    def led(self, note):
        v = self.leds.get(note, 0)
        return "on" if v == 0x7F else ("flash" if v == 0x01 else "off")

    def snapshot(self):
        with self.lock:
            rows = [self.display[:56].decode("ascii"), self.display[56:].decode("ascii")]
            chans = []
            for n in range(8):
                ring = self.rings[n]
                chans.append({
                    "channel": n + 1,
                    "name": rows[0][n * 7:n * 7 + 6].strip(),
                    "label": rows[1][n * 7:n * 7 + 6].strip(),
                    "fader": self.faders[n],
                    "ring": ring & 0x0F,
                    "ringMode": (ring >> 4) & 0x03,
                    **{k: self.led(v + n) for k, v in CHANNEL_BUTTONS.items()},
                })
            p = self.link.port
            out = {"port": f"{p.client}:{p.port}", "display": rows, "channels": chans,
                   "received": self.received, "sent": self.out, "last": self.last,
                   "displayWrites": list(self.writes)}
            if self.xt == 0:
                out["master"] = self.faders[8]
                out["transport"] = {k: self.led(v) for k, v in TRANSPORT.items()}
                out["assign"] = {k: self.led(v) for k, v in ASSIGN.items()}
                out["assignment"] = "".join(self.assignment)
            else:
                out["xt"] = self.xt
            return out

    # Actions of the device
    def press(self, button, channel=None):
        single = {**TRANSPORT, **ASSIGN, **CURSOR}
        if button in single and self.xt == 0:
            note = single[button]
        elif button in CHANNEL_BUTTONS and isinstance(channel, int) and 1 <= channel <= 8:
            note = CHANNEL_BUTTONS[button] + channel - 1
        elif self.xt == 0:
            raise ValueError("button must be one of %s, or %s with channel 1..8"
                             % (", ".join(single), ", ".join(CHANNEL_BUTTONS)))
        else:
            raise ValueError("button must be one of %s with channel 1..8 (an extender has no transport)"
                             % ", ".join(CHANNEL_BUTTONS))
        self.send(bytes([0x90, note, 0x7F]), bytes([0x90, note, 0x00]))

    def fader(self, channel, value=None, touch=None):
        if not isinstance(channel, int) or not 1 <= channel <= self.channels():
            raise ValueError("channel must be 1..9 (9 = master)" if self.xt == 0
                             else "channel must be 1..8 (an extender has no master fader)")
        if value is not None and (not isinstance(value, int) or not 0 <= value <= 0x3FFF):
            raise ValueError("value must be 0..16383")
        ch = channel - 1
        if touch is True:
            with self.lock:
                self.touched.add(ch)
            self.send(bytes([0x90, TOUCH + ch, 0x7F]))
        if value is not None:
            with self.lock:
                self.faders[ch] = value
            self.send(bytes([0xE0 | ch, value & 0x7F, value >> 7]))
        if touch is False:
            self.send(bytes([0x90, TOUCH + ch, 0x00]))
            with self.lock:
                self.touched.discard(ch)

    def vpot(self, channel, steps):
        if not isinstance(channel, int) or not 1 <= channel <= 8:
            raise ValueError("channel must be 1..8")
        if not isinstance(steps, int) or steps == 0 or abs(steps) > 15:
            raise ValueError("steps must be -15..15, not 0")
        self.send(bytes([0xB0, VPOT_CC + channel - 1, steps if steps > 0 else 0x40 | -steps]))

    def ready(self):
        self.send(device_ready(self.dev_id))


class Sim:
    """The MCU and its extenders. Own ports: one per device. --port: all on
    that one port, only the attached device sends and receives."""

    def __init__(self, name, connect, extenders):
        self.devices = [Device(self, xt) for xt in range(extenders + 1)]
        self.lock = threading.Lock()
        self.links = []
        if connect:
            self.where = "%d:%d" % connect
            link = Link(AlsaPort(name, connect), echo_filter=True)
            self.links.append(link)
            for d in self.devices:
                d.link = link
            self.attached = self.devices[0]
        else:
            self.where = None
            self.attached = None
            try:
                for d in self.devices:
                    d.port_name = name if d.xt == 0 else f"{name} XT {d.xt}"
                    d.link = Link(AlsaPort(d.port_name), echo_filter=False)
                    self.links.append(d.link)
            except OSError:
                self.close()
                raise

    def on_port(self, dev):
        with self.lock:
            return self.attached is None or self.attached is dev

    def device(self, xt):
        if xt is None or xt == 0:
            return self.devices[0]
        n = len(self.devices) - 1
        if not isinstance(xt, int) or isinstance(xt, bool) or not 1 <= xt <= n:
            raise ValueError("no extender: start the simulator with --extenders 1..%d" % MAX_EXTENDERS if n == 0
                             else "xt must be 0..%d (0 = the MCU)" % n)
        return self.devices[xt]

    def attach(self, xt):
        dev = self.device(xt)
        if self.where is None:
            raise ValueError("attach needs --port: without it each device has its own port")
        with self.lock:
            self.attached = dev

    def receive(self, link, msg):
        if link.is_echo(msg):
            return
        with self.lock:
            dev = self.attached or next(d for d in self.devices if d.link is link)
        dev.receive(msg)

    def snapshot(self):
        out = {"ok": True, **self.devices[0].snapshot(),
               "extenders": [d.snapshot() for d in self.devices[1:]],
               "echoes": sum(link.echoes for link in self.links),
               "overruns": sum(link.port.overruns for link in self.links),
               "brokenSysex": sum(link.port.broken for link in self.links)}
        with self.lock:
            out["attached"] = None if self.attached is None else self.attached.xt
        return out

    def close(self):
        for link in self.links:
            link.port.close()


PAGE = """<!doctype html>
<html lang="en"><head><meta charset="utf-8"><title>Mackie Control simulator</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<style>
body{font:14px system-ui,sans-serif;background:#1d1f23;color:#ddd;margin:16px}
h1{font-size:16px;margin:0 0 4px}
h2{font-size:14px;margin:0 0 6px;display:flex;gap:10px;align-items:center}
#info{color:#999;margin-bottom:12px}
#units{display:flex;flex-wrap:wrap;gap:16px}
.unit{background:#24262b;border-radius:8px;padding:10px}
.unit.away{opacity:.45}
.lcd{font:15px monospace;background:#0b2f3a;color:#9fe8ff;padding:6px 10px;white-space:pre;display:inline-block;
  border-radius:4px;margin-bottom:12px}
.strips{display:flex;gap:8px}
.strip{background:#2a2d33;border-radius:6px;padding:8px;width:76px;display:flex;flex-direction:column;
  align-items:center;gap:6px}
.strip.master{justify-content:flex-end}
.name{font-weight:600;height:18px;overflow:hidden}
.ring{display:flex;gap:2px}
.ring i{width:4px;height:10px;background:#444;border-radius:1px}
.ring i.lit{background:#ffb347}
.vp{display:flex;gap:4px}
button{background:#3a3e46;color:#ddd;border:1px solid #555;border-radius:4px;padding:4px 8px;cursor:pointer}
button.on{background:#d33;color:#fff;border-color:#f66}
button.solo.on{background:#e6c200;color:#000}
button.sel.on{background:#2a8de0}
button.flash{outline:2px dashed #f66}
input[type=range]{writing-mode:vertical-lr;direction:rtl;height:180px}
.val{font:12px monospace;color:#aaa}
.transport{margin-top:12px;display:flex;gap:8px}
.transport button{padding:8px 14px}
.transport button.on{background:#2a2}
.transport .digits{margin:0}
.transport button[data-b=record].on{background:#d33}
</style></head><body>
<h1>Mackie Control simulator</h1>
<div id="info">connecting...</div>
<div id="units"></div>
<script>
const post = (path, body) => fetch(path, {method: "POST", headers: {"Content-Type": "application/json"},
  body: JSON.stringify(body || {})});
const units = document.getElementById("units");
const built = {};   // xt -> element of the device
function fader(parent, xt, n, title) {
  const f = document.createElement("input");
  f.type = "range"; f.min = 0; f.max = 16383; f.value = 0; f.title = title; f.className = "fader";
  f.onpointerdown = () => { f.dataset.held = "1"; post("/fader", {xt, channel: n, touch: true}); };
  f.oninput = () => post("/fader", {xt, channel: n, value: +f.value});
  const release = () => { if (f.dataset.held) { delete f.dataset.held; post("/fader", {xt, channel: n, touch: false}); } };
  f.onpointerup = release; f.onpointercancel = release; f.onblur = release;
  parent.appendChild(f);
  const v = document.createElement("div");
  v.className = "val"; parent.appendChild(v);
  return [f, v];
}
function build(xt, label, port) {
  const u = document.createElement("div");
  u.className = "unit"; u.id = xt ? "xt" + xt : "mcu";
  u.innerHTML = `<h2><span>${label}</span><span class="port"></span></h2><div class="lcd"></div><div class="strips"></div>`;
  if (port) {
    const a = document.createElement("button");
    a.className = "attach"; a.textContent = "Put on the port";
    a.title = "Only one device is on the loopback at a time";
    a.onclick = () => post("/attach", {xt}); u.querySelector("h2").appendChild(a);
  }
  const strips = u.querySelector(".strips");
  const ref = {el: u, strips: []};
  const dev = xt ? "Extender " + xt + " " : "";
  for (let n = 1; n <= 8; n++) {
    const s = document.createElement("div");
    s.className = "strip";
    s.innerHTML = `<div class="name"></div>
      <div class="ring" title="${dev}V-Pot ${n}: mouse wheel or the buttons">${"<i></i>".repeat(11)}</div>
      <div class="vp"><button data-v="-1" title="${dev}V-Pot ${n} left">&lsaquo;</button>
        <button data-v="1" title="${dev}V-Pot ${n} right">&rsaquo;</button></div>
      <button class="rec" data-b="rec">Rec</button><button class="solo" data-b="solo">Solo</button>
      <button class="mute" data-b="mute">Mute</button><button class="sel" data-b="select">Select</button>`;
    s.querySelectorAll("button[data-b]").forEach(b => b.onclick = () => post("/press", {xt, button: b.dataset.b, channel: n}));
    s.querySelectorAll("button[data-v]").forEach(b => b.onclick = () => post("/vpot", {xt, channel: n, steps: +b.dataset.v}));
    s.querySelector(".ring").onwheel = e => { e.preventDefault(); post("/vpot", {xt, channel: n, steps: e.deltaY < 0 ? 1 : -1}); };
    const [f, v] = fader(s, xt, n, dev + "Fader " + n);
    strips.appendChild(s);
    ref.strips.push({s, f, v});
  }
  if (!xt) {
    const m = document.createElement("div");
    m.className = "strip master";
    m.innerHTML = `<div class="name">Master</div>`;
    [ref.mf, ref.mv] = fader(m, 0, 9, "Master fader");
    strips.appendChild(m);
    const tr = document.createElement("div");
    tr.className = "transport";
    for (const [b, t] of [["rewind", "<<"], ["forward", ">>"], ["stop", "Stop"], ["play", "Play"], ["record", "Rec"]]) {
      const e = document.createElement("button");
      e.dataset.b = b; e.textContent = t; e.onclick = () => post("/press", {button: b});
      tr.appendChild(e);
    }
    u.appendChild(tr);
    const as = document.createElement("div");
    as.className = "transport assign";
    as.innerHTML = `<span class="lcd digits" title="Assignment display"></span>`;
    for (const [b, t, tip] of [["pan", "Pan", "V-Pots: pan"], ["send", "Send", "V-Pots: sends into one module"],
        ["plugin", "Plug-in", "V-Pots: parameters of a plugin of the selected track"], ["up", "\u2191", "Previous plugin"],
        ["down", "\u2193", "Next plugin"], ["left", "\u2190", "Previous parameters or send"], ["right", "\u2192", "Next parameters or send"]]) {
      const e = document.createElement("button");
      e.dataset.b = b; e.textContent = t; e.title = tip; e.onclick = () => post("/press", {button: b});
      as.appendChild(e);
    }
    u.appendChild(as);
    ref.as = as;
    ref.tr = tr;
  }
  const ready = document.createElement("button");
  ready.textContent = "Send device ready"; ready.title = "Asks unidaw to send the display, faders and LEDs again";
  ready.onclick = () => post("/ready", {xt});
  (ref.tr || u).appendChild(ready);
  units.appendChild(u);
  return ref;
}
const lit = (el, v) => { el.classList.toggle("on", v === "on"); el.classList.toggle("flash", v === "flash"); };
function show(ref, d, attached) {
  ref.el.querySelector(".port").textContent = "ALSA " + d.port + " - received " + d.received + ", sent " + d.sent;
  ref.el.querySelector(".lcd").textContent = d.display.join("\\n");
  ref.el.classList.toggle("away", attached !== null && attached !== (d.xt || 0));
  d.channels.forEach((c, i) => {
    const {s, f, v} = ref.strips[i];
    s.querySelector(".name").textContent = c.name;
    s.querySelectorAll(".ring i").forEach((x, k) => x.classList.toggle("lit", k + 1 === c.ring));
    for (const b of ["rec", "solo", "mute", "select"]) lit(s.querySelector(`[data-b=${b}]`), c[b]);
    if (!f.dataset.held) f.value = c.fader;
    v.textContent = c.fader;
  });
  if (ref.mf) {
    if (!ref.mf.dataset.held) ref.mf.value = d.master;
    ref.mv.textContent = d.master;
    ref.tr.querySelectorAll("button[data-b]").forEach(b => lit(b, d.transport[b.dataset.b]));
    ref.as.querySelector(".digits").textContent = d.assignment;
    ref.as.querySelectorAll("button[data-b]").forEach(b => lit(b, d.assign[b.dataset.b]));
  }
}
async function tick() {
  try {
    const s = await (await fetch("/state")).json();
    const port = s.attached !== null;
    built[0] = built[0] || build(0, "Mackie Control", port);
    for (const x of s.extenders) built[x.xt] = built[x.xt] || build(x.xt, "Extender (XT) " + x.xt, port);
    document.getElementById("info").textContent = (port ? "On the port: " + (s.attached ? "XT " + s.attached : "MCU") : "")
      + (s.echoes ? (port ? " - " : "") + "own echoes " + s.echoes : "");
    show(built[0], s, s.attached);
    for (const x of s.extenders) show(built[x.xt], x, s.attached);
  } catch (e) {
    document.getElementById("info").textContent = "simulator not reachable";
  }
  setTimeout(tick, 100);
}
tick();
</script></body></html>
"""


def make_handler(sim, http_port):
    hosts = {f"127.0.0.1:{http_port}", f"localhost:{http_port}"}

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def _reply(self, code, body, ctype="application/json"):
            data = body.encode() if isinstance(body, str) else json.dumps(body).encode()
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            if self.headers.get("Host") not in hosts:
                return self._reply(403, {"ok": False, "error": "host not allowed"})
            if self.path == "/":
                return self._reply(200, PAGE, "text/html; charset=utf-8")
            if self.path == "/state":
                return self._reply(200, sim.snapshot())
            self._reply(404, {"ok": False, "error": "not found"})

        def do_POST(self):
            # Only JSON from this page (a foreign page cannot send it without a preflight)
            if self.headers.get("Host") not in hosts or self.headers.get("Content-Type") != "application/json":
                return self._reply(403, {"ok": False, "error": "host or content type not allowed"})
            try:
                body = json.loads(self.rfile.read(int(self.headers.get("Content-Length") or 0)) or b"{}")
                if not isinstance(body, dict):
                    raise ValueError("body must be a JSON object")
                if self.path == "/attach":
                    sim.attach(body.get("xt"))
                    return self._reply(200, {"ok": True})
                actions = {"/press": lambda d: d.press(body.get("button"), body.get("channel")),
                           "/fader": lambda d: d.fader(body.get("channel"), body.get("value"), body.get("touch")),
                           "/vpot": lambda d: d.vpot(body.get("channel"), body.get("steps")),
                           "/ready": lambda d: d.ready()}
                if self.path not in actions:
                    return self._reply(404, {"ok": False, "error": "not found"})
                actions[self.path](sim.device(body.get("xt")))
            except (ValueError, OSError) as e:
                return self._reply(400, {"ok": False, "error": str(e)})
            self._reply(200, {"ok": True})

    return Handler


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--http", type=int, default=7480, help="port of the control page on 127.0.0.1 (default 7480)")
    ap.add_argument("--name", default="unidaw Mackie Sim", help="name of the ALSA port (default 'unidaw Mackie Sim')")
    ap.add_argument("--port", help="connect to this ALSA client:port instead (e.g. 14:0, Midi Through)")
    ap.add_argument("--extenders", type=int, default=0, choices=range(MAX_EXTENDERS + 1),
                    help="extenders (Mackie Control XT) next to the MCU, 8 strips each (default 0)")
    a = ap.parse_args()
    connect = tuple(int(x) for x in a.port.split(":")) if a.port else None
    try:
        sim = Sim(a.name, connect, a.extenders)
    except OSError as e:
        print(f"mackie_sim: {e}", file=sys.stderr)
        return 1
    try:
        server = ThreadingHTTPServer(("127.0.0.1", a.http), make_handler(sim, a.http))
    except OSError as e:
        print(f"mackie_sim: port {a.http}: {e}", file=sys.stderr)
        sim.close()
        return 1
    stop = threading.Event()
    signal.signal(signal.SIGTERM, lambda *_: stop.set())

    def reader(link):
        while not stop.is_set():
            for msg in link.port.read(0.1):
                sim.receive(link, msg)

    for link in sim.links:
        threading.Thread(target=reader, args=(link,), daemon=True).start()
    threading.Thread(target=server.serve_forever, daemon=True).start()
    if connect:
        where = f"connected to {a.port}"
        if a.extenders:
            where += f" (MCU on it; {a.extenders} extender(s), POST /attach switches)"
    else:
        where = ", ".join(f"{d.label} on MIDI port '{d.port_name}' ({d.link.port.client}:{d.link.port.port})"
                          for d in sim.devices)
    print(f"Mackie simulator: {where}, control page http://127.0.0.1:{a.http}/", flush=True)
    for d in sim.devices:
        if sim.on_port(d):
            d.ready()
    try:
        while not stop.wait(0.2):
            pass
    except KeyboardInterrupt:
        pass
    server.shutdown()
    sim.close()
    print("Mackie simulator: stopped", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
