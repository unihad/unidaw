# Live audio: unidaw over JACK (pipewire-jack)

The default is ALSA via the PipeWire ALSA plugin. There the plugin buffers once
more before PipeWire, and unidaw runs with 512 × 4 frames. For live monitoring
(guitar through plugins) unidaw instead runs as a JACK client in the PipeWire graph.

Measured on the RME Fireface UC, 48 kHz, passing through input → app → output
(cable loopback) with the measuring clients from `~/dev/fireface-uc/test/` (`latency.c` via
the ALSA plugin, `jack_latency.c` via JACK), which mimic dawd's buffers. An
own delay of the engine (input monitoring, plugin latency) comes on top
and is not measured:

| Path | Pass-through |
| --- | --- |
| ALSA plugin, unidaw default 512 × 4 | 69 ms |
| ALSA plugin, 64 × 2, quantum 64 | 11.7 ms |
| **JACK, quantum 64** | **8.65 ms**, fixed, 0 xruns even under full load |
| JACK, quantum 32 | 7.5 ms, occasional xruns under load |

## Requirements

- Packages `pipewire-jack` (PipeWire's libjack) and for building `libjack-jackd2-dev`.
  CMake only switches on `JUCE_JACK` if `jack/jack.h` is found; JUCE loads
  libjack only at runtime.
- Fireface UC: WirePlumber rule `51-fireface-uc-sync.conf` from `~/dev/fireface-uc/pipewire`
  (input and output clocked in sync).
- PipeWire's audio thread needs real time (`chrt -p` on `data-loop.0` of the
  pipewire process: `SCHED_RR`/`SCHED_FIFO`, not `SCHED_OTHER`). After quick
  restarts of the PipeWire stack it once did not come (rtkit) – then
  `systemctl --user restart pipewire`.

## Start

```
UNIDAW_AUDIO=jack PIPEWIRE_LATENCY=64/48000 PIPEWIRE_RATE=1/48000 pw-jack dawd/build/unidaw_artefacts/Release/unidaw --port 7400 ...
```

- `PIPEWIRE_LATENCY` requests 64 frames, `PIPEWIRE_RATE` 48 kHz – both only while unidaw
  runs, and only as a request. **Not `PIPEWIRE_QUANTUM`**: that forces block *and rate* for
  the JACK client; if the rate of the graph then changed (song rate, `clock.force-rate`), the
  audio arrived scrambled at the Fireface UC (measured 2026-10-17). At start unidaw under
  `PIPEWIRE_LATENCY` still reports the idle quantum (e.g. block 1024), but then runs with 64.
- Permanently as a user service: `~/dev/fireface-uc/systemd/unidaw-7400.service`.
- **Audio workers:** Tracktion spreads the computation over worker threads (one per CPU). On
  Linux they failed at `SCHED_RR 99` (RLIMIT_RTPRIO 95) and ran without real time → under
  CPU load ~5 ms dropouts (about 1/min at load 7). Patch
  `dawd/patches/tracktion-linux-worker-priority.patch` + `TRACKTION_RT_PRIORITY=10` (unidaw sets
  it itself, can be overridden): workers with `SCHED_FIFO 10`, below the PipeWire daemon (20).
  Higher is harmful: with 80 the partly spinning workers pushed out the daemon (37 ms
  standstill). Measured under 16 load processes: before 2 dropouts in 75 s, after 0 in 100 s.
- Output: JACK client `UNIDAW_JACK_OUT`, default „Fireface UC Output 1/2“ (the older name
  „Fireface UC Ausgang 1/2“ still counts).
  Input: `UNIDAW_JACK_IN`, default the raw channels of the UC („Fireface UC Mac (…)
  Multichannel“), channel 1/2 of them. If a name is missing, unidaw takes the first one found.
- The rate comes from PipeWire (48 kHz), unidaw follows it.
- The device setup stays in memory (`DawdPropertyStorage`), never in the
  `Settings.xml` of the `--config` folder: a JACK setup stored there made a
  unidaw instance without JACK start without an audio device. Every start without
  `UNIDAW_AUDIO=jack` cleans up leftovers (test `audio_api_flow`).
- ALSA without a reachable PipeWire (e.g. `PIPEWIRE_REMOTE` pointing into
  nothing): JUCE falls back to raw `hw:` devices (HDMI, analog out) and opens
  them blocking. If PipeWire takes the card back between scan and open, the
  start hangs before the HTTP server answers (2 of ~300 starts while another
  stream played, 2026-12-05). So test instances on the ALSA path keep
  PipeWire reachable; only the JACK start of `audio_api_flow` points
  `PIPEWIRE_REMOTE` into nothing.
- unidaw itself adds no block during input monitoring (measured purely digitally over
  JACK: exactly 1 quantum, and that is the loop measuring client → unidaw → measuring client).

## Rate, buffer, bit depth (audioSettings, button „Audio“ in the header)

- **Buffer** (32…1024 frames, „Default“ = `PIPEWIRE_LATENCY` of the start) applies to unidaw
  on this machine, stored in `audio.json` in the `--config` folder.
- **Song rate** (device, 44.1/48/88.2/96/192 kHz) and **recording bit depth** (16/24/32 float)
  belong to the song (`tree.json`); on open unidaw switches the device.
- Under JACK unidaw sets `clock.force-rate` or `clock.force-quantum` in PipeWire for this
  (applies to all programs while unidaw runs) and reopens its JACK device. When the song is
  closed or unidaw quits, unidaw releases the settings again. Other JACK clients that read
  rate/block only at start (also a second unidaw) do not notice the change.
- The Fireface UC really switches since the driver has 18 channels at every rate
  (fireface-uc 8e4cf72); before, it stayed at 48 kHz and PipeWire resampled.
  `clock.allowed-rates` stays at the default `[ 48000 ]` – otherwise the graph follows
  other programs when idle (e.g. Spotify at 44.1 kHz).

## Audio interface (Settings → Audio, Output and Input)

- **Output** and **Input** choose the device unidaw plays through and records from
  (`audioSettings {outputDevice, inputDevice}`, input "" = none). unidaw reopens its device,
  the engine builds its inputs and outputs for it (track inputs, routing rows "In: …",
  input level). Like the buffer it applies to unidaw on this computer, not to the song.
- Under JACK an audio input carries the name of its device ("In: TASCAM DR Series Pro"). Only
  the display: the engine names it after the ports ("capture_AUX 0 + 1") and derives the ID
  from that name, and songs keep both — so older songs keep their input.
- Under JACK the devices are the PipeWire nodes of class Audio/Sink (outputs) and
  Audio/Source (inputs), by their description (e.g. "Fireface UC Output 1/2", the internal
  card "… Analog Stereo"). JACK lists every client with ports (players, unidaw itself);
  unidaw keeps only those found by `pw-dump`. The list is scanned on every read, so a
  device plugged in later shows up when the settings open again. A device that PipeWire
  offers only as an output (card profile without input) is missing under Input: choose a
  duplex profile for the card in the system sound settings.
- **The chosen device disappears** (unplugged, card profile changed) under JACK: playback runs
  on without sound. `audioSettings` names it in `missing` (`{kind, name, back, hint}`) and
  leaves it out of the list; the settings show "… (not connected)" with a line that says what
  to do. Choosing another device brings the sound back. When the device returns, PipeWire
  does not link it again: choose it once more. If only the input is gone, the output keeps
  playing, also across a change of the song rate and at the next start.
- Under ALSA the list is JUCE's list of ALSA PCM devices from the start of unidaw; a device
  that disappears is not noticed there.
- The choice is kept per audio API in `audio.json` (`devices.jack`/`devices.alsa`) and wins
  over `UNIDAW_JACK_OUT`/`UNIDAW_JACK_IN` and the system default at the next start — if the
  device is there; otherwise unidaw starts with the default and logs
  `[audio] chosen output device not found`, the choice stays saved.
- Only the first two channels of a device are used (one stereo pair in, one out).
