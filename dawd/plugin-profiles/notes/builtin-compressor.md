Compressor — unidaw's basic compressor (threshold, ratio, attack, release, makeup).

- Defaults are gentle: Threshold -6 dB, Ratio 2:1, Attack 100 ms (slow — hits pass through), Release 100 ms. Lower Threshold to make it work (-20 to -30 dB on a mix bus or a loud track).
- Ratio runs backwards on the normalized 0..1 (0 = INF:1, 1 = 1.05:1) — set it by real or text ("4"), not by value.
- Attack, Ratio and Release only act once the signal is above Threshold. A short Attack (a few ms) catches hits, a long one keeps the punch.
- Output gain (-10 to +24 dB) is the makeup gain; compare with analyze or compareReference afterwards.
- Sidechain gain only matters with a key in its second input (Routing: sidechain); for ducking LSP Sidechain Compressor gives more control.
