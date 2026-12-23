Delay — unidaw's basic delay (time, feedback, mix).

- The delay time is the setting Length in ms (1–2000, default 150), not a parameter and not tempo-synced: setParameter {plugin, settings: {Length: 375}}. For the beat compute it from the tempo: 60000 / BPM = one quarter (120 BPM → 500 ms, an eighth 250 ms).
- Feedback (-30 to 0 dB, default -6 dB) sets how long the repeats ring: measured tail +3.4 s from -30 to 0 dB; at 0 dB the repeats hardly fade.
- Mix proportion (default 30 % wet) blends dry and echo; as a send effect put it at 100 % wet.
- For filtered, wobbling tape echoes use MDA DubDelay; for more delay controls Surge XT Effects (FX Type Delay).
