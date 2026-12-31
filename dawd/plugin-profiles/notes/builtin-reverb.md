Reverb — unidaw's basic algorithmic reverb (room size, damping, width, freeze).

- Starts with Dry Level and Wet Level both at 0 dB. As an insert that adds the full reverb on top of the dry signal; as a send effect (Routing: own module to Main, "+ send" from the tracks) set Dry Level to -INF (text "-INF dB").
- Room Size (1–11) is the main knob: measured tail 0.3 s at 1 to 3.5 s at 11, larger rooms also darker and wider. Damping shortens the tail a little; Width 0 % = mono reverb.
- Freeze On holds the current tail and takes in no new signal — an effect, not a setting for mixing.

Field tests:
- real is the displayed number: Damping real 60 = 60 % (an agent set real 0.6 and got 0.6 %).
