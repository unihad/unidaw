# Limits of unidaw

Raises one quantity after the other until playing drops out or the program
gets too slow. The results are in `docs/limits.md`.

Needs Linux with PipeWire (`pipewire`, a private server is started,
`pw-profiler`, `pw-jack`), systemd user scopes, a Release build, and for
`ui.py` Node with playwright (`bash tests/check_browser.sh`).

```
export UNIDAW_LIMITS_DIR=~/.cache/unidaw-limits   # default: raw data, logs, generated projects
cd bench/limits
python3 series.py [name ...]     # tracks, clips, notes, buffers, routing, song tree, undo, render, record, API
python3 mix.py [hard] [songs] [own]   # what is refused; realistic songs; all own plugins at once
python3 ui.py [name ...]         # the Flow UI in headless Chromium
python3 analysis.py [minutes]    # analyses and AI jobs by length of the file
python3 plugins.py [all | name part]   # our own ones, every one (several hours), or some
python3 modules.py               # every usual action by number of modules
python3 polls.py [groups | sidechains]   # dropouts while long commands run (always measures; exit 1 on a dropout)
```

Every script goes on where it stopped: a size that has a row in
`data/<series>.jsonl` is left out. To measure again, delete its rows.

How it measures (`rig.py`):

- One fresh unidaw per size on its own port with its own config folder, in a
  systemd scope with a memory limit; CPU and RAM are read from its cgroup, so
  plugin hosts count too.
- Sound goes to a private PipeWire server with a null sink: nothing is heard,
  and other programs do not change the buffer size (512 samples at 48 kHz).
- `pw-profiler` gives the time of every audio cycle in percent of the buffer
  and the dropouts. A limit counts when a second window drops out too.
- The load also depends on how long the instance has been running when the window
  starts. To compare two builds, let both run for 20 s first.
- It waits until the machine is quiet. A watchdog ends the instance if audio
  threads block the machine.
- Large songs are made by copying one track with its plugins in the project
  file (`clone.py`): adding hundreds of modules through the API takes minutes.
- `ui.py`: `zoomStepMs` is the stretched picture of a zoom step, `zoomSharpMs`
  the time after it until the timeline is drawn sharp (150 ms of waiting
  included). `openNotesMs` starts after that; without the wait the drawing
  runs while the MIDI editor opens and counts there.
