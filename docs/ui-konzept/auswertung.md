
## 1920x1080: notches per area (UI ops with elements)

| Area | Ops | Notches | Share | ⌀ per op |
|---|---|---|---|---|
| dock | 306 | 13530 | 68 % | 44 |
| mixed | 92 | 4109 | 21 % | 45 |
| tl | 193 | 2159 | 11 % | 11 |
| tree | 209 | 132 | 1 % | 1 |
| pop | 85 | 27 | 0 % | 0 |
| top | 15 | 0 | 0 % | 0 |
| Total | 900 | 19957 | | |

### 1920x1080: groups (notches pro rata when an op has several groups)

| Group | Ops | Notches | Steps with group |
|---|---|---|---|
| Dock: plugin card (parameters, presets, samples) | 100 | 4500 | 61 of 266 |
| Dock: reference track buttons (Voice, Drums, Match, Tune) | 66 | 2273 | 38 of 266 |
| Dock: routing chain (choose plugin, + plugin) | 55 | 2200 | 37 of 266 |
| Dock: reference song buttons (Compare, Tempo, Key, Structure) | 60 | 1880 | 34 of 266 |
| Dock: Mixer | 30 | 1637 | 27 of 266 |
| Dock: load reference | 77 | 1306 | 46 of 266 |
| Timeline: clips and clip popover | 152 | 1136 | 36 of 266 |
| Dock: recipes | 36 | 988 | 22 of 266 |
| Timeline: zoom, ruler | 61 | 839 | 21 of 266 |
| Top bar (mode, play, undo, insert) | 60 | 776 | 55 of 266 |
| Timeline: Sections | 47 | 702 | 24 of 266 |
| Timeline: track header, new track | 49 | 568 | 45 of 266 |
| Dock: Piano-Roll | 23 | 421 | 15 of 266 |
| Dock: reference part buttons (Repeats, Layers, Classes …) | 9 | 292 | 8 of 266 |
| Dock: reference generated (To MIDI, Stems) | 17 | 185 | 13 of 266 |
| Tree (node, note, fork, terminate) | 213 | 148 | 157 of 266 |
| Timeline: automation, LFO | 13 | 64 | 9 of 266 |
| Analysis (track meter, export popover → Analyze) | 62 | 27 | 38 of 266 |
| Project dialog | 5 | 16 | 5 of 266 |
| Export popover | 54 | 0 | 38 of 266 |

### 1920x1080: pairs in the same working step (node) — top 25

| Group A | Group B | Steps | Transitions op→op |
|---|---|---|---|
| Top bar (mode, play, undo, insert) | Tree (node, note, fork, terminate) | 32 | 26 |
| Dock: load reference | Tree (node, note, fork, terminate) | 30 | 30 |
| Dock: plugin card (parameters, presets, samples) | Dock: routing chain (choose plugin, + plugin) | 30 | 27 |
| Analysis (track meter, export popover → Analyze) | Export popover | 28 | 18 |
| Dock: reference track buttons (Voice, Drums, Match, Tune) | Tree (node, note, fork, terminate) | 26 | 28 |
| Timeline: track header, new track | Top bar (mode, play, undo, insert) | 25 | 4 |
| Dock: load reference | Dock: reference track buttons (Voice, Drums, Match, Tune) | 25 | 7 |
| Timeline: track header, new track | Tree (node, note, fork, terminate) | 25 | 16 |
| Dock: load reference | Dock: reference song buttons (Compare, Tempo, Key, Structure) | 24 | 28 |
| Dock: load reference | Timeline: track header, new track | 24 | 5 |
| Dock: reference track buttons (Voice, Drums, Match, Tune) | Timeline: track header, new track | 24 | 9 |
| Dock: plugin card (parameters, presets, samples) | Tree (node, note, fork, terminate) | 24 | 9 |
| Dock: reference track buttons (Voice, Drums, Match, Tune) | Top bar (mode, play, undo, insert) | 23 | 11 |
| Dock: plugin card (parameters, presets, samples) | Top bar (mode, play, undo, insert) | 22 | 6 |
| Export popover | Tree (node, note, fork, terminate) | 22 | 24 |
| Dock: reference song buttons (Compare, Tempo, Key, Structure) | Tree (node, note, fork, terminate) | 21 | 19 |
| Dock: load reference | Top bar (mode, play, undo, insert) | 20 | 5 |
| Analysis (track meter, export popover → Analyze) | Tree (node, note, fork, terminate) | 20 | 18 |
| Timeline: clips and clip popover | Timeline: zoom, ruler | 18 | 78 |
| Dock: recipes | Tree (node, note, fork, terminate) | 17 | 11 |
| Analysis (track meter, export popover → Analyze) | Dock: plugin card (parameters, presets, samples) | 17 | 19 |
| Dock: recipes | Top bar (mode, play, undo, insert) | 16 | 4 |
| Dock: reference song buttons (Compare, Tempo, Key, Structure) | Dock: plugin card (parameters, presets, samples) | 16 | 13 |
| Timeline: Sections | Tree (node, note, fork, terminate) | 15 | 12 |
| Dock: load reference | Dock: plugin card (parameters, presets, samples) | 15 | 9 |

### 1920x1080: Covered targets by group

Timeline: clips and clip popover: 23, Dock: plugin card (parameters, presets, samples): 15, Dock: Piano-Roll: 13, Dock: reference track buttons (Voice, Drums, Match, Tune): 8, Dock: reference part buttons (Repeats, Layers, Classes …): 3

### 1920x1080: Result outside the view / toast only

- compareVoice — #refVoice (below the reference bar): 49
- compareReference — #refResult (below the reference bar): 27
- compareDrums — #refVoice (below the reference bar): 9
- analyzeStructure — #refStruct (below the reference bar): 8
- matchSound — #refVoice (below the reference bar): 5
- detectKey — #refKey (below the reference bar): 4
- detectTempo — #refTempo (below the reference bar): 4
- tuneSound — #refVoice (below the reference bar): 3
- analyze — toast (3.2 s): 2
- findRepeats — #refVoice (below the reference bar): 1
- describeLayers — #refVoice (below the reference bar): 1
- render — toast (3.2 s): 1

Prompts per op: compareClasses 6, findRepeats 2, describeLayers 2

## 1366x768: notches per area (UI ops with elements)

| Area | Ops | Notches | Share | ⌀ per op |
|---|---|---|---|---|
| dock | 307 | 15834 | 73 % | 52 |
| mixed | 90 | 4330 | 20 % | 48 |
| tl | 200 | 1325 | 6 % | 7 |
| tree | 208 | 129 | 1 % | 1 |
| pop | 85 | 56 | 0 % | 1 |
| top | 15 | 0 | 0 % | 0 |
| Total | 905 | 21674 | | |

### 1366x768: groups (notches pro rata when an op has several groups)

| Group | Ops | Notches | Steps with group |
|---|---|---|---|
| Dock: plugin card (parameters, presets, samples) | 101 | 5300 | 62 of 265 |
| Dock: reference track buttons (Voice, Drums, Match, Tune) | 66 | 2601 | 38 of 265 |
| Dock: routing chain (choose plugin, + plugin) | 55 | 2497 | 37 of 265 |
| Dock: reference song buttons (Compare, Tempo, Key, Structure) | 60 | 2128 | 34 of 265 |
| Dock: Mixer | 30 | 1828 | 27 of 265 |
| Dock: load reference | 77 | 1466 | 46 of 265 |
| Dock: recipes | 36 | 1159 | 22 of 265 |
| Timeline: clips and clip popover | 149 | 902 | 36 of 265 |
| Top bar (mode, play, undo, insert) | 57 | 805 | 53 of 265 |
| Timeline: track header, new track | 52 | 614 | 44 of 265 |
| Timeline: zoom, ruler | 66 | 530 | 16 of 265 |
| Dock: Piano-Roll | 21 | 514 | 13 of 265 |
| Timeline: Sections | 47 | 470 | 24 of 265 |
| Dock: reference part buttons (Repeats, Layers, Classes …) | 9 | 351 | 8 of 265 |
| Dock: reference generated (To MIDI, Stems) | 17 | 230 | 13 of 265 |
| Tree (node, note, fork, terminate) | 212 | 151 | 156 of 265 |
| Analysis (track meter, export popover → Analyze) | 62 | 56 | 38 of 265 |
| Timeline: automation, LFO | 18 | 49 | 11 of 265 |
| Project dialog | 5 | 22 | 5 of 265 |
| Export popover | 54 | 0 | 38 of 265 |

### 1366x768: pairs in the same working step (node) — top 25

| Group A | Group B | Steps | Transitions op→op |
|---|---|---|---|
| Top bar (mode, play, undo, insert) | Tree (node, note, fork, terminate) | 31 | 26 |
| Dock: load reference | Tree (node, note, fork, terminate) | 31 | 29 |
| Dock: plugin card (parameters, presets, samples) | Dock: routing chain (choose plugin, + plugin) | 31 | 28 |
| Analysis (track meter, export popover → Analyze) | Export popover | 28 | 16 |
| Dock: reference track buttons (Voice, Drums, Match, Tune) | Tree (node, note, fork, terminate) | 27 | 29 |
| Timeline: track header, new track | Top bar (mode, play, undo, insert) | 25 | 4 |
| Dock: load reference | Dock: reference track buttons (Voice, Drums, Match, Tune) | 25 | 7 |
| Timeline: track header, new track | Tree (node, note, fork, terminate) | 25 | 18 |
| Dock: load reference | Dock: reference song buttons (Compare, Tempo, Key, Structure) | 24 | 28 |
| Dock: load reference | Timeline: track header, new track | 23 | 6 |
| Dock: reference track buttons (Voice, Drums, Match, Tune) | Timeline: track header, new track | 23 | 13 |
| Dock: plugin card (parameters, presets, samples) | Tree (node, note, fork, terminate) | 23 | 9 |
| Dock: reference track buttons (Voice, Drums, Match, Tune) | Top bar (mode, play, undo, insert) | 22 | 11 |
| Dock: reference song buttons (Compare, Tempo, Key, Structure) | Tree (node, note, fork, terminate) | 21 | 18 |
| Dock: plugin card (parameters, presets, samples) | Top bar (mode, play, undo, insert) | 21 | 5 |
| Export popover | Tree (node, note, fork, terminate) | 21 | 23 |
| Dock: load reference | Top bar (mode, play, undo, insert) | 19 | 5 |
| Analysis (track meter, export popover → Analyze) | Tree (node, note, fork, terminate) | 19 | 17 |
| Dock: recipes | Tree (node, note, fork, terminate) | 17 | 11 |
| Analysis (track meter, export popover → Analyze) | Dock: plugin card (parameters, presets, samples) | 17 | 19 |
| Dock: reference song buttons (Compare, Tempo, Key, Structure) | Dock: plugin card (parameters, presets, samples) | 16 | 13 |
| Timeline: Sections | Tree (node, note, fork, terminate) | 15 | 11 |
| Dock: recipes | Top bar (mode, play, undo, insert) | 15 | 4 |
| Dock: load reference | Dock: plugin card (parameters, presets, samples) | 15 | 9 |
| Timeline: clips and clip popover | Timeline: zoom, ruler | 15 | 95 |

### 1366x768: Covered targets by group

Dock: Piano-Roll: 44, Dock: reference track buttons (Voice, Drums, Match, Tune): 37, Dock: plugin card (parameters, presets, samples): 30, Dock: reference song buttons (Compare, Tempo, Key, Structure): 19, Timeline: clips and clip popover: 13, Timeline: automation, LFO: 7, Timeline: track header, new track: 6, Dock: routing chain (choose plugin, + plugin): 2, Dock: reference generated (To MIDI, Stems): 1, Dock: recipes: 1, Timeline: Sections: 1

### 1366x768: Result outside the view / toast only

- compareVoice — #refVoice (below the reference bar): 49
- compareReference — #refResult (below the reference bar): 27
- compareDrums — #refVoice (below the reference bar): 9
- analyzeStructure — #refStruct (below the reference bar): 8
- matchSound — #refVoice (below the reference bar): 5
- detectKey — #refKey (below the reference bar): 4
- detectTempo — #refTempo (below the reference bar): 4
- tuneSound — #refVoice (below the reference bar): 3
- analyze — toast (3.2 s): 2
- findRepeats — #refVoice (below the reference bar): 1
- render — toast (3.2 s): 1

Prompts per op: compareClasses 12, findRepeats 2, describeLayers 2

## Kinds of working step (1920x1080): which groups are needed together

Groups in at least 15 % of the steps of this kind (without tree and header bar); notches in parentheses.

| Kind | Steps | Ops | Notches | Groups (share of steps, notches) |
|---|---|---|---|---|
| Track sound | 92 | 566 | 7817 | Dock: plugin card (parameters, presets, samples) 36 % (2466); Dock: reference track buttons (Voice, Drums, Match, Tune) 21 % (1843); Analysis (track meter, export popover → Analyze) 21 % (20); Dock: routing chain (choose plugin, + plugin) 18 % (968); Export popover 17 % (0) |
| Notes | 85 | 362 | 3743 | Timeline: clips and clip popover 32 % (935); Timeline: track header, new track 25 % (238); Timeline: zoom, ruler 18 % (506); Dock: Piano-Roll 15 % (342) |
| Track mix | 41 | 66 | 1927 | Dock: Mixer 54 % (1190) |
| Sum / song sound | 39 | 205 | 3984 | Dock: load reference 44 % (540); Dock: plugin card (parameters, presets, samples) 41 % (1526); Dock: reference song buttons (Compare, Tempo, Key, Structure) 41 % (878); Export popover 31 % (0); Analysis (track meter, export popover → Analyze) 28 % (7); Dock: routing chain (choose plugin, + plugin) 26 % (578); Timeline: track header, new track 15 % (45); Dock: reference track buttons (Voice, Drums, Match, Tune) 15 % (39) |
| Reference analysis (start) | 14 | 100 | 948 | Project dialog 29 % (16); Dock: load reference 29 % (74); Timeline: track header, new track 29 % (35); Dock: reference generated (To MIDI, Stems) 21 % (84); Dock: reference song buttons (Compare, Tempo, Key, Structure) 21 % (72); Timeline: Sections 21 % (15); Timeline: clips and clip popover 21 % (15) |
| Apply recipe | 6 | 78 | 959 | Dock: recipes 83 % (132); Timeline: track header, new track 50 % (37); Dock: reference song buttons (Compare, Tempo, Key, Structure) 50 % (98); Dock: load reference 33 % (129); Dock: reference track buttons (Voice, Drums, Match, Tune) 33 % (60); Dock: plugin card (parameters, presets, samples) 33 % (80); Timeline: Sections 33 % (75); Dock: reference part buttons (Repeats, Layers, Classes …) 17 % (0); Analysis (track meter, export popover → Analyze) 17 % (0); Dock: Mixer 17 % (142); Dock: routing chain (choose plugin, + plugin) 17 % (140) |
| Arrangement | 5 | 35 | 579 | Timeline: Sections 60 % (333); Timeline: zoom, ruler 60 % (229); Timeline: clips and clip popover 20 % (17) |

## Reference ranges per run (1920x1080): how often the same range

| Run | Reference ops | without range (whole file) | most frequent ranges (s) |
|---|---|---|---|
| nachbau-14 | 92 | 4 | 112.74–127.52 ×47, 3.95–18.72 ×20, 12.74–27.52 ×10 |
| remix-1 | 35 | 10 | 58.624–79.94 ×11, 0–32 ×6, 56–82 ×2 |
| stil-1 | 79 | 43 | 13.31–53.27 ×18, 119.87–159.83 ×9, 44.44–71.11 ×3 |

## Calibration: model against the rebuilt current dock (v0-heute, same content as the sketches)

| Size | Dock notches measured (real UI) | Model against v0-heute | Remainder by element |
|---|---|---|---|
| 1920x1080 | 17379 | 4066 | route.card 1226, route.add 661, route.chain 583, analysis.analyze 404, ref:Voice 336, ref.source 292, ref:Compare 189, route.preset 116, ref:Classes 63, recipe.apply 61, ref.file 47, recipe.search 44, ref:Drums 23, ref:Stems 11, ref:Structure 4, ref:To MIDI 2, ref:Tempo 2, ref:Key 2 |
| 1366x768 | 19975 | 4443 | route.card 1405, route.add 688, route.chain 634, analysis.analyze 421, ref:Voice 361, ref.source 310, ref:Compare 191, route.preset 124, recipe.apply 89, ref:Classes 64, ref.file 54, recipe.search 50, ref:Drums 29, ref:Stems 12, ref:Structure 4, ref:Key 3, ref:To MIDI 2, ref:Tempo 2 |

## Model: the same op sequence against the sketches (all three runs)

| Size | Sketch | Notches total today → sketch | of which dock today → sketch | Tab switches | Menu clicks | Source clicks | saved mode/routing/export clicks | File dialogs saved | covered dock targets today → sketch | Result not in view today → sketch | Steps without uncovering today → sketch | Set range (ops with range) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 1920x1080 | v1-reiter | 19957 → 2894 | 17379 → 316 | 148 | 0 | 39 | 106 (39/35/32) | 54 (23 remain) | 39 → 0 | 114 → 0 | 31 → 46 of 266 | 64 (149) |
| 1920x1080 | v2-seitenleiste | 19957 → 2951 | 17379 → 373 | 80 | 32 | 39 | 106 (39/35/32) | 54 (23 remain) | 39 → 0 | 114 → 0 | 31 → 50 of 266 | 64 (149) |
| 1920x1080 | v3-referenzspur | 19957 → 2959 | 17379 → 381 | 80 | 68 | 39 | 106 (39/35/32) | 54 (23 remain) | 39 → 0 | 114 → 0 | 31 → 50 of 266 | 64 (149) |
| 1366x768 | v1-reiter | 21674 → 2102 | 19975 → 403 | 144 | 0 | 39 | 103 (36/35/32) | 54 (23 remain) | 134 → 0 | 113 → 0 | 30 → 40 of 265 | 64 (149) |
| 1366x768 | v2-seitenleiste | 21674 → 2163 | 19975 → 464 | 77 | 32 | 39 | 103 (36/35/32) | 54 (23 remain) | 134 → 0 | 113 → 0 | 30 → 49 of 265 | 64 (149) |
| 1366x768 | v3-referenzspur | 21674 → 2163 | 19975 → 464 | 77 | 68 | 39 | 103 (36/35/32) | 54 (23 remain) | 134 → 0 | 113 → 0 | 30 → 49 of 265 | 64 (149) |

| Size | Sketch | Result only as toast today | Card (popover) over the timeline | Steps without uncovering, plus ✎ always visible | Parameters outside the card (search instead of scrolling) | Remaining dock notches by element |
|---|---|---|---|---|---|---|
| 1920x1080 | v1-reiter | 96 | 27 | 108 of 266 | 98 | route.card 316 |
| 1920x1080 | v2-seitenleiste | 96 | 0 | 112 of 266 | 103 | route.card 373 |
| 1920x1080 | v3-referenzspur | 96 | 0 | 112 of 266 | 103 | route.card 381 |
| 1366x768 | v1-reiter | 96 | 31 | 99 of 265 | 103 | route.card 373, ref:Stems 10, ref.source 8, ref.file 7, ref:To MIDI 5 |
| 1366x768 | v2-seitenleiste | 96 | 0 | 108 of 265 | 107 | route.card 464 |
| 1366x768 | v3-referenzspur | 96 | 0 | 108 of 265 | 107 | route.card 464 |
