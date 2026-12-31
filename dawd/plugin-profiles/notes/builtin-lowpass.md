Low Pass — unidaw's simple filter: low pass or high pass with one Frequency knob.

- Frequency starts at 4000 Hz: inserted as it is, it already darkens the sound. Set Frequency first (22000 Hz = open).
- High pass is a setting: setParameter {plugin, settings: {Mode: "highpass"}} — then Frequency cuts everything below it.
- For a filter that opens over time automate Frequency (setAutomation); for resonance or movement on the beat use Prowl.
