# UI checklist

Checks for every UI change to the Flow UI (`dawd/ui/flow.html`). Go through
them before the commit — the suite tests the API, not visibility.

**The checklist grows with the code**: if a feature change brings new UI
patterns (new buttons, drags, states, ways back), the useful new checks are
added here — in the same commit as the feature.

**Messages** (`say`) have been in the status line at the bottom since
variant B (decision `docs/decisions/2026-10-29-ui-seitenleiste-referenz.md`),
no longer as a toast — where "toast" appears below, the status line is
meant.

## Visibility

- [ ] All buttons visible — also on a colored background (sections have a
      color; buttons on them need contrast, a fixed size and z-index)
- [ ] Buttons in clickable elements are not hidden behind text/clips
      (z-index + padding on the content, so the name does not run under the
      buttons)
- [ ] Hints read the current state — no dead text
- [ ] No mode switch (decision
      `docs/decisions/2026-10-30-modus-umschalter-weg.md`): Record/Monitor/
      Insert, Arm, Automation ("A"), Freeze, the "+" of the group chain and
      the stars are there in every node; the kind of a node comes from its
      actions, auto-branch creates the new node (checked in
      `fehler_check.js`, checks "M")
- [ ] Spectrogram button (four bars) in the header of every audio track,
      also at 1366×768 and on the phone (track header 11rem: ● S M A ❄
      and the button in one row, smaller buttons); on = accent colour,
      the audio clips of the track and its lanes show the spectrogram over
      the whole clip (inside its border), the clip name and the clip
      buttons stay readable on top; zoom gives finer columns after a
      moment, scrolling moves it with the ruler; a drag on such a clip
      (body or edge) leaves it in place, cursor plain, the status line
      points to the button; off = waveform again, the clip moves again
      (`spectrogram_flow`, `tests/spectrogram_check.js`)
- [ ] Automation recording button in the transport (curve icon): one
      on/off switch (on = latch, decision
      `docs/decisions/2026-12-05-automationsaufnahme-ein-knopf.md`); on it is
      red, touch and write stand as text and a click turns them off; the
      arrow next to it opens latch, touch and write, one line of
      explanation each, the armed one is marked, a click arms it and closes
      the menu — also from ⋯ on the phone
      (`automation_modes_flow`, `tests/automation_modes_check.js`); the tooltip says that only moved controls replace their
      curve; the status line says on/off, after stop the recorded controls by name ("Chords · Volume"), and
      the new curves appear in the A lanes (also at song end, through the
      version poll)
- [ ] Capture automation button right of it (curve in brackets): dimmed
      until a control moved while playing with recording off, the tooltip
      then says how many; the drag that opens "Song: Mix" does not stop
      playback; a click draws the curves in the A lanes, the status line
      names the controls with Undo, the button is dimmed again; on the phone
      an entry of ⋯ (`capture_automation_flow`,
      `tests/capture_automation_check.js`)
- [ ] Video panel at the top of the right column (only with a project):
      without video only "Attach video…" and the sentence "The picture
      follows the playhead."; with video the picture, "Starts
      at", "Sound to track" (disabled without sound or with a missing file)
      and ×; the info line names file, fps and the frame under the playhead,
      "outside the video" hides the picture; the video bar at the bottom of
      the ruler starts at the offset, drag moves it (status line names the
      new start, a negative one with its sign), click puts the playhead at
      its start; there is one bar, also after typing "Starts at", a drag
      and opening the project again (`video_bar_flow`); × and Sound to track
      offer Undo in the status line
- [ ] Undo/Redo buttons in the transport (disabled without history, tooltip
      names the step: "Undo addSection"); Ctrl/Cmd+Z, Ctrl/Cmd+Shift+Z and
      Ctrl+Y — in input fields Ctrl+Z stays with the field; an undo across
      an auto node removes it from the tree, the toast names the step
- [ ] One drag of a slider (fader, pan, send, wet, LFO depth, parameter …) =
      one undo step, also with a pause in the drag; the slider follows to
      the release and the steps before it stay
- [ ] Undo across an auto node with a note (button and Ctrl+Z): the toast
      names label and note ("removed "Keys: Sound" with its note: …") and
      offers "Redo"; redo brings node and note back
- [ ] An action with Undo in the status line that also creates an auto node
      (e.g. Clear in an A lane): the hint "new node …" joins
      the message and the Undo button stays — also when the tree redraws
      late (slow machine)
- [ ] An action with a message of its own that also creates an auto node or
      an auto-section (section tempo 120 → 60: "longer, all notes kept"; a
      plugin from the search without a track: "not wired"; a knob without
      effect: what it needs): that message stays in front, "new node …"
      follows after "; "
- [ ] Auto-branch: if an action creates a node, it appears in the tree
      (current), the toast names it ("new node "process 2" …"); switch in
      the song tree header (branch icon,
      highlighted = on), tooltip explains both states
- [ ] Timeline keeps its space: in the default arrangement the tab area
      below it (Routing · Mixer · MIDI editor · Recipes · Agent) has 42 % of the height
      (switching tabs does not jump), its content scrolls inside the tab —
      sections, tracks and "+ Audio/MIDI" stay visible at 900 px window
      height (piano roll collapsed by default); a click on the open tab or
      ⌄ on the right folds the area to its tab row (remembered)
- [ ] Split handles (`.lhandle`, 1 px line, cursor col-/row-resize, hover
      in accent color) resize the two neighbours — an `auto` strip in
      between (input strip) keeps its height, both handles around it move
      timeline and tabs; the browser remembers it
      (`unidaw.view`, also after reload); no area gets smaller than the
      minimum of its components (timeline 320 × 160 px, tabs 112 px high),
      double click = default size (a click without moving changes
      nothing, so the double click reaches the handle); a folded area has
      no handle drag
      (checked in `fehler_check.js`, checks "D", and `layout_flow`)
- [ ] Tabs of an area (`.docktab[data-tab=<component>]`, the default dock
      Routing · Mixer · MIDI editor · Recipes · Agent): the open tab is underlined; clip
      editing (notes) brings MIDI editor, "Find a recipe" brings Recipes, a click
      on a module brings Routing (in the mixer the card stays in the Mixer
      tab) — also when that component was closed (it comes back); controls
      in the panels are compact (1.75 rem), nothing covered
- [ ] Arranging (layout, decision 2026-12-06-ui-layout-and-view-model):
      every tab and every slim area head (`.ltitle`) drags; a blue zone
      shows where it lands (left/right/top/bottom half = new area beside,
      middle = last tab), Esc cancels, a click without
      moving does the tab's job; Routing and Mixer move together
- [ ] Order of the tabs: over a tab row a line shows the spot, also for a
      tab of the same row, a tab or head from another area and the head of
      a floating panel; no spot between Routing and Mixer; moved within
      its row the open tab stays open; Ctrl+Shift+←/→ moves the tab with
      the focus, which keeps it — also right after a click on the tab, and
      Space and the arrow keys still belong to the song then
      (`tab_order_flow`)
- [ ] Floating panels: a tab or head dropped onto the top bar (dashed
      frame, ghost "Float <title>") or ⧉ in the area head floats it; the
      floating panel has its title (Routing · Mixer as tabs), ⇲ and ×; its
      head moves it, its lower right corner resizes it — never out of the
      window, never over the top bar, not below the component's min; its
      head over the tab row of an area shows the line and docks it
      there; a click brings it on top; reload keeps spot and size; it
      stays below popovers, menus and the guide box
- [ ] Every component has × (tab or head; middle click closes too); the
      status line says "<title> closed" with Undo; the last component
      cannot be closed (error in the status line)
- [ ] View menu (`#layoutBtn`, grid icon with the name of the view top
      right; on the phone only the icon) is there in every arrangement,
      also with only the timeline left: it lists the views (✓ the active
      one, "(built-in)"), Save / Save as… / Rename… / Delete… / "Reset to
      saved" (Undo in the status line) and every closed component ("+
      Title", comes in as a tab of the largest area); a component of the
      view that is not on the page stands below with the place ("Reference ·
      hidden on the right", "Mixer · in another window"), a click shows it
- [ ] No two views with the same title in the View menu: Save as… with the
      title of an own view (any case) asks before it replaces that view,
      Cancel changes nothing; the title of a built-in view, and Rename… onto
      the title of another view, are refused in the status line
- [ ] Top bar in a narrow window (390 px phone, 768 px tablet): the page
      does not scroll sideways, no icon is squeezed; play, time, record,
      project, view and the panel buttons stay, the rest is in the ⋯ menu
      at the right (least needed first: About, Guides, Audio …); an entry
      does what its button does and shows its on state; a popover of a
      folded button opens at ⋯; a guide step on a folded button lights up
      ⋯, then the entry. A new top bar button gets a place in `TB_FOLD`
      (`flow.html`) unless it must always stay
- [ ] Top bar on the right in groups: Settings (monitor mix, Settings),
      View (side panel, view menu), Help (Guides, About), Export — a line
      before each group, every button with a label at 1920 px; in a
      narrower window the labels go one by one (About, Guides, Settings,
      Export last — `TB_LABELS`), then buttons fold into ⋯; at 1366 px
      Export keeps its label and the bar keeps 3 rem free to drop a tab on
      (`TB_ROOM`; below 1400 px no logo); a group with nothing left takes
      no line. A new button on the right goes into the group it belongs to
      (`.tbgrp`), a new label into `TB_LABELS`
- [ ] Views: a change to the arrangement shows a dot after the view name;
      Save on a built-in view asks for a name (never writes over it),
      Rename… and Delete… are off for built-in views; switching shows the
      other arrangement at once and back keeps your unsaved changes; a
      deleted view comes back with Undo; own views stay after a restart;
      a saved view brings back its floating panels (place and size) after
      a switch and after "Reset to saved"
- [ ] Built-in views (Arrange, Mix, Analyze, Record, Produce with the
      agent): each one opens at 1366×768 without an error in the status
      line, every area fully on screen; on the phone the main column alone
      without sideways scrolling inside the layout
- [ ] Colour of a view (decision 2026-12-08-colour-scheme-per-view): each
      built-in view shows its own colour (stripe on top of the top bar,
      View icon, accent, tint); a swatch under "Colour of this view"
      colours the view at once and shows the dot of unsaved changes; a new
      UI element that marks "active" or "selected" uses `--accent` (never a
      fixed violet), so it follows the scheme; colours with a meaning
      (audio, MIDI, record, favourite, OK, warning) stay the same in every
      scheme; text on accent fills uses `--accent-strong` with white
- [ ] Top bar of a view (field `topbar`): the built-in Record view shows
      only transport and record, the other groups are entries of ⋯ and
      work from there; a guide step on a hidden control lights ⋯; "Top
      bar of this view" in the View menu turns a group on or off as an
      unsaved change; View menu and search are always in the bar. A new
      control in the top bar belongs to a group in `TB_GROUP_CONTROLS`
      and, if it is a button, has a label in `TB_MENU`
- [ ] Pop-out windows: ↗ in every area head of the main window moves the
      open component (Routing and Mixer together) into a new browser
      window (`/ui?window=w2`) with only that component, the top bar
      without View menu and side buttons, the status line; the status line
      of main says so with Undo; a blocked pop-up says how to allow it; the
      last component of main cannot go (error in the status line); in the
      pop-out ⇱ (and × on its last component) sends it back and the window
      closes; closing the window brings its components back; a view with a
      window that is not open shows the bar "This view uses … — Open ·
      Move here" below the top bar, never over the View menu
- [ ] Live analyzers (Spectrum, Goniometer, Loudness — from the View
      menu): each has its own source menu (Main and every track, not the
      take lanes; a deleted track falls back to Main); stopped they say
      "Press play …" (I of the last run stays), while playing they draw;
      the correlation bar runs from red (−1) to accent (+1) with the number
      next to it; the canvases follow the size of their area
- [ ] Floating (`floatPop`, decision 2026-12-06-ui-layout-and-view-model,
      point 3): every popover (colour, tempo, clip, instrument, audio,
      export, recipe, stems, split), every menu (`.menuwrap .menu`, View menu)
      has a head with its title and × as first child; the head drags it,
      it never leaves the window (also past the edge and on a smaller
      window), a moved kind opens at its spot again (also after a reload),
      a double click on the head brings it back to its control, Reset
      layout forgets all spots; taller than the window = it scrolls and
      the head stays on top (1366×768 and lower); a moved menu stays above
      the panels
- [ ] The card of a module: dragging its head lets it float (⇲ and a
      double click on the head dock it back, also after a reload it
      floats); the three dialogs (project folder, guides, about) drag by
      their title, open at that spot again and centre on a double click
- [ ] A popover taller than the room above and below its control (Settings,
      View menu, Clip settings at 1366×768) opens on the side with more
      room, uses all of it and scrolls — it never covers the button that
      opened it
- [ ] Guide box: never on top of the lit control (it moves to another
      corner, e.g. for the Main fader at the right of the Mixer); a popover
      left open over the lit control is named in the box ("… is behind
      Settings: close it …"); a new guide step or place passes
      `guides_all_flow` (desktop and phone) — a step that needs what an
      earlier one did gets a `GUIDE_WALK` entry
- [ ] `#sideBtn` / `#rightBtn` show only when there is something before /
      after the timeline in the top row; without a project the start panel
      sits in the area of the timeline and project components say "Open a
      project to use …"
- [ ] On the phone (390 px) `#sideBtn` / `#rightBtn` open their column as a
      drawer over the main column: fully inside the window, no sideways
      scrolling, a second click closes it
- [ ] Track header: name always readable (second line for Arm/S/M and
      device dropdown), type as a colored dot (cyan audio, violet MIDI)
- [ ] Track headers are aligned the same, with or without collapsible lanes
      (placeholder `grpspace` in arrow width) — dot, name, Arm/S/M are at
      the same x position on all main tracks
- [ ] A track with one playing lane and no clips of its own shows the
      lane's clips in its own row (no empty row above a "<track>.1" row);
      select, drag, double-click and the clip buttons work there; a second
      take brings the lane rows back
- [ ] Tempo tag in every section ("120 · 4/4", bright = own, pale =
      inherited); a click opens the popover (BPM, time signature, bars;
      Enter = Apply, Esc closes, "Inherit" only with its own tempo); bar
      lines in the band as soon as a bar is at least 8 px wide
- [ ] A slower tempo that would cut off MIDI notes: the section gets longer
      and keeps its bars, the status line says "longer, all notes
      kept"; a section dragged behind another tempo says "now 90 BPM"
- [ ] Tempo ramp: checkbox "Ramp to next" in the tempo popover; the tag
      then shows "100 ↗ 140 · 4/4" (↘ for a ritardando), the toast "100 →
      140 BPM"; ramp on, but same next tempo or last section: tag without
      arrow, tooltip says why; band without a fixed bar grid (bars of
      unequal length); "Bars" afterwards sets the length to fit the ramp
- [ ] Section buttons sit right behind the name (not at the end — long
      sections would push them off-screen)
- [ ] Every section shows its whole name without hover, also a narrow one
      (e.g. 10 s at 13 px/s): hidden buttons take no space; when it is
      selected all four buttons are in view, name and tempo shorten with
      "…" (`fehler_check.js`, section S)
- [ ] Zoomed out, a click into the middle of a section selects it and does
      nothing else, also through a tempo tag that reaches over the middle
      (`section_click_flow`)
- [ ] Icons have contrast on their background (no text-quiet on a light
      button); record is uniformly red for both types
- [ ] Clip shows its content (waveform or notes via `clipPeaks`); with
      hundreds of clips the ones in view fill first, also after scrolling,
      and no request is refused (`clipContent`, `clip_requests_flow`); a
      fader move or undo does not blank or reload them
- [ ] Clips out of view are not in the page: a new control or shortcut that
      goes to a clip also reaches one far outside the view (`clipEl`,
      `clipFind`, `timeline_view_flow`)
- [ ] Zooming the timeline (Ctrl + wheel, buttons, + and −) follows at once,
      the time under the pointer stays; text is sharp again right after the
      last step
- [ ] A new view that reads `routing.matrix` is in `matrixNeed()`: the cells
      come only for Complex and the track window (`matrix_on_demand_flow`)
- [ ] Transport bar has exactly one Record, one Monitor and one Insert
      button (`#hdrRec`, both types) — always visible (the stop must be
      there); the record tooltip says where the take goes: in a node of
      another kind, auto-branch creates a collect node, off = the take
      lands in this node
- [ ] Arm switch per track (round, red = armed, track tinted slightly red)
      always visible; locked during
      the recording and still "on" (group stays armed, even if the
      assignment is on the new lane)
- [ ] Freeze switch per track (snowflake, violet = frozen, track tinted
      slightly violet, clips pale) always visible; Flatten (⤓) only when
      frozen, toast with undo; a blocked
      edit on the frozen track shows the message as a toast
- [ ] Delete switch per track (trash, red, row 1 after the level) always
      visible on main tracks, not on lanes; the first click arms it (red
      background, "Click again to confirm"), the second deletes; the status
      line names the plugins that went and the shared ones that stay and
      offers Undo; locked during a recording
- [ ] Track head: row 1 name, level and trash (level 6 px high, click area 24 px),
      row 2 ● S M A ❄ (⤓ frozen) at 24 px and the targets "→ …" — nothing
      cut off at 1366×768, also indented in a group and
      frozen with six buttons (checks "K")
- [ ] Group (submix) as a folder in the timeline: header row (folder icon,
      name, dB, member count, ×) at the place of its first member,
      members indented with a guide line below, the arrow collapses it (the
      lane still shows the members' clips as bars); S M A, fader and
      level in row 2 fit the header width (also 1366×768), the chain
      "→ … → Main" in row 3, "+" for a plugin;
      an empty group sits at the bottom and stays a drop target
- [ ] Comping: every take of a group with at least two takes has the comp
      bar at the bottom (crosshair); colored where it
      plays in the comp (pale while the comp does not play), fully opaque
      also in the dimmed (muted) take row; the comp lane
      ("<track>.comp", name in italics) shows the color of its take at the
      top of each part
- [ ] Take ratings: the star in the track head shows only with two takes
      or more and fits next to ● S M A ❄ at 1366 px; after a rating every
      take has its score next to its name (the best one outlined), the
      outlines and the red hatching sit in the comp bar without hiding the
      comp parts, a stale rating is dimmed and "Comp the best" is off
      until "Rate again"; the card stays inside the window on the phone
- [ ] Input strip (gain + meter) at the bottom of the panel is visible as
      soon as the header is there — the `pollInputLevel` gate hangs on the
      strip
- [ ] MIDI strip (piano roll) in the MIDI editor tab — visible as soon as the
      header is there; note range 0–127 (roll scrolls, fills the height of
      the tab, header stays one line — hint shortened, in full in the
      tooltip); when opened it starts around C4, on a drum track (name or
      instrument after drum/kit/perc/beat/808/909/kick/snare) at 36, when
      editing around the notes of the clip; grid and clip end reach over
      all 128 rows
- [ ] Piano roll without a fixed length: as long as the section or the clip
      (also > 32 s), plus one bar after the last note
- [ ] Velocity lane "Vel" under the roll (new and when editing): one bar
      per note; dragging on the column of a note sets it (sideways =
      several, dragged ones bright), the field on the left shows the value;
      new notes take the value of the field; field + Enter sets exactly the
      notes of the last drag; notes show the velocity as opacity and in the
      tooltip (checked in `fehler_check.js`, checks "P")
- [ ] New clip from the roll: name field (empty = "Notes", Enter creates)
      next to "Add … notes"; the status line names the name
- [ ] Clip length in the roll (new and when editing): drag the clip-end
      line (snaps to 1/16, handle left of the line, a click in the column
      behind it draws a note) or field "Length s" (seconds or end as "bar
      5.1"); new empty = up to the last note, when editing `trimClip`
      (cut-off notes drop out of the roll)
- [ ] Device dropdown per track only on an armed track and with more than
      one device of the type (state.inputs, assignment marked)
- [ ] Favorite stars: clip at the top of the clip popover ("Mark as
      favorite" / "Favorite", yellow = favorite; a click closes the
      popover), section in its button bar; favorite clips carry ★ at the
      bottom right, sections ★ before the name (state from state)
- [ ] Monitor strip (interface): headphone switch top right (highlighted
      = open, state in localStorage); the strip sits
      at the top of the dock and is visible after opening; fader lanes
      visible, routed faders tinted green, value under the fader ("off" at
      the very bottom)

- [ ] Plugin window button (⧉) on the right in the header of the parameter
      card of a third-party plugin (VST3/LV2), highlighted = window open;
      no button on built-in plugins (format builtin); errors ("no editor",
      "no display") as a toast; closing after a change in the window
      (`changed`) shows a toast with undo and refreshes the tree (with an
      auto node: its hint)
- [ ] Plugin sandbox: if the host process of a module crashes or hangs, a
      toast appears without a click (via `position.sandboxSeq`); in the
      chain slot a sign behind the name — yellow ↻ = reloaded with the last
      state (tooltip names the reason), red ⚠ = silent (blocked after
      repeated crashes or reload failed), a click reloads; the parameter
      card shows the hint as a line, red with "Reload" (the way back); an
      open window of the dead host is closed afterwards (button not
      highlighted)
- [ ] Parameter card of a VST3 (switch on): line "Runs …" with a choice
      (own process per plugin / per module / in unidaw); changing it says
      in the toast that it applies at the next load; running process next
      to it
- [ ] Plugin list: plugin files whose scan crashed (`scanErrors`) are
      named by a toast (file and reason) — the list comes anyway
- [ ] Plugin list: a plugin file slower than 10 s to scan (`scanPending`)
      is named by a toast ("slow to load — still scanning in the
      background"); the list comes after about 10 s, not after 2 minutes
- [ ] About / Licenses (ⓘ on the right in the header bar, op `about`):
      always there, also without a song; the dialog names program and
      version, the license (GNU AGPLv3, link to gnu.org), the source code
      link (AGPLv3 § 13 — if it is missing in the build, it says how to
      set it: `-DDAWD_SOURCE_URL`) and the third-party licenses from
      `THIRD_PARTY_LICENSES.md` scrollable — rendered as Markdown
      (headings, tables, `Code`), no raw text with
      `#` and `|`;
      links open a new tab, Close and Escape close it

## Actions reachable

- [ ] Every op family (media, select, processing, tree, section, session,
      view, interface) has a reachable way in the UI — API-only counts as
      unfinished
- [ ] Monitor strip: choose output pair (segment), drag fader =
      `setInterface` routes (while dragging the last value arrives, no
      backlog), double click off ↔ 0 dB; mix and level faders on the right;
      gain knobs and 48V/Hi-Z/PAD under the inputs (48V red); "Digital"
      shows S/PDIF/ADAT and PCM 9–18; "Reset…" needs a second click
- [ ] Header: button "Settings" (wave symbol, also without a song) opens
      the dialog "Settings" with four sections, each with a heading:
      Audio, OSC, MIDI sync, Controllers (Push 2 and Mackie Control as
      sub-headings); the jump row on top scrolls to a section; every row
      has a label on the left, also every status ("Status", "Device",
      "Display", "XT k status") — no value stands alone under another row
- [ ] Section Audio: row "Device" with API, device, rate and buffer (ms); the buffer choice
      takes effect at once; with a song also "Song rate" (device/kHz) and
      "Recording" (16/24/32 float); under JACK with its own rate the hint
      that the whole computer runs at this rate; a click outside closes
      it, opening alone does not change the version (no redraw)
- [ ] Section OSC: "Remote control" Off/On, "Addresses" (unfolds the list,
      also on the phone), port, "Listen on" (tooltip warns about the
      network), "Allow from" (IPv4, comma-separated; empty = "this computer
      only"); every change takes effect at once, an error (port in use)
      shows in the status line and as a line in the section, and resets the
      fields to the old state; the
      row "Status" shows "Off" or "Listening on …" with the number of messages and the
      last address (ok, ignored or error text), for dropped
      packets "N dropped (last from …)"; it follows new messages by itself
      within a second, a half-typed field stays
- [ ] Section MIDI sync, "Sync out" (tooltip: unidaw leads; following is Sync in):
      "Sync port" Off or a MIDI output, "Send" MTC (tooltip with the fps)
      and Clock; the boxes are greyed out while the port is Off; choosing
      a port with both off ticks both; an error resets the fields and stays
      as a line below them (the dialog can cover the status line); the port
      that Sync in follows: "… is in use by Sync in" with the button "Turn
      off Sync in and send", one click sets the port; without a MIDI output the line "No MIDI output
      found", with port Off "Choose a port …"; "MTC rate" 24, 25 or 30 fps
      (greyed out without a port or without MTC), the choice stays after a
      reload and in another song; if `midiSync` fails (a
      unidaw built before the page: "unknown op") the section stays and
      says "MIDI sync out unavailable: …" with the hint to rebuild and
      restart — never just missing
- [ ] Below that "Sync in" (tooltip: follow MTC of a video player):
      "Chase MTC" Off or a MIDI input; the change takes effect at once, an
      error resets the field and stays as a line below it; the port that
      sends unidaw's own MTC: "… is in use by Sync out" with the button
      "Turn off MTC out and follow", one click sets the port; the line below says "Start the MTC source …"
      when set, "<port> is not connected …" when the input is missing (it
      stays in the list), "No MIDI input found" without inputs; plugging
      the device in or out shows within seconds in the open dialog
      (`#midiChaseStatus`); if
      `midiChase` fails ("unknown op") the section says "MTC chase
      unavailable: …" with the hint to rebuild — never just missing
- [ ] With a Midi Through port as Chase MTC: "Test source" with "Send test
      MTC" (`#midiChaseTestBtn`); a click sends 8 s of MTC from 0:10, the
      button reads "Stop test MTC" while it runs and goes back to "Send
      test MTC" by itself when it ends; with another port the row is not
      there
- [ ] Section Ableton Link: "Ableton Link" Disabled/Enabled (tooltip: the song
      stays as it is), "Link status" (Disabled, "No other app found yet", "1
      other app · 132 BPM · song plays at 110 %") follows by itself within a
      second when an app joins, leaves or changes the tempo, but never while
      a field has the focus; "Share" with "Start and stop" and "Song tempo
      leads" (wrap on the phone); enabled: "Session tempo" (grey without
      other apps) and "Start/Stop test app" (not there among real apps);
      built without Link or an older unidaw: "Ableton Link unavailable: …"
      with what to do
- [ ] Playing with Ableton Link at another tempo: the playhead runs evenly
      and stays with the sound; on start it may wait up to one bar at 0
- [ ] Section Controllers, "Push 2" (tooltip with the whole mapping): On/Off, "Port"
      (Auto (Push 2) or a MIDI input), with a connected device "Pads play"
      (the tracks without lanes); every change takes effect at once, an
      error shows in the status line and resets the fields; the row
      "Status" (`#push2Status`) says "Connected: <port> · pads play <track> ·
      encoders: volume/pan | plugin knobs", "Not found — plug in Push 2
      over USB" or "Off"; status and "Pads play" follow the device in the
      open dialog (plugged in or out, another track, Mix/Device) without a
      blink of the picture, an open list stays; if `push2` fails the section says "Push 2
      unavailable: …" — never just missing
- [ ] Below the Push 2 status (Push 2 on): row "Display" with "Connected", the USB
      error (no permission: names the udev rule) or "Not found — the
      picture shows what it would show", and the picture of the display
      (`#push2Display`, full popover width, 6:1) — it follows an encoder,
      Device, Play and the track buttons within a second and stops polling
      when the popover closes
- [ ] Below that "Mackie Control" (tooltip with the mapping): "Mackie in"
      (Off or a MIDI input) and "Mackie out" (None or a MIDI output);
      choosing an input takes the output of the same name along, Off clears
      both; an error shows in the status line and resets the fields; the
      row "Status" (`#mackieStatus`) says "Off — choose the MIDI input of a
      Mackie Control", "Connected: <in> → <out> · faders 1 <track>, …" or
      "Not found: …"; if `mackie` fails the section says "Mackie Control
      unavailable: …" — never just missing
- [ ] Mackie "V-Pots" (Pan, Sends, Plug-in) with the row "V-Pots set" below
      ("pan of each track", "sends into Space", "Keys: 4OSC (page 1/9)",
      or why there is nothing) and the row "Values" (`#mackieValues`, "Keys
      20 % · Bass -"); "Plugins of" (track) only with Plug-in; with the
      dialog open, a button or V-Pot of the device shows here by itself within
      a second (fields not while one of them has the focus)
- [ ] Mackie "Extenders" (None, 1, 2, 3): choosing a number adds the rows
      "XT k in" / "XT k out" per extender and one row "XT k status" each
      ("Faders 9-16: off / connected: … / not found: …");
      None removes them; a port another Mackie device uses gives the error
      "already used by …" in the status line and the fields go back
- [ ] Monitor strip: next to every source fader and the mix fader narrow
      level bars of the device (`interfaceMeters`, ~12/s, only with the
      strip open): area = RMS, line = peak (falls slowly, red after 0
      dBFS); tooltip shows both values
- [ ] Monitor strip with a project: the state says "saved with this song"
      (green), otherwise "not saved …"/"device differs …" with "Save with
      song" or "Keep device" and "Load song mix"; without an interface the
      hint about plugging in is shown, after plugging in the song mix comes
      by itself
- [ ] Monitor strip: gain and level knobs say in the tooltip that they are
      device settings (also the knob at the front) and are not saved with
      the song — the project state counts only matrix and faders
- [ ] Track header: a click on a main track selects the target for inserts
      and new MIDI clips of its own type (marking) and the focus, a click
      on a lane header listens (`laneActive`) — both ways stay separate;
      clicks into the track area change nothing
- [ ] Comp bar: dragging marks the range and puts it into the comp via
      `compLane` (which then plays), toast with undo; clicks in it change
      nothing; a click on a lane header of a take listens to it whole, on
      the comp to the comp (`laneActive`); a rejection (frozen track) as a
      toast
- [ ] Arm switch: click = `armTrack` on/off (default device of the type);
      dropdown chooses the device (`armTrack` input); after the record the
      track stays armed
- [ ] Record: one click records all armed tracks in parallel (audio +
      MIDI, one take per track), the message names tracks and types;
      without an armed track record/monitor arms the focused track; monitor
      listens to all armed tracks (`monitor armed`) and is back in the
      previous state after a take
- [ ] Favorite stars: click toggles (favoriteClip/favoriteSection), the
      state comes back after the refresh
- [ ] "+ Audio" and "+ MIDI" at the end of the track list are reachable —
      the new track becomes target and focus of its type; "+ MIDI" opens
      the instrument choice (built-ins first, scanned ones after, "No
      instrument (silent)"); a silent MIDI track shows "silent — pick an
      instrument" in the header (click = the same choice, `pickInstrument`)
- [ ] Every node state has a next step: fresh (any action, the first one
      gives the kind), acted (branch/reset/terminate, second take = record
      again or insert in the track panel), terminated (Activate)
- [ ] Song tree flat: indented only at real forks, the newest on top; the
      main line follows the current node (otherwise the longest branch),
      side branches stand indented above their fork and collapse via its
      arrow; also with 80+ nodes in a chain no horizontal scrolling in the
      bar, names not shortened by invisible buttons (buttons lie over the
      row on hover); after a node change the current node is in view;
      a node name is 24 px high (double-click renames) and keeps its line
      next to the dot — kind badge and "⋯" go to a second line under the
      name when it is long, also indented at 1366 px (`click_targets_flow`)
- [ ] Node buttons without hover: on the current node they are always
      there (✎ on nodes without a note); every other node shows "⋯" (24 px)
      on the right — a click opens its buttons next to it on the left
      (note, fork, bounce, star, terminate …), they stay open until a click
      elsewhere; hover shows them as before, "⋯" stays clickable then; all
      buttons ≥ 24 px (checked in `fehler_check.js`, checks "K")
- [ ] Node note: stands as a second line under the node (up to 3 lines,
      tooltip with everything and the time); a click edits (Ctrl/Cmd+Enter
      or clicking away saves, Esc discards, empty deletes); ✎ in the node
      bar only on nodes without a note; umlauts are kept
- [ ] The way back exists: after every destructive step the state can be
      restored; what has no way back is guarded by the guard ("Compact…"
      shows the preview before the run and asks); delete section (trash
      can on the section tag, second click) names undo and the clips cut at
      the edges in the toast
- [ ] Status line at the bottom (`#statusbar`, own row, 28 px): covers
      nothing (also not at 1366×768); the last message stays and turns
      pale after 3.2 s (errors red, pale after 7 s); long texts end with …
      and stand in full in the tooltip; a button behind it (Undo, Redo,
      Back to …) disappears after 6.5 s; on the right running background
      jobs (⟳ …)
- [ ] Rejected actions show an understandable message (`say`, status line) —
      nothing happens silently; file inputs have their
      `onchange` handler (the insert button leads all the way to the clip)
- [ ] Record/insert/piano roll without a selected section use the section
      under the playhead (`targetSection`) — no "select first" error
- [ ] Record (R) starts at the play cursor; with a section selected after it
      at the section start, with neither at the playhead, with the loop on at
      the loop start; the status line names time, bar and section, and the
      next take starts at the same place
- [ ] Play (Space) starts where the clock stands: after Stop it goes on
      there; with a section selected or a cursor in the ruler the clock goes
      back to that place at Stop, at the song end to 0:00
- [ ] File drop on the timeline: track under the pointer (lane → group,
      wrong type or free area → new track), section and offset at the
      time; drop marker with a label shows the target before release
- [ ] Ruler: click/drag sets the playhead (`play from`) on the clip grid
      of the zoom (bar down to 1/16, exact beats; Ctrl = free, status line
      names the bar), if the transport runs, it jumps; keyboard Space/L/R/Home/+/-/Del/Esc does not act in
      input fields
- [ ] Zoom (− / + in the corner, keys +/-) keeps the playhead or cursor in
      place if it is visible, otherwise the middle of the visible tracks;
      at the song start 0:00 stays on the left; Ctrl+mouse wheel keeps the
      spot under the mouse
- [ ] Key R = Record button (all armed tracks), in every node
- [ ] Routing tab, Complex: routing matrix (`state.routing`) — rows =
      outputs (tracks, then modules, groups, inputs), columns = inputs
      (modules, groups, Main, then tracks); click on a cell = `connect`/`disconnect`, connected cells
      filled in the color of the signal (violet MIDI, cyan audio); the
      matrix scrolls inside itself (fills the dock, both scrollbars in
      view), header row "to" at the top and column "from" on the left stay
      in place when scrolling; the scroll position survives the redraw; the
      hint below is one line (in full in the tooltip)
- [ ] Invalid cells (type rule, loop) are dimmed, name the reason from
      `matrix[].cells[].reason` as a tooltip and on click as a toast —
      the rules live only in the backend, the UI does not duplicate them
- [ ] Matrix: after Main one column per track (its input, `.rcol.rtrack`)
      — a click connects into the track (MIDI only into MIDI tracks, audio
      only into audio tracks); rows "In: …" at the bottom (`inputMatrix`,
      italic) connect an input to a track (`assignInput`/`clearInput`),
      their cells have no level drag, no feedback and no sidechain; their
      other columns are dimmed with the reason
- [ ] "+ Add plugin…" (Routing tab, top) scans once (built-ins at once,
      grouped by class) and creates an unwired module; "+" per track row
      appends it to the end of the track's chain (`addPlugin` track/at)
- [ ] Module column: class as a badge (MIDI FX / Instr / FX), a click on
      the name opens the parameters (knobs call `setParameter {plugin}`),
      × removes the module with a confirmation on the button
      (`removePlugin`)
- [ ] Clip bar (on the selected clip): ⧉ copies right behind it (also
      Ctrl/Cmd+D on the selected clip), ✂ appears only if the cursor or
      playhead is inside the clip, and splits there (also S); after the
      split the right half is selected; copies also cross section borders;
      the first clip selected in a browser names all clip buttons in the
      status line ("Clip buttons: ⧉ duplicate · …"), once only
- [ ] Clip bar on a narrow clip (or small zoom): if it does not fit into
      the clip together with a 30 px body to grab (and room for "+N"), it
      sits beside it (`.beside`) in free room — right of it, else left of
      it, over a neighbor only when both sides are taken — it never covers
      the body (a 2 s clip at 60 px/s stays movable) — no button cut off
      (`click_targets_flow`)
- [ ] Double-click on the selected clip opens it (MIDI editor or Audio editor)
      also when it lands on its clip bar — no button acts (a mouse click on
      a bar button acts after 250 ms unless a second click follows; Enter
      acts at once; `click_targets_flow`)
- [ ] Audio clip: ♪ transcribes the clip to MIDI (new track, same place,
      toast with note count and a hint about the instrument); ♪♪ as played
      chords (toast with hits, voices, register); 🥁 transcribes the drums
      (new track "Drums" that plays the Drum Kit at once, toast with the
      hit count and the track name — no hint about routing);
      reference, menu Make: choice melody/bass/all notes/played chords/drums + "To
      MIDI" puts the notes of the source in the reference range into the
      selected section (locked without a reference); "Notes only" shows them
      only in the analysis panel (count, register, note names, tooltip with
      times), there "Add as clip"
- [ ] Audio clip ⊞ splits drums into kick, snare, hihat, toms, cymbals (up to
      five new tracks at the same spot, percent in the status line; reachable
      in the clip bar at 1366 x 768 and phone size; `drum_kit_stems_flow`)
- [ ] Audio clip ⧈6 splits into drums, bass, vocals, guitar, keys, other (new
      tracks at the same spot, percent in the status line, silent stems named
      there; a clip over 60 s and a missing model give an error toast that
      says what to do; reachable in the clip bar at 1366 x 768 and phone size;
      `six_stems_flow`)
- [ ] Audio clip ⧈ and reference Make → "Stems to tracks" (in the range):
      the status line counts up the progress ("N% · separating stems") with
      Cancel, which leaves no tracks behind (`stem_cancel_flow`), at the
      end four new tracks (drums, bass, other, vocals) at the same place or
      in the selected section; errors (model missing) as an error
      toast
- [ ] Timeline = structure, editors = content (decision
      2026-12-20-timeline-structure-editors-content): the clip bar and the
      ± popover in the timeline offer nothing that changes what sounds in a
      clip (no Q, no gain/fades/loop/warp fields); loop restarts and warp
      markers show in the lane but do not react to the mouse; the ± popover
      names where the content settings are. Clip settings in the head of
      the Audio editor (`#aeProps`) and the MIDI editor (`#prPropsBtn`,
      "±", shown only while a clip is open) open the content fields below;
      Quantize in the Clip settings of a MIDI clip (`#prQuantBtn`, below
      Apply) quantizes it at once and the roll shows
      the moved notes; the Notes head stays one line at 1366 px
- [ ] Clip settings (Audio editor / MIDI editor) — audio: Gain dB, Transpose,
      Speed, Follow tempo (shows the current values; the toast names the
      measured source tempo; ticked, Speed is locked; unticked and Apply,
      the clip has its own speed and length again), Fade in/out, Curve, Reverse, Normalize
      (—/Peak/RMS; Target dB is prefilled by mode −1/−20 and only free
      with a mode, Gain dB is then locked; the toast names measured →
      target and the new gain), Crossfade (checkbox = flag of this clip,
      new and loaded clips on; in the ± popover of the timeline), curve "auto (convex in crossfades)" until a
      curve is chosen (shows the set one; Apply sends it only on change);
      Source BPM below Follow tempo (free while Follow tempo is ticked and the
      clip has no warp markers; empty = unidaw detects the tempo, or it stays
      if the clip follows already; the error without a pulse names this field);
      Loop (checkbox = loopClip over what the clip shows; off = one pass)
      with Loop passes (shows the current passes), Warp
      (choice shows the marker count; "to the beats (detect)" = warpClip
      detect, "clear" only on a warped clip; the toast names markers and
      source tempo), Warp mode (needs markers) and Warp markers as a list,
      one "second in the file = beat" per line (Enter = new line, a line that
      cannot be read names itself and sends nothing, an unchanged list sends
      nothing), Clip FX (choice shows the number of steps; "through
      <module>" per audio effect module of the project = processClip with
      FX tail s as tail, "back to the original" only on a processed clip;
      without an audio effect module the choice says "none yet" and a line
      below names the way, with the button Open Routing;
      the toast names module and render time or "original back"),
      Clip plugins (one chip per live plugin of the clip, readable on the
      popover background: click = its parameter card in the dock with "on
      clip <name>", × = removeClipPlugin at once; "+ effect" lists the audio
      effects, built-ins first, and adds at once — both keep the popover
      open, rebuild the row with the new chips and name the plugin in the
      toast; "+ effect" loads the plugin list only when the field
      gets focus — opening the popover never starts the scan, so Apply
      right after a start does not wait for it);
      MIDI: Gain dB
      (−48..24), Transpose (shows what the clip is transposed by, 0 brings
      the notes back; `midi_transpose_flow`); Apply/Enter
      sends only what changed; a click outside applies a change like
      Apply (a ticked Loop is not lost) and only closes without one;
      Esc and × discard; errors as a toast
- [ ] ± popover of the timeline (audio and MIDI): Start s (= `moveClip`),
      Length s (= `trimClip` right edge; with Start changed too, both go
      as one `moveClip {start, length}` = one undo step), Copy at s (empty = no copy,
      otherwise `duplicateClip`); fields show the position to 1/1000 s,
      only what changed goes out; each takes seconds or bar.beat — "bar
      3.2" (bar of the song, each section counts its bars in its own time
      signature) or "Verse 3.2" (in the section, like the label when
      dragging); Length takes a bar as the end of the clip; Copy at with a
      bar sends `section` + `startBeat` (the backend calculates);
      unreadable input: message "seconds or bar
      3.2", nothing goes out, popover stays; tooltips name the position as
      "bar 7.1 = Verse 3.1"
- [ ] Clip popover, first field Name (`#clipNameIn`, audio and MIDI):
      shows the clip name (a bounce: "node-2"); a changed, non-empty name
      goes out as `setClip rename` after the other ops of Apply (they still
      use the old name); the timeline shows the new name, the status line
      says renamed to "…"; a taken name is an error toast
- [ ] Clip popover and Clip settings stay in view: below the button,
      otherwise above, otherwise on the side with more room (or at the
      remembered spot), where they scroll inside themselves — every field
      (also "Fade out s", "Clip FX") is reachable at 1366×768, Apply stays
      visible at the bottom, "↓ More" beside it as long as something is
      below (a click scrolls there)
- [ ] Looped audio clip: ⟲ before the name, dashed lines where the loop
      starts again, waveform repeats; tooltip names the range of the file
      and the offset. Warped clip: short ticks at the bottom at the
      markers (visible on light and dark clip background; at the bottom,
      because the clip bar is at the top right), tooltip names marker count
      and source tempo. Processed clip (processClip): ƒx before the name,
      dashed edge, longer by the tail (waveform shows the reverb tail);
      tooltip names the steps (modules, tail) and the original file
- [ ] Clip with live plugins (addClipPlugin): ◇ before the name, only on
      that clip (the neighbour on the same track has none); tooltip names
      the chain; the parameter card of a clip plugin has no window button,
      no presets and no hosting choice (modules only)
- [ ] ARA editor (setClipAra): Clip settings of the Audio editor, last row
      "ARA editor" — the list names the installed ARA plugins or "no ARA
      plugin (VST3) installed", also when "+ effect" was opened before it
      (and the other way round); with one set its name opens the window, ×
      removes it with Undo in the status line. "Edit in …" in the head of the
      Audio editor only for such a clip, lit while the window is open, also
      after closing it by its title bar. Timeline: ARA before the clip name;
      plugin missing = ⚠ ARA, red dashed edge, tooltip with the way back
- [ ] Clip with a missing file (state `missing`): ⚠ before the name, red
      dashed edge, no waveform; tooltip names the file and the way back
      (put the file back or delete the clip); export/render shows the error
      as a toast
- [ ] Drag a warp marker: hover over a tick = accent color, ew-resize;
      dragging shows a line over the clip height and "beat N", snaps to
      sixteenths of the song tempo (Shift = free), stays between the
      neighbors; only the release sends a `warpClip` (one undo step), the
      toast names beat, marker count and source tempo; dragged too far
      (tempo to a neighbor outside 0.25..4x) the marker stops at the limit
      (`warpClip clamp`, backend), toast "warp marker held at beat … (asked
      …)"; any other rule violation = error toast, the tick jumps back
- [ ] Drag the first warp marker (beat > 0) to the right: the UI pins the
      clip start as a marker on beat 0 — what plays at the clip start stays
      there, the range before it is stretched (no error toast); if it is
      the only marker, one is added at the clip end. Source tempo and clip
      length stay, from the next marker or the clip end everything stays in
      its place; toast "(clip start pinned on beat 0[, clip end on beat
      N])" with undo, one undo step
- [ ] Double click into the large clip of the audio editor (not on a
      tick, the loop bar, a fade square, the gain line or an edge) sets a
      warp marker on the nearest sixteenth (Shift = free) — it
      pins what plays there, the sound stays; the first marker makes the
      clip tempo-following (the toast says so, with undo). Double click on a
      tick deletes the marker (toast with undo; the last one = clear). A
      click on a tick or the loop bar does not select the clip
- [ ] Setting, dragging, deleting warp markers sounds at once, also while
      playing (realtime warp since 2026-10-31): no loading bar, no striped
      clip; playback goes on without dropouts with the new markers; no file
      is created in `media/`
- [ ] Looped audio clip: loop bar at the bottom (above the comp bar in take
      lanes, above the warp ticks); handles at the restarts = loop length
      (start stays), drag the bar = offset (passes glide along, lines
      follow), Ctrl/Cmd+drag = loop start (length stays, the content follows
      the mouse); label shows the value (beats on tempo-following clips,
      otherwise seconds), snaps to sixteenths (Shift = free); one `loopClip`
      on release, clip length stays; the clip edges stay trim handles in
      the bar; errors (loop outside the file) as a toast. The bar takes
      clicks 24 px high (the strip drawn in it stays 10 px): a Ctrl+drag
      just above the strip moves the loop start, it does not copy the
      clip; also in the Audio editor (`loop_bar_flow`)
- [ ] Crossfade: if two audio clips of a lane overlap (the second starts
      inside the first and ends behind it), a mark lies over the overlap —
      dashed yellow = both play fully, dark with X = they fade (default: a
      new overlap and a loaded older project show X); ⋈ at the bottom of
      the mark switches both clips (the toast names both), tooltip names
      the length; the mark follows move/trim and leaves the start edge of
      the rear clip free for trimming (the first 8 px); the right edge of
      the mark is a handle for the end of the front clip, which lies under
      the rear one (hover: line in accent color, ew-resize; drag =
      `trimClip` on the front clip, the fades follow, toast "trimmed"); with
      a very small overlap (≤ 5 px) only after zooming in; the name of the
      rear clip starts behind the overlap (also at small zoom not under ⋈)
- [ ] Section tag: ⧉ copies the section with clip parts, automation and
      markers behind it, the toast names the name, clip count and the new
      markers ("Drop 2"), later sections visibly move to the right
- [ ] Clips across section borders: a clip is drawn through across the
      border (section line visible behind it); moving, copying, deleting a
      section or shortening it at the edge splits or cuts the clip there,
      extending splits it at the insert point — after the refresh the parts
      stand with their own names ("long6 2")
- [ ] Markers: double click into the ruler or key M (at the cursor or
      playhead) sets a marker ("Marker N", toast with time and bar); it
      stands as a flag in the ruler, dashed line over all tracks; a click
      puts the cursor there, dragging moves it (on release, error = toast
      and jump back), double click renames (Enter/Esc), × on hover deletes
      with an undo toast; tooltip names time, bar, section; insert/move/
      delete section takes the markers along visibly, ⧉ on the section
      copies them with a suffix ("Drop 2")
- [ ] Auto-section: if material reaches behind the last section (insert,
      drag, trim, copy, recording at stop), a new section appears at the
      end ("Section N", tempo inherited) and the toast names it
      ("new section … the material runs past the last section"); if the
      material pulls back in the same node (trim/delete/move), it shrinks
      or disappears and the toast says so ("auto section … removed")
- [ ] Insert of a file (button, drop, sample from the search) at a free
      place of a track with clips: it goes next to them and both sound;
      over a clip it is a take on a new lane, and the toast (red) names the
      clip in the way, the silent lane and the way back; a piano-roll clip
      over an existing one gives an error toast with the clip in the way
- [ ] Node with auto-section: badge "auto" in the song tree next to the
      kind, tooltip names the section(s); sections created by hand have no
      badge
- [ ] Record toast at the start says that the recording runs until stop
      (no auto-stop at the section end); the stop button stays reachable
- [ ] Piano roll: columns = sixteenths at the tempo of the section (beat
      lines stronger, bar lines by the time signature of the section — 3/4
      every 12 columns); thin lines follow the Grid choice in the header
      (1/4 … 1/32, 1/8T, 1/16T, off); new notes start in the grid cell
      under the click and are about one eighth long, moving goes by whole
      grid steps (a note between the lines keeps its offset), the clip end
      snaps to the grid; Ctrl = free
- [ ] Piano roll zoom: − + (time) and ↕− ↕+ (rows) in the header, greyed
      at the end of their range; Ctrl+wheel / Ctrl+Shift+wheel over the
      roll zoom around the pointer and do not zoom the page; keys,
      velocity and controller lanes follow; grid and zoom survive a reload;
      the header stays one line at 1366 px
- [ ] Piano roll: every note has a length handle at its right edge
      (ew-resize cursor, a line on hover; 4 px inside, 2 px past the note,
      so a 1/16 note keeps a body to move). Dragging it sets the note end
      on the grid (at least one grid step, Ctrl = free), the start stays;
      a click on it removes nothing (`note_length_flow`)
- [ ] Piano roll, new clip: Start s takes seconds or "bar 7", also behind
      the end of the song (a section grows there); the button names the
      section that takes the clip; empty again after adding, hidden while a
      clip is edited (`fine_controls_flow`)
- [ ] Piano roll, new clip: drawn notes and the length stay on their beat
      when the start moves to a section with another tempo — Start field,
      play cursor, selected section — or the section gets another tempo
      (`draft_tempo_flow`)
- [ ] Piano roll with a slow save: a drag that begins while the last
      change is still saving goes on to the release; the redraw waits for
      it (`afterRelease`, `note_length_flow`)
- [ ] Any drag or click that begins while the UI loads a new state (change
      from outside, slow `state`): the control stays under the mouse to the
      release, then the new state shows (`loadToDraw`, `drag_redraw_flow`)
- [ ] Open module card after Ctrl+Z and Ctrl+Shift+Z: slices, cables,
      modulation, All parameters and the file of Scree show the song without
      closing the card; the parameter search stays (`cardLoad`,
      `card_undo_flow`)
- [ ] Every change in the module card (cable, route, swap, preset, sample,
      file) turns the Undo button on, also with auto-branch off: the handler
      ends with `refresh()` (`card_undo_flow`)
- [ ] Piano roll with a slow Quantize, clip length, Transpose or
      controller save: a drag that begins before the reply goes on to the
      release and is saved after the op, on top of its result; the other
      notes show what the op did (`prInTurn`, `prMergeNotes`,
      `roll_reload_flow`)
- [ ] Clip open in the MIDI editor and changed from outside (agent, other
      window): notes, velocities, curves and length show by themselves; a
      drag during or after it keeps both the change and the drag
      (`prReloadNotes`, `roll_outside_flow`)
- [ ] Clip open in the MIDI editor, then Undo and Redo: it stays open and
      shows the notes and length of the song, also when a node of
      auto-branch goes or comes back; when undo takes the clip itself away,
      the roll is empty (`showCurrent`, `roll_undo_flow`)
- [ ] Piano roll when editing a clip: controller lane under the roll,
      scrolls horizontally with it; the choice on the left shows Mod/Expr/
      Sus/Bend and every controller of the clip (• = present in the clip);
      dragging draws one value per sixteenth (pitch bend around the center
      line), Alt+drag deletes, a change of the notes leaves the curves,
      error = toast; "Export .mid" next to "Done"
      writes the clip to `exports/`
- [ ] Piano roll, MPE: a note with expression (bend/pressure/slide) has an
      orange border and its tooltip lists the points; its bend is an orange
      line from the note's row (one row = one semitone) to the note end.
      Shift+drag on a note (edited clip) draws a bend ramp, the status line
      names the semitones (and, with MPE off in the 4OSC, the switch in its
      card, no op); dragged back to its row
      removes the line; in a new, not yet added clip Shift+drag says "Add
      the clip first". Moving or lengthening a note in the roll keeps its line
- [ ] 4OSC module card: checkbox "MPE" under the settings (also the guide
      target `[data-setting="MPE"]`)
- [ ] Card of a VST3/LV2 instrument and of External MIDI: switch "Reads MPE"
      in the built-in view and in the list, its tooltip says what it does; an
      effect has none
- [ ] Routing tab: "+ Before Main…" offers only audio
      effects (limiter, compressor …) and puts them before Main —
      matrix/chains then show all paths through the module
- [ ] One plugin card at a time (`.onecard`), on the right next to
      chain/matrix/console; a click on another module replaces it, the same
      click or × closes it; card and chains each scroll on their own,
      scroll position stays on redraw
- [ ] Plugin card: parameter search ("find parameter", `paramQuery`, all
      words in one name, `a|b` = or; "glide" also finds 4OSC "Legato")
      with count "80 of 776 parameters";
      "more …" loads more (limit); focus stays in the field while typing;
      the hint `note` (no match with all words) stands below
- [ ] Plugin card: number field per parameter (on the right, shows the
      plain text): number + Enter = value in the displayed unit (`real`),
      without a unit 0–1 (`value`), word = `text` ("Saw", "On"); Esc
      discards; errors in the status line, the field shows the old value
      again
- [ ] Plugin card: knobs show the plain-text value ("440Hz", tooltip with
      real value and range); 4OSC shows its settings below (Wave/Unison
      per oscillator, LFO, filter Type/Slope, effects on, Voice Mode,
      Voices) as choice/switch/number, errors as a toast
- [ ] Sampler/Drum Kit: a click on the module name opens the card with the
      mapping (key, name, ▶ preview, × remove) and the search (Enter or
      "Find"; hits with folder, ▶, "+" onto the key in the number field —
      default the next free one); "no samples — search below" with an empty
      sampler; hint toast while libraries are indexing
- [ ] Sampler card, search "Sound": analysis line shows "N of M samples
      analyzed · K without analysis"; "No analysis…" asks for the folder and
      confirms the deletion, afterwards a chip "no analysis: <folder>
      ×" stands there (tooltip: whole path); a click on the chip releases
      after a confirmation; errors (relative path, already blocked) as a
      toast; the line wraps on a narrow card instead of squeezing the text
- [ ] Sample folders: Folders… next to the filters of every sample search
      (sampler card, Find similar, Ctrl+K on samples; also "Sample folders" in
      Ctrl+K) lists the folders with count and path; the built-in kits have no
      Remove. + Add folder… opens the folder dialog without songs and test
      projects ("Folder of this song" on top, "Add this folder"); a path typed
      without Enter counts, a wrong one keeps the dialog open with the error.
      Remove asks first, names a sound analysis that gets lost, and takes the
      hits of that folder out of the card; Esc in the folder dialog leads back to the list
- [ ] Sampler card: ⚙ per sample opens velocity layer (vel – ), round-robin
      group (RR), choke group and attack/release in ms; change on
      Enter/leaving the field, errors and warnings (release on a one-shot)
      as a toast; set values stand briefly in the row (v64–127 rr1 ch1 A20
      R300); Shift+"+" puts a hit additionally onto the key (layer/round
      robin); "+" onto a key with one sample swaps only its file (gain,
      mute and ⚙ settings stay; the row takes the new file name), onto a
      key with several samples it replaces them
- [ ] Sampler card: ⚙ starts with name, dB, pan, root, start s and length s;
      the fields stand side by side, not one per line; a new name shows in
      the row at once
- [ ] Sample search: "one-shots and loops" and "any kind" under the field
      filter both Name and Sound (from the sound analysis), search again at
      once and stay for the next card; the line below says how many samples
      are not analysed yet. The same two choices stand in the global search
      (Ctrl+K) while its chip is on samples, also without a sampler
- [ ] Sampler card: ⚙ also has dB (-96 … 48), a set gain stands in the row
      ("-60 dB"); M per row mutes a sample — M lit, key and name crossed
      out, a second click unmutes; both are one undo step each
- [ ] Sampler card, row Slice under the samples: source (audio clips of the
      song, samples of this sampler), by onsets | pitch | beats — only the
      fields of the chosen way show (sens %, or beats and BPM "auto") —,
      from key, Slice; wraps on a narrow card. The slices fill the list, the
      status line names their keys with Undo; ▶ on a slice plays only that
      slice. No source at all: no row
- [ ] MIDI clip, Clip settings, Quantize: fields Grid, Strength % and Swing %
      (default 1/16, 100, 0; then the values of the last run) with their own
      button below Apply; Enter in a field quantizes, Apply does not; above
      100 % the status line says so and nothing is sent; a changed Gain or
      Transpose is applied first; toast with the number of moved notes;
      copies of the same pattern follow; Ctrl+Z
- [ ] Plugin card: under the title category · purpose from the core set
      (pluginInfo); with a short note an ⓘ, the tooltip shows it
- [ ] Plugin card of a plugin that appears in recipes: line
      "Recipes: <title> · …" (pluginInfo `recipes`, discarded ones not),
      tooltip per recipe with kind, status, stars and id
- [ ] Plugin card with a profile (e.g. 4OSC): tooltip on the knob name shows
      the measured effect and "needs: …"; knobs that only work with a
      switch are underlined with dots (Pulse Width 2 → Wave 2)
- [ ] Plugin card: preset line at the top (search by category/name, choice
      "Category / Name", tooltip with count); "Load" loads (toast with the
      number of changed parameters, knobs and settings updated, Ctrl+Z
      takes it back); "Save…" asks for a name ("Category/Name" works) and
      creates a unidaw preset, the list shows it afterwards; Surge XT shows
      the factory patches, Diva the .h2p presets, 4OSC/testgain only their
      own; the list shows a preset name whole at 1366×768 and on the phone
      (it wraps to its own line when the row is too narrow)
- [ ] Preset line with a catalog (MDA JX10): search by sound ("bright pad",
      "bass hard attack") finds matching presets, the list shows "· class",
      tooltip on the entry the sound words; without a catalog (4OSC) as
      before
- [ ] Preset line, All plugins (only on an instrument that plays a track):
      on = highlighted, hits carry the name of their plugin; Load first puts
      that plugin on the track, then the preset, and opens its card; two
      undo steps bring the old instrument back; the class list offers only
      classes with hits; words and choice survive a redraw of the card
- [ ] Preset line, key ≈ (sound search): on = highlighted, placeholder
      "describe the sound …"; a description ("warm e-piano") orders the
      list by similarity (" · 0.31" at the entry), explored sounds stand
      with ✦ and tooltip "explored from <preset>"; "Load" loads them too
      (toast with changed parameters); if vectors are missing, a toast says
      so; ≈ off = name/word search again
- [ ] Track header shows the targets of the track ("→ 4OSC · Main",
      `routes`) or "not routed — silent"
- [ ] Routing switch Simple/Complex (`.rmodes`, remembered in
      localStorage), the mixer is its own tab — all views show the same
      graph; "+ Add plugin…" and "+ Before Main…" at the top next to the
      switch
- [ ] Simple: one chain row per track (slots → Main), reorder slots by
      drag (`setChain`), "+" appends a new or linked plugin with one op
      (`addPlugin {at: chain}`); list, links and search offer only classes
      that fit: audio track and group audio effects, MIDI track an
      instrument or, once it has one, audio effects, and MIDI effects (they
      go in front of the instrument); an error names the plugin and leaves
      no loose module; × removes with a confirmation; wet knob per slot;
      "+ send" only with allowed targets (matrix reason empty) outside the
      chains of all tracks and groups, for a MIDI
      track with an instrument the effect buses first (sent from the end of
      its chain, "post → target"), gone while frozen; send chip
      with level and ×; Main struck through = chain does not reach Main;
      a send behind the last module (`postSends`) does not make the row
      complex: chip "post → target" behind Main with level and ×, slots
      stay
      draggable, after reordering the send hangs on the new last slot
- [ ] Simple: rows with Complex parts are dashed, read-only, name the
      reason and offer "Edit in Complex"; buses (modules outside the chains)
      as their own rows with a Main switch
- [ ] Simple: a chain that runs into the master chain shows at the end the
      name of the first master module (green, not struck through), likewise
      a bus that runs into the master chain (no Main switch); the master
      modules stand as the last bus rows in their order with the mark
      MASTER and "→ next module" (last one: Main switch); "+ before"
      in front of every master module offers only audio effects and puts
      the new module before it (`addPlugin {at: master, before}`), afterwards
      it stands in the row before it, errors as a toast
- [ ] Mixer (Mixer tab, `renderMixer`): one channel strip per group track
      (inserts → sends → pan → fader with level → S/M → output), then buses
      (modules outside the chains) and Main; with many tracks the bar
      scrolls horizontally, nothing wraps
- [ ] Mixer: fader and pan send `trackMix` while dragging, on release the
      state comes (refresh); double click = 0 dB or center; all the way
      down = −∞; the tooltip names the place of the fader (`state.fader`:
      after the own chain, at the instrument, shared with …); MIDI without
      an instrument: fader and pan locked, "no fader"; automated =
      dashed like the other knobs
- [ ] Mixer: the level stands next to the fader, runs along with the header
      meter of the same track while playing (measured at the place of the
      fader, also with MIDI) and falls back at stop; click = analysis of
      the track, main level in the Main strip
- [ ] Mixer: the Main strip has a fader (`#mxMainFader`, `mainMix`) with
      its dB value below; dragging sends while moving, release refreshes,
      double click = 0 dB; the master fader of a Mackie Control moves it;
      top, bottom and level meter of the Main fader and its dB value sit
      on one line with the track faders (desktop and phone)
- [ ] Mixer: the strip of a group (submix) is built like a track strip —
      pan, fader, level meter, dB value and S/M sit on one line with the
      track faders (desktop and phone); a new kind of strip gets a spacer
      (`.mxsends`, `flex: 1`) above its pan or fader
- [ ] Transport: LUFS display next to the main level ("M … S … I … LUFS"):
      while playing M (400 ms) and S (3 s) run along, I since play start,
      "–" until measured values are there; after the stop dimmed, only I
      stays; click = analysis of the song; below 1250 px only I, below
      1100 px gone (buttons on the right stay visible)
- [ ] Mixer: sends with level (`setEdge`) and a pre/post/midi mark (pre =
      before the fader, so before the chain; post = behind the last module,
      that is where the fader sits — not "complex"), "+ send" only with
      allowed targets; sidechain as "key → module" on the source strip,
      "key ← track" on the bus; frozen track violet with "frozen" over the
      inserts, fader/pan/sends stay usable, the snowflake thaws it; lanes:
      choice of the playing take (`laneActive`) only with more than one
      lane
- [ ] Mixer: the bar "Snapshots" sits at the top of the Mixer tab (on the
      phone inside the window): list, Recall, Save…, Delete; without
      snapshots the list says "none yet" and Recall/Delete are off; Save…
      asks for a name, Delete asks first; after Recall the status line
      names the snapshot (and what was skipped, in red) and offers Undo
- [ ] Complex: a connected cell shows its level as a fill, drag vertically
      = `setEdge`, double click = 100 %; loop cells (orange dashed) create
      a feedback edge on click, Shift+click toggles feedback on every
      allowed cell; feedback card on the right with level and delay
      (minimum one block)
- [ ] Sidechain: Ctrl/Alt+click on a cell puts the key into the second
      input (cell violet dashed with "SC") and takes it away again; without
      a sidechain input the toast names the reason (`sidechainReason`);
      sidechain card on the right (also in simple mode) with × per key
- [ ] The target list of the lane names modules by their own name, two
      equal plugins apart by their id, with the unit behind the parameter;
      value and points of a plugin parameter read in Hz, dB, ms or words,
      not in % (`automation_names_units_flow`)
- [ ] With the lane open, a new, renamed or removed module shows in the
      target list without a reload of the page, also after undo; the lane of
      a removed module shows the fader (`automation_names_units_flow`)
- [ ] Automation: "A" in the track header opens the lane under the track
      (orange if the track has automation); the choice is grouped
      "This track" / "Plugins" / "Other connections", automated targets
      with ●; a click sets a point, dragging moves it (between the
      neighbors), both snap to the grid of the zoom and to section borders
      (Shift = free; moved only up or down a point keeps its time), double
      click deletes, Shift+click switches step/ramp (filled point = step); "Clear" (orange, only with a curve) removes the
      whole curve in one click without a confirmation — the fader keeps its
      plain value, the status line names it ("… removed — it stays at …")
      with Undo, also when the click opens a new auto node; without points
      the lane shows the base value dashed plus a hint
- [ ] Bent ramps: every ramp that rises or falls has a small square in its
      middle; dragging it up/down bends the ramp (filled square = bent,
      the curve follows while dragging, after release it shows the
      engine's shape); double click on the square makes it straight again;
      Shift+click on a point (step) drops the bend; tooltip of the square
      and of the point names the bend
- [ ] LFO in the lane: the number field between rate and depth is the phase
      (0–1); the dashed wave shifts with it; the row stays inside the
      track head and wraps there, also on the phone
- [ ] LFO in the lane: ∿ puts an LFO on the chosen target (blue = on,
      "A" in the track header orange also with only an LFO, targets with
      LFO in the menu with ∿); open, a row wave / rate (note values and
      Hz) / depth, tooltip of the depth names the swing; the lane shows the
      wave blue dashed (also without points); ∿ a second time removes it
      with a confirmation on the button
- [ ] MIDI learn in the lane: button "MIDI" next to ∿ (tooltip names the
      target); click = red and pulsing ("…"), the status line asks to move a
      control; a CC assigns it: the button shows "CC<n>" (blue), the status
      line names CC, channel, port and target; click while learning stops
      it ("MIDI learn stopped"); "CC<n>" clicked twice (confirmation on the
      button) removes it; the knob moves the lane knob / fader while the
      song plays and records with the record-automation button on
- [ ] Step modifier in the ∿ row: type choice lfo/step (switching to step
      creates steps 1 0 −1 0); with step, instead of the wave, a narrow
      text field with the steps (−1..1, space/comma), Enter accepts, Esc
      resets, an invalid list = error toast and old steps; rate = length of
      one step (tooltip says so); the lane shows the steps blue dashed in
      time
- [ ] Group automation: "A" in the group header row opens the lane under
      the header row (orange if the group has automation/modifier);
      choice "This group" with volume/pan of the group; the knob in the
      lane sets the group fader (`groupMix`); ∿ here too
- [ ] Volume/pan of the track as knobs in the lane (`trackMix`), double
      click = 0; automated knobs (lane, wet, send, feedback, matrix cell
      with "A") marked dashed, tooltip names the lane
- [ ] Automated volume/pan (lane knob, mixer fader and pan, group fader in
      the header row) moves along with the curve while playing, value text
      too; not while it is held or just moved; not at all while automation
      recording is on (curve button not "off") — then a fader can be grabbed
      again and again and records over the old curve; after stop it shows
      the value from `state` (curve at the playhead)
- [ ] Dragging the volume/pan knob in an A lane is smooth: the knob keeps
      its width while the value next to it changes ("0 dB" → "−12.5 dB"),
      it never jumps back under the mouse
- [ ] A drag whose first value opens a new node (auto-branch, also during
      automation recording) keeps going: the redraw for the node waits for
      the release, the knob follows the mouse to the end of the drag
- [ ] A slider inside a draggable element (wet and send level in a chain
      slot) follows the mouse to the release: the element is not draggable
      while the slider is pressed (`keepSliderDrag`), it is again afterwards
- [ ] Small knobs (`input.rwet`) have a visible track — the global
      `input[type=range]` rule is more specific than a plain class
- [ ] Levels while playing: main meter next to the time, one meter per
      track header (green → yellow → red over the whole width); after the
      stop all fall to 0; a click on a meter analyzes song or track
      (result in the analysis panel: LUFS · LRA · dBTP · Peak · PLR),
      Analyze in the analysis panel measures a chosen range (the export
      popover has no Analyze)
- [ ] Analysis panel (right column, under the reference down to the
      bottom): every result (Analyze, Compare, Tempo, Key, Structure,
      Voice, Drums, Match, Tune, Repeats, Layers, Cross-check, Classes,
      Split, Describe …) is an entry, the newest on top and marked, with
      number, target and range; stays across tabs and node changes; ×
      removes one, the trash can in the header all; a project change
      empties the list; the status line says only "… result in the
      analysis panel"
- [ ] Compare result: switch Octaves | Thirds above the timbre bars —
      Thirds shows 30 narrow bars (labels only at 32, 63 … 16k) that fit
      into the right column without a cut-off bar; the choice stays for
      the next Compare
- [ ] Compare longer than 60 s: below the hints the button "Compare
      articulation" (up to 60 s the articulation is in the hints at once);
      it compares again into the same card, a bar with percent and Cancel
      run there, the page stays usable, then its hints (or "no clear
      difference", "too few notes") join the others; Cancel brings the
      button back, × on the card ends the job
- [ ] Analysis on material from a blocked folder (sampleLibraries
      noAnalysis):
      ML ops (Voice, Audio→MIDI, Stems, Classes, Match/Tune) show the
      rejection with track and file in the status line; measurements
      (Tempo, Key, Structure, Drums, Compare) show their result and then
      "licence: …" in red in the status line
- [ ] Analyze in the panel header: target (Selected track · Song ·
      Reference source · File…) × range (Selected section · Whole · Ruler
      selection · Reference range); file targets only Whole/Reference
      range, song targets not Reference range (locked options); without a
      selected track or reference a message instead of nothing; "Selected
      section" without a selection = section under the playhead; File…
      asks for the path (suggestion: the last one)
- [ ] Reference panel without a reference: only Load…, ●, one sentence
      (load a song or record with ●) and the menus Describe and Part (both
      work on a track or without a reference: Describe track, Split); the
      choice list only when there are earlier references or captures; no
      chip, stems, range, grid, Compare/track buttons or Make. With a
      reference the whole form. A guide step on a hidden reference button
      (place compare-reference, 3D of the spectrum-3d guide) lights up Load…
- [ ] Analysis panel: Tempo next to Analyze takes the same target and range
      (selected track or song); the result has a line with the bar starts in
      seconds, the beats in its tooltip
- [ ] Reference panel: ⚙ next to Match and Tune (number of presets,
      class of the presets, seconds, knobs by name; empty = default; with a
      class the result line says "only pad"); Make: lowest and highest
      note (E1 or 28; an unreadable note names itself and sends nothing) and
      the MIDI track that gets the clip; Repeats says who plays when the
      stems are loaded
- [ ] Part → Split…: a window, no typed paths — the file to split (the
      reference source at first, Choose… takes another), + Examples… takes
      several files at once, each named after its file, name editable, ×
      takes it out; Split is locked below two examples; an error keeps the
      window with its entries; the card gives levels with one decimal
- [ ] Recipe popover: Notes, and "chosen plugins" with one tick per plugin —
      none ticked = message; the popover stays inside the window
- [ ] Without a project: to the right of "Start a song idea" reference +
      analysis; Load… puts the file under `<config>/references/`; Tempo,
      Key, Structure, Describe (Reference), Repeats, Layers, Split and
      Analyze (target Reference source/File…) work; what needs the own song
      (Compare, track buttons, Classes, Cross-check, To MIDI, Stems to
      tracks, Compare stems, From section, targets Selected track/Song) is
      locked — Voice and Drums only until File… has a file; a project opened afterwards without its own reference takes
      it over together with the range
- [ ] Inserting the same file again or loading it as a reference (same
      name, same content) takes the existing one in `media/` — no "-2";
      other content under the same name gets "-2"
- [ ] Follow (button next to Play/Loop, key F, remembered in the browser,
      default on): while playing the playhead stands in the middle of the
      view, the timeline moves evenly under it; at the song start it first
      moves to the middle; a loop jump jumps along; off = the view stays
      (scroll freely); the toast names the state
- [ ] Scrolling the timeline past the playhead: the green line goes behind
      the track heads, it is not drawn over their names and buttons (test
      `playhead_heads_flow`); scrolled back it is there again
- [ ] Playing on a loaded machine: the playhead runs evenly and does not
      jump back; a click in the ruler and a loop jump still count at once
- [ ] Playing with another tab in front of the timeline (View → +
      Goniometer): the clock and the video run on; back on the timeline the
      playhead stands at the clock
- [ ] Play on Push 2, Mackie Control or over OSC (`/unidaw/play`) starts
      where the clock stands, like Space: after a click in the ruler there,
      with a section selected at its start, else where Stop left it; the
      cursor in the ruler is the same in every window and after a reload
- [ ] Ruler: Shift+drag selects a time range (green band), switches
      Analyze to "Ruler selection"; a click in the ruler or Esc removes the
      selection; zoom keeps the band at its time
- [ ] Layout variant B (default arrangement): right column "Video ·
      Reference · Analysis" (areas after the timeline, opens at 368 px,
      below 1500 px width 320 px and the tree 240 px), the
      reference on top, below it the analysis panel down to the bottom;
      button top right (`#rightBtn`, highlighted = open) collapses it like
      `#sideBtn` does the tree (remembered); at 1366×768 all reference
      buttons fit without scrolling (part chips at most three rows, then
      only they scroll), menus open in view; below 900 px it is closed and
      the button shows it as a bar
- [ ] Reference at the top of the right column (`#refStrip`, visible in
      every tab): choice of the references of this project (earlier ones
      stay in the list, plus earlier captures), "Load…" uploads a file
      (remembered per project); without a reference the buttons are locked
      and the chip says "no reference"
- [ ] Set the reference range once: chip at the top right ("Ref Bass Chorus
      1 98.16–142.43 s · 129.9 BPM", tooltip with file, range, grid) shows
      what every reference button calculates with; part chips from
      "Structure" (one click sets start/end, with a grid the first one on
      the start of the part), "Whole" = whole source, "From section" = as
      long as the selected section; fields Range (start–end s) and Grid
      (BPM, bar one at s), wrong input = message and old value;
      remembered per project in the browser (applies only to the same
      reference file); no reference button asks for the range by prompt any
      more
- [ ] Source Mix | Vocals | Bass | Drums | Other: stems come from the stem
      cache of unidaw (no upload); italic = not yet used in this browser —
      the click fetches them from the cache (at once, "stems of the
      reference from the cache") or separates the whole reference once
      (status line counts %, ⟳ on the right, stems buttons orange); after
      that all buttons calculate with the stem; Compare with a stem
      measures the selected track against it (without a track a message)
- [ ] Track buttons "Track <name>: Voice · Drums · Match · Tune": the name
      follows the click on a track header (without redraw); without a
      selection the label reads "Select a track:" and the Describe switch
      "Track" (no "–")
- [ ] Menus Describe ▾ · Part ▾ · Make ▾ under the buttons (fit at
      1366×768 without scrolling); click outside or Esc closes; Describe
      with switch Reference | Track <name>: Describe voice/timbre/drums of
      the source in the range or of the selected track in the selected
      section (otherwise the one under the playhead) → entry in the
      analysis panel (values, bars in monospace, hints)
- [ ] Make → "Compare stems…": dialog with a choice for every own track
      (— / Vocals / Bass / Drums / Other stem), guessed from the names (Vox
      → Vocals, Drums/Kick → Drums, Bass → Bass, MIDI tracks otherwise
      Other); Compare fetches missing stems (as above) and writes per pair
      roles, level difference, deviations and hints into the panel;
      Esc/Cancel closes
- [ ] Compare (reference): measures the selected section, otherwise the
      song, against the reference range (`referenceStart/End`); table
      Mix/Reference/Diff and the band bars (orange = more in the mix,
      blue = less, ±12 dB) in the analysis panel, hints below
- [ ] The comparison table also shows PLR, crest, floor and clipped peaks
      (tooltip per row explains the value; missing values as "–"); the
      analysis by a click on the meter names PLR and, if present, the
      number of clipped peaks
- [ ] Reference: "Tempo" (locked without a reference) measures the range
      (whole without a range) and shows BPM · time signature, bar 1, bars
      and confidence (tooltip: candidates, hints); if there is no BPM in
      the grid yet, it sets BPM and first downbeat there; "Use as reference
      grid" always sets them; "Use for <section>" sets tempo and time
      signature of the selected section (otherwise the first) and the tempo
      tag in the band shows it; without a pulse an error message instead of
      an entry
- [ ] Reference: "Key" (locked without a reference) measures source and
      range with the grid and shows key, confidence, the most frequent
      chords and the chord sequence as chips with a bar number (tooltip:
      time, confidence; on the key: scale and alternatives)
- [ ] Reference: "Structure" (locked without a reference) analyzes the
      whole source (with the grid, if set), makes the parts into range
      chips ("Chorus 2" …, remembered per reference), sets a missing BPM
      and shows bars · tempo · key and the parts as a band (width =
      duration, color = letter, brighter = more energy; tooltip: time,
      bar, energy, chords); "Build sections" appends the parts as sections
      to the song (tempo tags and bars visible), an error in the batch
      appears as a toast
- [ ] Loading indicator: if a request takes longer than 0.3 s, the status
      line (bottom, after the last message) shows what is being waited for (e.g. "switching node
      (loading plugins) — loading plugins 2/3 · Surge XT … 0.4 s"), with
      seconds and the number of other waiting requests, below it a bar
      (plugin i of n, otherwise a running stripe); it disappears as soon as
      everything is answered. The phases come from `GET /progress` (answers
      also while the daemon is loading): saving / reading the node / loading
      plugins / connecting the routing / loading samples, on the first play
      "preparing audio"
- [ ] If an agent holds the daemon (long command, not from this page), the
      bar shows it with "(not from this page)" — no silent hanging
- [ ] Background: if stem separation or sound analysis runs, the status
      line shows on the right "⟳ separating stems 42 % · analysing samples
      120/800"; without background work the display is gone
- [ ] While the daemon is loading, no display polls pile up (position,
      levels, inputLevel, interfaceMeters pause): play right after a node
      change waits only for the change, not for dozens of polls
- [ ] Node button "Bounce" (wave with an arrow, on every node that is not
      terminated): renders the node and creates a new branch under it
      (loading indicator "bouncing the node to audio"); the new node is
      open, shows a track "Bounce", the sections and the markers, badge
      "collect"; Shift+click only the selected section (with its markers,
      moved to the front; if it has a tempo ramp, the next section follows
      as the target, the toast names it); toast names label and number;
      undo takes the branch away again; errors (terminated node) as a toast
- [ ] Song tree "A/B": on = bar at the bottom (▶/❚❚, position, time, loop,
      buttons "1: #n" per prepared node, ✕); a click on a node (also the
      current one) prepares it (loading indicator "rendering") and switches
      at the same position, the audible node is outlined in the tree; keys
      1–9 switch, Enter on a node switches, Space plays/pauses A/B (also
      with the focus on a node) and not the song, a song that
      plays stops at ▶; a render that does not load is an error in the
      status line; off = project unchanged, Space plays the song again
      (`ab_compare_flow`, `tests/ab_compare_check.js`)
- [ ] A/B bar at 390 px: whole bar inside the window with every control
      (▶, position, time, loop, ✕), the nodes in a row of their own below
      (`ab_bar_phone_flow`)
- [ ] Recipes tab: search field (text over title, goal, tags, plugins,
      steps; searches while typing and on Enter), kind (any kind/
      sound/chain/workflow/mix target), status (not rejected = default,
      drafts, checked, rejected, all), Reload, "Save…"; the line says
      "N of M found" (and the number in the catalog); an empty catalog says
      "No recipes yet" and names "Save…" (no op names), no hits the way
      back ("clear the search or the filters")
- [ ] Per recipe: ▸/▾ title (tooltip goal/id/location), status chip, five
      stars (click sets 1–5, rateRecipe stars), kind and step count,
      plugin and tag chips (click filters, active filter as a chip
      "tag: … ✕"/"plugin: … ✕" in the bar, click removes it),
      "applied N× · worked ok of used" (only if used), player for the
      audition (if present), Approve/Reject/Apply; Approve moves it into
      the catalog (list reloads), Reject takes it out of "not rejected"
- [ ] A click on the title opens the details (recipeInfo): goal, notes,
      tracks, ingredients (plugin with the knobs that differ from the
      default), steps (op calls in mono, tooltip with all parameters; text
      steps with "by hand"), origin, variants, warnings, review comment,
      latest feedback (✓/✗); below it a note field with "Worked"/"Did not
      work" (rateRecipe used/ok/note) and "Comment" (empty = hint toast);
      opened ones stay open after reloading
- [ ] Apply: onto the selected track of the kind the recipe needs for its
      first track (audio or MIDI track header clicked; `recipeInfo`
      before), otherwise new tracks; toast names the track; creates a
      branch (with auto-branch off or a fresh node in the node), the toast
      names the node and offers "Back to #<parent node>" for comparison;
      Shift+click = automation from the selected section, otherwise the one
      under the playhead; a missing placeholder ($tempo …) = prompt for the
      value, abort = error toast without a change; only text steps = error
      toast and the steps open; a kept fader and steps by hand are named in
      the toast
- [ ] Recipe button (leaf icon) only on the current node: popover with
      "Find a recipe to apply here…" (brings the Recipes tab, search
      focused) and the save form (title = node name, goal, kind, tags, From
      = what the node brought or the selected track, only the selected
      section, for workflow a steps field with one line per step); "Save…"
      in the strip opens the same form, the popover stays in view (opens
      upward if there is no room below); errors (e.g. without a goal) as a
      toast, the popover stays open; a node without plugins (only a fader
      move) names the choices at From and puts the focus there; success names plugins, steps and
      warnings, the new recipe stands open in the list; Enter saves (not in
      the steps field), Esc and click outside close
- [ ] Agent tab: CLI choice (only installed CLIs — Claude Code, OpenCode;
      hidden when there is none, locked while the agent runs), Start/Stop
      in one button (`#agentStartBtn`),
      Refresh (looks for the CLIs again), status ("Claude Code is running",
      "… is working …", "not running", "no agent CLI found"); without a CLI
      the install hint in warning color and Start locked
- [ ] Agent tab after Stop: Start continues the conversation (line "it still
      knows this conversation"), New chat (`#agentNewChatBtn`, only while
      there is one to continue) begins another; whenever the agent does not
      know the messages above, a line in warning color says so
- [ ] Agent chat while the agent works: the field and Send stay usable; a
      message sent then shows dashed with "Waiting — the agent has not read
      it yet", then "✓ The agent got it", after Stop "Not read — the agent
      ended before"; also in the answer area of the search
- [ ] Agent chat: own messages right in a box, answers left, every tool call
      as a mono line "▸ <op> {params}" with ✓ (green) or ✗ and the error
      (red), hover = the reply of unidaw; an error of the turn or the end of
      the CLI (with its last error line) as a red line; the chat fills the
      dock height, only the log scrolls, the input row stays visible at any
      dock height; Enter sends, Shift+Enter is a new line, the field empties
      after sending; input locked while not running, Send locked while the
      agent works; the song redraws by itself when the agent changes it
- [ ] Markdown of an answer (chat and "Ask the agent" in the palette):
      **bold**, *italic*, `code`, lists, headings as a bold line, fenced
      code as a block that scrolls sideways, tables as tables (words stay
      whole; one wider than the chat scrolls in its own box, the chat stays
      as wide as it is, also at phone size) — no `**` or backtick visible;
      text with a single `|` stays text;
      HTML in an answer shows as text; own messages stay as typed; a
      question at the end of an answer with a list still stands out
- [ ] Changes of the agent: after the answer of a step that changed the
      song a box "N changes in this step" lists them (op · track · clip ·
      module · parameter · section); a step that only read has no box; the
      changed places (track row, mixer strip, routing row, clip, module,
      section) light up green for a few seconds and stay marked across the
      redraw; a click on a change marks it again and scrolls to it (not on
      screen: a hint which panel shows it); "Undo this step" takes back
      exactly these changes, the box then says "— undone" with the changes
      crossed out; the button is locked with the reason as tooltip while a
      later change lies on top, after the undo and when the history was
      cleared; the history of the chat (reload) shows the boxes without
      marking anything
- [ ] Producer chat: a running op shows "▸ <op> {params} …" with pulsing
      dots until ✓/✗; an answer that asks back (a line ends with "?",
      options may follow) has an accent bar on the left, a plain answer has
      none; the log jumps to its end after sending
- [ ] Following the chat: at its end the log follows every new line to the
      last row — also a long Markdown answer, a hint, the box of a step,
      after the Agent tab was hidden and after the dock was resized;
      scrolled up by the user it stays where it is and "↓ New" floats at
      the bottom of the log (gone again at the end or after its click)
- [ ] Jumping in a long log: "↑ Prev" / "↓ Next" next to the status put
      the own message before / after the top of the view at the top, its
      answer under it, with a short frame; after the last one "↓ Next" goes
      to the end; both are locked where nothing is left; Alt+↑/↓ do the
      same anywhere in the Agent tab (also in the message field, which
      keeps the focus), the tooltips name the keys
- [ ] Current node with all buttons: the name stays readable (at least
      4.5 rem), the buttons move into a second row instead of running out of
      the tree
- [ ] Reference, Part ▾ "Repeats" (locked without a reference) searches
      the reference range (without a range a message) in the whole song:
      the places found with similarity and level and the hints in the panel;
      loading indicator "looking for repeats …" during the search
- [ ] Reference, Part ▾ "Layers" (locked without a reference) splits the
      reference range (without a range a message); Shift+click also asks
      for a bare place (wrong format = message); per layer stem, role,
      register, bars, level ("loudest" or dB), attack and sound, the file
      in the tooltip, the layers of the bare place set apart ("bare place
      …"), the split layers (split) like the others, below them the hints;
      progress in percent and seconds with Cancel in the card, over
      60 s a message, without the model the message says how to get it
- [ ] Reference, Part ▾ "Cross-check" (locked without a reference) takes
      range and grid (without a range or BPM a message) and asks only for
      the own render (suggestion: the last one); Shift+click also asks for
      a bare place; per layer verdict, level of both sides and onset
      agreement, files in the tooltip, below them the hints;
      progress and Cancel in the card like Layers
- [ ] Reference, "File…" next to Voice and Drums asks for a rendered file
      (suggestion: the file of File… or the last export or clip render,
      else the exports folder of the project); then the button reads
      "File: <name>" and is lit, Voice and Drums send `file` instead of the
      track and their result says "<name> vs reference"; Match and Tune keep
      the track; File… emptied gives the track back ("File…", not lit)
- [ ] Reference, Part ▾ "Classes" (locked without a reference) without a
      selected section = message "click a section first"; the start in the
      reference is the range start (without a range 0); Shift+click asks
      for the classes to leave out; the status line counts up the progress,
      afterwards in the panel hints, per track its classes, per class the
      level of both sides (same signal as a group in the tooltip); model
      missing = error toast
- [ ] Reference, Part ▾ "Split" (always active) asks for the file
      (suggestion: the source) and the examples ("name=path; name=path"),
      wrong format = message, otherwise per part name, level and file in
      the panel; loading indicator "splitting with the example sounds …"
- [ ] Reference: "Drums" like "Voice" (locked without a reference, message
      without a selected track); the entry shows track, pattern length and
      the first bars of kick/snare of the reference in monospace and the
      deviations
- [ ] Track head: double click on the track name makes it editable (on a
      lane the name of the group); Enter saves, Esc aborts; the lanes are
      then called "<name>.<n>"; a duplicate name shows an error toast. Also
      applies to a track that is not yet selected: the head click only
      switches the marking (does not redraw) — 10 of 10 double clicks open
      the field (`tools/ui_replay/fehler_check.sh`)
- [ ] Routing (Simple and Complex): double click on a module name makes it
      editable (frame, empty shows the plugin name as a placeholder);
      Enter/leaving saves, Esc aborts; the name then stands in chain, bus
      row, matrix header and the routes of the track, the tooltip names id
      and plugin; a duplicate name shows an error toast. The single click
      (card open/closed) waits 260 ms, the double click cancels it — the
      field opens every time, the card stays as it was
- [ ] Reference: "Voice" (locked without a reference) without a selected
      track says by message that a track head has to be clicked first;
      audio and MIDI tracks both count (if both are selected, the last
      clicked); the reference side is source + range + grid (`reference:
      {file, start, end, bpm, firstDownbeat}`); the entry shows "track:
      role", the role of the reference and the deviations (the what in
      bold, behind it ref · yours → suggestion, tooltip: matching
      parameters); for a silent track an error message
- [ ] Reference: "Match" and "Tune" (locked without a reference)
      take the selected MIDI track (even if an audio track was clicked
      afterwards); without a selected MIDI track or without an instrument on
      it: error message; the part of the reference is the range (without a
      range or longer than 30 s a message with the length), the notes of
      the selected section play; the status line counts up the
      percent, the UI stays usable (play, clicks). Match: line
      "sound match for …", per hit in bold name · distance, behind it what
      is farthest away, tooltip with the parts, button "Load" loads it into
      the instrument (undo takes it back); a hit farther from the reference
      than "(current sound)" is greyed with "farther than your current
      sound" and offers "Load anyway" instead of "Load"; when the current
      sound is closest, the status line says so and points to Tune. Tune: line "tuned …: distance
      before → after", per knob from → to (or "stays"), tooltip why
      chosen; undo takes the knobs back in one step; the line below names
      "level vs reference before → after dB (range)"; hints (other rhythm,
      mixed reference, quieter) stand in the list; if the result is more
      than 6 dB quieter, nothing is set, the toast says "not applied …" and
      "Apply anyway" sets the values (locked afterwards, undo takes it
      back)
- [ ] Match/Tune progress and levels: while the job runs, the busy bar at
      the top shows one bar for the whole job — "render i/n · matching
      presets of …" (Tune: "render i of up to n · tuning …"; the count
      first, so the phone still shows it) with the time since the start;
      the bar only grows, it never starts again per render, and
      other requests show as "(+k waiting)". Cancel next to it (also at
      phone size) ends Match or Tune without an error colour, a card or a
      changed knob (`sound_cancel_flow`). Every Match hit shows
      "· level X dB" (against the reference in its main range); from
      -18 dB or silent it reads "— very quiet" in the warning colour, with
      a tooltip to listen before loading
- [ ] Reference: "●" (red, next to Load…) starts the capture of the
      system audio, then pulses as "■ Stop" with "capturing" runtime and
      level next to it ("silent" while nothing arrives); if it does not
      start (no PipeWire), an error toast comes and the button stays "●";
      if it breaks off (PipeWire restart), "reconnecting
      to the audio system …" stands next to it until it runs again, the
      stop toast names the restarts; after the stop the song list is there
      (number, start–end, duration, level; short noises dimmed with
      "short" and tooltip, counted in the header), "▶" previews, "Use"
      makes the song the reference (name in the choice, row orange, button
      "In use"), "Save all" files all songs (without the short ones), "✕"
      hides the list; earlier captures at the bottom of the reference
      choice ("Captures — find the songs"; not while capturing);
      after a reload of the page the button still shows a running capture
- [ ] Export button opens the export popover (format, sample rate,
      bit depth — locked for OGG —, Channels Stereo/Mono (L+R) — Mono
      also for stems and batch —, range whole length/section, selected
      section prefilled, normalize, tail "Tail s" as a number 0–30, stems);
      the choice stays in localStorage; field "File": empty =
      `exports/<node>[-section]` (placeholder follows the range), otherwise
      relative to the project (subfolders work) or absolute, without an
      extension; stems take it as a folder; the value stays until reload;
      export links the file(s) in the toast; Enter = export, Esc closes;
      the button says what it writes: "Export file", "Export stems" with
      Stems ticked, "Export MIDI file" for MIDI (.mid)
- [ ] Batch export with 20+ nodes: "Pick nodes…" keeps one readable row
      per node (no overlap, the checkbox inside its row), the list scrolls,
      a click on a row ticks that node; "Favorite nodes" / "This +
      favorites" take only the starred ends of the favorite paths, not
      every ancestor the star marks along the path
- [ ] Groups: "+ Group" creates an empty group; drag a track header onto a
      group header row = move in/over, onto "+ Group" = new group with the
      track, onto the "+" row = out (target lifts during the drag, toast
      names the result, errors like "is shared by …" as a toast); double
      click on the name renames, the whole old name is selected; × dissolves, toast with undo; S/M of the
      group are listening aids (tooltip says so); fader double click = 0
      dB; export "groups as one" only if there are groups
- [ ] Clip button "⤓" renders the clip through its track to `exports/`
      (`<track>-<clip>.<format>`, format/rate/bit depth/normalize/tail from
      the export popover, MIDI format there = WAV); Shift+click with the
      master chain into its own file `<track>-<clip>-master.<format>`, toast
      says "with master chain"; toast links the file, names clipped
      samples; frozen track = error message in the toast
- [ ] Export popover "Batch": below its own heading "Batch — many files
      in one run" (line above it), rows Batch nodes (This node / Favorite
      nodes / This + favorites / Pick nodes… — list of all nodes to tick,
      also terminated ones ("· terminated"), the current one prefilled,
      none = error message), Batch
      ranges (Range above / Each section / Song + each section), Batch
      formats (checkboxes WAV/FLAC/AIFF/OGG); button "Batch export" in its
      own row under them (not next to "Export file")
      renders into the folder from "File", empty to
      `exports/batch-<time>/` (the toast names the folder relative to the
      project); the popover stays in view with the list; loading indicator
      "rendering the batch — node i/n, render j/m"; toast with count, time
      and links; no favorites or no format = error message; a partial
      failure names "N of M renders failed"; the batch choice stays in
      localStorage
- [ ] Format "MIDI (.mid)" in the export popover locks sample rate, bit
      depth, channels, normalize, tail and stems; range song/section applies; the
      toast names file and tracks, without MIDI in the range the error
      message

## Interaction

- [ ] Double click vs. click on an element: the click is delayed
      (timer), the double click cancels it — otherwise both fire
- [ ] Buttons in clickable elements stop the element actions
      (stopPropagation on pointerdown/click/dblclick)
- [ ] Inline inputs (rename) finish with Enter/blur, Escape aborts;
      focus works
- [ ] Keyboard shortcuts (space, R, M, L, S, Del, Ctrl+Z …) do not fire in
      fields — also not in names that become editable in place
      (`contentEditable`: track, module, group, node); "Bass Synth R M"
      stays whole, no recording, no marker, no play
- [ ] Keyboard (UX review v0.3, `docs/ux-review-v0-3.md`, `ux_review_flow`):
      a control reached with Tab keeps Space for itself (presses it, no
      play); after a mouse click Space plays. Every clickable element
      that is not a button gets `role="button"`, `tabindex="0"` and
      Enter/Space (song tree nodes, main meter, LUFS readout) and shows the
      focus ring. A list that is rebuilt on every state load (song tree)
      gives the focus back to the same element afterwards — else a key
      pressed right after a load goes nowhere
- [ ] Keyboard between the areas (`keyboard_areas_flow`): F6 / Shift+F6
      reaches a new area (component, floating panel) without extra code —
      it must be a `.larea`; a new element in the timeline that can be
      selected joins the grid of `.clip`/`.section` (one tab stop, arrow
      keys, Enter) instead of its own tab stops; its tooltip names the
      keys. A `pointerdown` with `preventDefault` (drag) takes the focus
      of the click away — the click handler focuses the element itself
      (`kbdFocus`); try the arrow keys after a mouse click, not only after
      F6
- [ ] List of the shortcuts (`shortcuts_flow`): a new or changed key or
      mouse gesture has its line in `SHORTCUTS` (`?` or F1 shows the list),
      with the words the control uses
- [ ] Contrast and targets: white text only on `--accent-strong`, not on
      `--accent` (3.3:1); a new small icon button gets a 24 px hit area
      (like `.lclose::after`) when its box cannot grow; text not below
      11 px in new controls
- [ ] Dock height per tab (`dock_height_flow`, 1366×768, default
      layout): an area is as tall as its open tab needs (`min` in
      `COMPONENTS`, in height only the open tab counts) — Mixer: head,
      fader and dB value of every strip and Main fully visible; MIDI editor:
      two octaves in the roll, header in one line with Done, the hint
      whole, velocity lane visible; on Routing the dock is lower again;
      the timeline keeps its 160 px. A new dock tab with a fixed-size
      control gets a `min` height that shows it whole
- [ ] Compact controls (`compact_controls_flow`, 1366×768): buttons,
      selects and text fields in the dock, the side panels, the song tree
      and every popover or menu (`.floatpop`) are 1.75rem (28 px) high,
      not the ~40 px of Web Awesome. A new panel root gets into the
      `--wa-form-control-height: 1.75rem` rule in `flow.html`; a new
      popover opens through `floatPop` and has it already
- [ ] Text that acts on a click (track, section, plugin name, tempo tag,
      parameter value, range chip, colour swatch) is 24 px high through its
      line height, a button in a timeline header row does not make the row
      taller than its lane (`click_targets_flow`)
- [ ] What the page scrolls into view in the timeline (arrow keys, guide,
      agent marks) stops below the sticky ruler and section row and right
      of the track headers (`scroll-margin` on the rows, `kbdReveal`;
      `click_targets_flow`)
- [ ] Section buttons (colour, ⧉, delete, ★) show on the selected section and
      while one of them has the keyboard focus — not on hover: they came up
      under the pointer and took the click. A control that appears on hover
      never lies where a click on its element is meant
- [ ] Readability (`readability_flow`, 1366×768, default layout): no
      visible text below 11 px — also with a section selected and a clip
      selected; every button of the timeline (head, section buttons, track
      header ● S M A, clip bar) has a 24 × 24 px hit area; a dimmed state
      uses `--muted` text instead of opacity (LUFS readout when idle). The
      only text below 11 px is bound to a fixed grid outside the default
      layout: piano roll keys and velocity column, third-octave bands,
      marks in the corner of a matrix cell, pre/post in a mixer send
- [ ] Check boxes are drawn by the page (`html input[type=checkbox]`):
      16 px, border `--muted`, checked `--accent` with a dark tick — both
      at least 3:1 on every panel; an inline `width: auto` does not squeeze
      them (`min-width`)
- [ ] Before the first `treeState` (`#app.loading`) neither the start
      panel nor "Open a project to use …" shows
- [ ] A popover that grows with its content (picture, long list) has a
      `max-width`, so it does not stretch over half a wide screen
- [ ] A click on an element does not redraw if a double click is waiting
      on the same element (otherwise the double click hits a detached
      element) — switch the marking in place or delay the click
- [ ] Drags: ghost/gap feedback while dragging, drop confirmed only on
      release; drag does not start on buttons (pointerdown stopPropagation)
- [ ] Clip drags: drag the body = move, drag the edges = trim — cursor hint
      (grab / ew-resize), 2 px threshold; a drag does not count as a click
      selection
- [ ] Clip drags snap: start (move, left edge) or end (right edge) to the
      grid by zoom — the finest of 1/16 · 1/8 · 1/4 · bar whose step at
      that spot is ≥ 10 px (120 BPM: below 20 px/s bar, from 80 px/s 1/16),
      counted from the section start in the time signature of the section;
      Shift = free (1/100 s); the label in the clip shows place and grid
      while dragging ("Verse 3.2 · 13.333 s · snap 1/8", "· free" with
      Shift), the toast names time and bar (checks "C" grid per zoom)
- [ ] Clip drags catch section borders (`section_snap_flow`), also when a
      section ends between two grid lines: start, trimmed edge, or while
      moving the end of the clip, whichever is closest (label "end at
      Chorus 1.1 · … · snap section"); the ruler playhead too
- [ ] Section edges, markers (double-click in the ruler, drag) and the ruler
      selection snap too (`section_snap_flow`): a label in the ruler shows
      place and grid while dragging ("Verse 4 bars · 8 s · snap 1/8",
      "bar 2.1 · 2 s · snap 1/8", "· free" with Shift, in the ruler with
      Ctrl) and is gone after the release; a section edge counts in the
      section that ends there; back on the old place nothing is sent; a
      selection shorter than one grid step says so
- [ ] A file dropped on the timeline snaps the same way (`section_snap_flow`):
      while dragging, a line and a label show the spot ("new track · Verse
      2.1 · 2 s · snap 1/8", "· free" with Shift), the clip starts there
- [ ] Ctrl/Alt + drag the body = copy at the spot (`duplicateClip`
      start, snapped): the clip stays, a pale copy (dashed) shows the
      place, label "copy to …"; afterwards the copy is selected
- [ ] Drag a clip up or down onto another track (`clip_to_track_flow`): the
      row of the target lights up, the clip is drawn in it, the label names
      the track ("Pluck · Verse 1.1 · … · same time" straight up or down);
      with Ctrl/Alt a copy. A track of the other type does not light up, label
      and status line say why and nothing moves; onto a clip there: error with
      its name, the clip goes back; an open piano roll or Audio editor follows
- [ ] Linked copies (`clip_alias_flow`): 🔗 in the clip bar and Ctrl+Shift+D
      make a linked copy, 🔗 before the name of every linked clip, a dashed
      outline on the clips linked with the selected or open one; on a linked
      clip the bar has only ⧉ (its copy is linked, the tooltip says so); ±
      popover: "Copy is linked" next to Copy at, Unlink only on a linked
      clip; Clip settings say how many clips a change reaches
- [ ] Trim zone (8 px inside at each edge) over the whole clip height: a
      warp handle at the edge (marker at 0 s or at the clip end) and the
      clip bar (sits 9 px before the right edge or before the right edge of
      the timeline) do not block it
- [ ] Fully covered clip (copy at the same place, longer clip above it, or
      several clips above it together — e.g. under two neighbors): the top
      clip over its start shows "+N" before the name (tooltip names the
      covered ones); a click selects one (the next click the next), the
      selected one lies on top — dragging, trimming, buttons work (also
      over the crossfade mark ⋈ of the two); Esc or a click outside puts it
      back. "+N" takes clicks on 24 x 24 px (the chip drawn in it is
      smaller). The mark stays at ⟲/ƒx/⚠ before the name, the button bar does
      not cover it (too narrow → bar beside); a copy (⧉) of the selected
      covered clip can be dragged
- [ ] Clip buttons (copy, split, ±, remove …) in one bar — never on top of
      each other; visible only on the selected clip, not on hover
      (decision 2026-10-31-clip-leiste-nur-gewaehlt; dark background,
      readable on every clip color), does not start a drag; buttons 24 × 24
      px; the bar sits at the visible part of the clip (sticks to the right
      edge of the timeline if the clip end is outside, never over the first
      30 px of the clip — the start stays grabbable); a click selects the
      clip (≈ 0.26 s delayed like on sections), the bar stays when the
      mouse is moved away (checks "K"); a double click on a clip that is
      not selected always hits the clip — audio editor or piano roll, never
      a button of the bar, also on a short clip at high zoom
- [ ] Delete clip (button or Del on the selected clip) happens at once;
      the toast offers "Undo" (`undoDelete` with the token) — afterwards
      the clip stands at the same place and the deleteClip action is gone
- [ ] Double click on a MIDI clip opens it in the piano roll (clip
      outlined in violet, "Editing "<clip>" on <track>" with "saves
      automatically" in its tooltip, Done/Esc ends);
      drag notes = move, click = remove, empty area = new note; saving
      debounced via `setMidiNotes`, clip-end line in the roll; a node
      change or a deleted clip ends the editing — not the auto node that
      the saving itself creates
- [ ] Destructive tree buttons (Reset, Terminate, Delete) confirm on the
      button (first click arms, second executes) — no dialog
- [ ] Section color via swatches (popover closes on a click outside),
      own hue via the rainbow swatch
- [ ] "Compact…" in the tree: dry run first, the confirmation lists per
      node what goes (nodes, clips with their track, sections, tracks — all
      by name); without favorites or
      without work only a message, no dialog; after the run a refresh (the
      current node may jump to an ancestor)
- [ ] Guards from the engine lead back: on `!ok` render the state again
      (the spring-back), show the message

## State

- [ ] A change from outside (agent, OSC, script via the API) appears
      without a click (position poll sees the new version, ~0.5 s): fader,
      M/S, clips, tree; no refresh button any more. Not in the middle of an
      operation: with the mouse button held, focus in a field, an open
      popover or an own command running only afterwards (decision
      2026-10-31-aenderungen-von-aussen-live). Exception: focus in the chat
      field of the Agent tab or the palette search — the timeline shows the
      agent's changes at once, focus, text and caret stay in the field
- [ ] Also without an open song: if an agent creates a song (`treeSeed`)
      or opens one (`treeOpen`), the empty UI shows it without reloading
      (poll keeps running in the start panel, ~2 Hz; `fehler_check.sh`, L)
- [ ] Redrawing the timeline (click on A, M, S, Arm, group open/closed,
      change from outside) leaves the view in place: same scroll position
      vertically and horizontally (`renderLinear` keeps it; before, it
      jumped to the start on "A" on "Bass")
- [ ] Rebuilt while running: after replacing the binary of a running
      unidaw the red bar "unidaw was rebuilt — restart it to use the new
      build" appears at the top within ~1 s (also without an open song),
      after the restart it is gone (`binaryReplaced` in `GET /progress`;
      test `binary_replaced_flow`)
- [ ] unidaw quits or crashes: within ~2 s the red bar at the top says
      "unidaw does not answer" and to start it again; a click (Play,
      + Audio) says it in the status line instead of waiting for ever.
      Started again, the bar offers Reload, and after it the page works;
      desktop and phone size (`unidaw_gone_flow`)
- [ ] Overload (the engine mutes the output): the red bar at the bottom says
      so and names Freeze and a larger buffer, "Audio settings" opens the
      settings at Buffer, × hides it until the next play; it is a row of
      its own above the status line and covers no control, also at phone
      size; the guide box sits above it, or over it when it would hide the
      lit control otherwise (`overload_flow`; all guides with the bar:
      `UNIDAW_GUIDES_OVERLOAD=1` with `guides_all_flow`)
- [ ] The song cannot be saved (folder without write access, disk full): the
      red bar at the bottom says why and what helps, from opening on; × hides
      it for this song; it goes by itself once the song is saved; ✕ at such a
      song in the folder dialog asks before the changes are lost; covers no
      control, also at phone size (`song_no_write_flow`)
- [ ] Set visibilities only in `applyNodeUi()` (one place) — no double
      setting in render* functions
- [ ] The selection survives the refresh (section,
      record targets of both types and clip as page state); zoom,
      sidebar width/visibility and recently opened projects in
      localStorage (every access in try/catch)
- [ ] Empty states show the next step: no song (hero with
      "Open project folder…" and recently opened projects), no clips
      (drop hint in the timeline), no tracks in the rack (hint)
- [ ] Folder dialog: every folder is browsed on a click — also a song
      (`listDir` projects, note icon and "song" tag), so its subfolders
      show and "+ New folder" creates one inside it; a double click opens
      the song (other folders: creates a song there); the main button says
      "Open this song" or "Start a song here"; recently opened projects at
      the top in the start folder (a click opens them; a double click on
      one, on the start panel or on a test project opens it once, without
      an error in the status line)
- [ ] Folder dialog, start folder: test projects (`listTestProjects`)
      below the recent ones, folded into one row "Test projects (n)", the
      own folders right after it in view without scrolling; unfolded: the
      tag "test project" and the description as tooltip; one click builds a fresh copy and opens it,
      the status line shows title and description, the automation lanes
      named in the project are open; an error (`!ok`) is shown in the
      status line and the UI refreshes
- [ ] Folder dialog, path field on top: a path plus Enter goes there
      (absolute, from `~`, from the folder shown); a wrong one gives an
      error in the status line and stays in the field
- [ ] Folder dialog with songs open: "Open projects" on top
      (`listProjects`), the active one with the tag "active" (a click
      browses its folder), the others "open" — a click switches (`switchProject`,
      the timeline shows that song, playback of the other one stops), the
      x next to a parked one closes it and the list updates; opening a
      song or a test project keeps the running one open (status line
      says so), a song that is open already is switched to instead of
      opened twice
- [ ] The refresh on a missing tree cleans up (body classes, reset
      panes)
- [ ] Guides (book button in the header, `listGuides`): the list is
      grouped under headings (field `group`: Edit and mix, Analyze, Agent,
      Controllers and sync, Layout and views), the filter field on top
      hides what does not match (every word in title, description or
      group; an empty group loses its heading; no hit = "No guide matches");
      no "· test project" on the entries; one click starts
      a guide, one with a test project builds a fresh copy first; the box
      at the bottom right shows step x of n, text and "Expect: …"; the
      target pulses (`guideHi`) and keeps the outline after re-renders;
      the rest of the page is greyed out (`#guideShade`), the hole follows
      the target on scroll and dock resize, clicks still reach the target,
      the guide box and open popups stay bright;
      an invisible target lights up the button that opens its panel
      (`open` of the step, e.g. the A button of a closed lane) with the
      text that names it, and moves on to the target as soon as the panel
      opens; a guide step whose target sits in a lane, popover or dock
      tab has such an `open` entry; without one the box shows the general
      hint and no shade; "Skip" on
      steps that move on by themselves, "Next"/"Finish" on look-only steps,
      a click in the guide box leaves an open popover open,
      every click a step asks for lights up: selecting a track
      (`.ltrow[data-name] .ltname`) or setting a menu is a look-only step
      of its own, not just text in the step of the button after it,
      "Close" when finished, "Stop guide" ends it; a guide an agent starts
      appears without a click (position poll)
- [ ] A guide step with `device` (Push 2) shows the controller from above
      in the guide box: the controls of the step pulse in the accent
      colour, their names stand below ("On Push 2: …"), hovering a control
      names it; the next step without `device` hides the picture and the
      box is narrow again; the box with the picture still fits the window
      (Next/Stop guide visible)
- [ ] A guide runs and a dialog is open (project folder, guides, about):
      the guide box lies on top of the dialog, its text, Next/Skip and
      Stop guide take clicks; on the phone the dialog moves up and makes
      room, so its footer buttons are not covered; after closing the box
      is back at the bottom right of the page
- [ ] A guide target that is no valid CSS selector (sent by an agent)
      shows the "not visible" hint, the page keeps working; new controls an
      agent may point at carry an id or a `data-name` (routing: chain rows
      `.chain[data-name]`, bus rows `.chain[data-bus][data-name]`, "+ send"
      `.sendsel`, "+ Add plugin…" `#addPluginSel`)
- [ ] A guide step on a place (`guidePlaces`, JSON block in `flow.html`)
      whose panel is behind another tab lights up that tab first, then the
      steps inside (e.g. Complex), then the target; a panel the view does
      not show (closed with ×) or folded away: the box says so and "Show
      <panel>" brings it in, the highlight moves on to the target; a new
      panel or control worth showing has an entry in the place list
      (routing modes `.rmodes button[data-mode]`, mixer strips
      `.mxstrip[data-name]`)
- [ ] A place whose control is missing until something else exists says what
      is missing and lights the control that adds it (place `send` without a
      free bus: "+ Add plugin…", `send_no_bus_flow`)
- [ ] A place names one click, not a whole panel: the + of a track's chain
      (`.chain[data-name] .chainadd`), a matrix cell
      (`.rcell[data-from-name][data-to-name]`); a step with `choose` on a
      list shows the entry on top of the list, marked ("Guide: pick this"),
      readable on the accent colour

## Tests

- [ ] `tests/run_tests.py` `ui_html` markers up to date (removed elements
      out, new ones in)
- [ ] New feature with tests; changed behavior: test changed too
- [ ] The commit and the push hook are green (they run the tests, `AGENTS.md`, Tests)
- [ ] Operation via browser (headless): `tools/ui_replay/fehler_check.sh
      <port>` — rename, shortcuts in fields, selected track for
      reference/recipe, trim at warp edges, covered clips (own
      instance, song in tmpfs)

## Sample search by sound (sampler card)

- [ ] Switch Name/Sound above the search field (sampler module open); the
      choice stays across reloads (localStorage), the
      placeholder says what to enter
- [ ] Sound mode shows the state of the analysis ("N of M samples analyzed"
      with Analyze, while running progress + remaining time with Stop) —
      without analysis the hint in the hit row leads to the Analyze button
- [ ] Every hit and every assigned sample has ≈ (search similar); the
      hit row names "≈ <name>", category and similarity, the tooltip the
      features (punch, attack, pitch, vibrato, bpm, loop)
- [ ] Under the hits it says what was filtered/sorted ("only snare
      (from the text) · sorted by punch desc")

## Device views (card of a module → My view / Built-in / Edit)

- [ ] Without an own view the card opens with the built-in one, All
      parameters, Edit and Build a view beside it; with an own one My view
      is in front and Built-in still shows the original
- [ ] A built-in view: the important controls on top, no name or value cut
      off at phone size, presets, modulation and samples below it
- [ ] Edit on the built-in view starts the own one from it; Done over an
      existing own view offers Undo in the status line
- [ ] Editor: a new control lands on a free place, selected, with its
      fields below the grid; the outline shows where a drag lands, red where
      there is no room, and the status line says so; arrows, Shift+arrows
      and Delete do the same without a mouse
- [ ] Done and Cancel stay in sight below a high view and cover no field
- [ ] Nothing is saved before Done; Cancel drops the draft; Delete view has
      Undo in the status line
- [ ] Knob, slider, envelope handles and switch work with mouse, touch and
      keys, show the value in its unit, and turn back after Undo; an
      automated parameter shows its name in the warning colour
- [ ] Several arrow keys with a pause between them: each one changes the
      value, knob, slider and envelope handle keep the focus when the card
      is drawn again (`data-keep`)
- [ ] Docked card, floating card, track window and phone: the grid stays
      inside the card (many columns scroll), no text below 11 px
- [ ] A parameter the plugin no longer has shows as "missing", the rest works
- [ ] A control that does nothing now (4OSC filter knobs with Filter Type none)
      is faint, its name and value stay readable; tooltip and, when it is
      turned, the status line say what it needs; gone with the setting

## Sample of a granular synth (Scree card → Sample)

- [ ] The name of the sample stands there with ▶ and ×, without one the hint
      where to drop a file; a missing file is named as missing
- [ ] File…, a dropped file and Selected clip load it; Source then says Sample
- [ ] Selected clip without a selected audio clip says what to do

## Cables (card of a modular synth: Trellis, Tracery, Filigree, Clatter, Marquetry, Scree, Sinew, Pergola → Cables)

- [ ] Every cable has a row with its level and ×; + Cable stands below them
      and is reachable on the phone
- [ ] The add rows of Cables and Modulation keep what was picked and the focus
      when the card draws again: a number typed at that moment arrives whole
- [ ] The value field of a cable or route keeps the focus and a half-typed
      value when the card redraws (right after + Cable, a change by an agent);
      Enter sets it, Escape brings the old value back
- [ ] With the last cable to Amp (Clatter: Out) pulled the lists still offer a way back
- [ ] Pergola: Cables and Swap stand above the knobs; only modules on a way to
      Amp show knobs and heading, the line "Not in use" names the others, no
      gap where they were
- [ ] Swap offers only oscillators for an oscillator and filters for a filter;
      after it the card shows the knobs of the new module with their values

## Mod matrix (card of a 4OSC or modular synth → Modulation)

- [ ] Modulation shows only in the card of a 4OSC or modular synth; every route has a row
      "source → target" with its amount (in the unit of the target where
      it has one, "+24 st") and × to remove it
- [ ] The add row (source, target, amount, + Route) fits the card also at
      phone size; Enter in the amount field adds like the button
- [ ] The amount field suggests a value that fits the picked target ("24 st"
      on Tune, "0.3" on a cutoff) and changes with the target; + Route with
      the field empty adds that value
- [ ] A wrong amount or target names the error in the status line and the
      card shows the old routes again (no half state)
- [ ] A route or cable added, changed or removed is said in the status line
      ("route Env 1 → Ladder Cutoff: +0.3"); an earlier error is gone

## Spectrum 3D (clip popover, source menu or Reference panel → panel)

- [ ] Every audio clip popover has the row "Spectrum" with "3D spectrum"
      (`#clipSpec3d`); MIDI clips do not; one click closes the popover and
      opens the component Spectrum 3D as a tab of the dock (also after it
      was closed, it comes back)
- [ ] The source menu (`#spec3dSrc`) lists the clip last opened, every
      track (no lanes) and Reference; a track loads with a "reading …"
      line (a MIDI track through its instrument), a track without clips or
      Reference without a reference says why in the status line
- [ ] 3D in the Reference panel (`#refSpec3dBtn`) is off without a
      reference and without a project; it shows source and range of the
      panel, the time labels in reference seconds
- [ ] The head line names the source, length, frequency range and peak;
      the source menu, Reset view and Reload stay visible next to it at
      every width
- [ ] The surface fills the view also in the low dock at 1366 × 768 and on
      the phone; the labels (0 s, end, 100 Hz, 1 kHz, 10 kHz) move with it
- [ ] Drag turns, wheel or two fingers zoom, double click resets; without
      WebGL the panel says so instead of staying black

## Harmony view (View menu or Reference panel → panel)

- [ ] "+ Harmony" in the View menu and "Harmony" in the Reference panel
      (`#refHarmBtn`, off without a reference) open the component Harmony;
      the Reference button sets the source to Reference and analyses at once
- [ ] Source menu, Analyze and the head line (key · BPM · sections ·
      source) stay visible at every width; before the first Analyze the
      box says what the panel shows instead of staying black
- [ ] Sections, chord names and the 12 rows fill the box also in a low
      dock at 1366 × 768 and on the phone; names that do not fit are cut,
      never drawn over the next block
- [ ] Notes of the key are marked in the label column (tonic white); the
      tooltip names time, chord and section
- [ ] A click into the view of the song sets the play cursor in the
      timeline (and jumps there while playing); with the source Reference
      a click does nothing (the reference has no place in the song)
- [ ] Opening another project clears the view
- [ ] With the source Song the head line shows the tempo and time
      signature of the project (one steady tempo), and the section blocks
      start on bar lines of the timeline

## Audio editor (double click on an audio clip → panel)

- [ ] A double click on an audio clip in the timeline opens the component
      "Audio editor" as a tab next to the MIDI editor (or in the largest area) and
      sends no op; the clip in the timeline gets the editing outline; the
      View menu has "+ Audio editor"
- [ ] The clip fills the width of the editor with a margin on both sides,
      bar numbers on top, beat lines behind it; the head line (track ·
      clip · start + length · gain · fades) and the buttons Reverse,
      Normalize, Loop, Warp to beats, Chop, Pitch stay visible at 1366 × 768 and on
      the phone (the head line is cut first)
- [ ] The fade squares at the top corners, the gain line and the edges
      show their cursor (ew-resize / ns-resize) and a label with the value
      while dragging; on release exactly one op goes out (setClip fadeIn /
      fadeOut / gainDb, trimClip) and the waveform shows the result (fade
      shaded, smaller or larger with the gain); a double click on a square
      or the line resets it (no fade, 0 dB)
- [ ] Reverse and Loop light up while on; Warp to beats reads "Clear warp"
      while the clip has markers; a refused op (reverse on a looping clip)
      names the reason in the status line and the clip stays
- [ ] Warp ticks and the loop bar work like in the timeline (drag, double
      click deletes a tick)
- [ ] A deleted or renamed clip leaves the editor with the hint to double
      click an audio clip; buttons off
- [ ] A drag across the waveform (not on a handle) marks a range in the
      accent colour with a label (length, bars); Chop is off without a
      range; a click clears the range and a double click still sets a warp
      marker; Chop sends exactly one addClip and the new clip shows at the
      playhead, as loud as the marked part (gain of the clip); a transpose or
      live plugins it does not take over stand in the status line; a refused chop (overlap, loop, reverse) names the reason and
      the way out in the status line and keeps the range
- [ ] Pitch lights up while on and shows the second row (scale, Snap,
      Flatten, Reset, info) — one line at 1366 × 768 and on the phone
      (the info is cut first), the waveform keeps its room; "analysing …" until the
      bars come, a clip without notes says so in the info
- [ ] Note bars sit over the waveform at their pitch with note and cents,
      readable on the clip colour; the selected bar has an outline, an
      edited one is darker; the dim curve (measured) and the accent curve
      (corrected) never cover the labels
- [ ] A click on a bar selects it (no op); a vertical drag shows "+n st"
      and on release sends exactly one correctPitch; Snap / Flatten /
      Reset act on the selected note, without a selection on all notes —
      the status line says which; a refused op (processed clip) names the
      reason
- [ ] Repair lights up while on (Pitch goes off) and shows the clip as a
      spectrogram with the second row (sensitivity, Remove clicks, Repair
      mark, Take back, info) — one line at 1366 × 768 and on the phone; the
      whole height of the spectrogram is visible, also its bottom edge
- [ ] Ticks and boxes stand out on dark and bright places of the
      spectrogram (red = found, green = repaired, white dashed = mark);
      fades, gain line, warp ticks and loop bar are hidden meanwhile
- [ ] A drag marks a box without an op and names length and frequencies; a
      click on a green box selects it; each button and tick sends exactly
      one repairClip with Undo in the status line; Repair mark is off
      without a mark, Take back without a repair; a refused op (pitch
      corrected or processed clip) names the way out

## Global search (Search in the top bar or Ctrl+K → palette)

- [ ] Search (`#searchBtn`, magnifier; from 1500 px with "Search Ctrl K")
      is in the top bar in every view and also without a project; at
      1366 × 768 nothing is folded and the bar keeps free room to drop a
      tab on (floating panel); on the phone it is the entry "Search" in ⋯
- [ ] Ctrl/Cmd+K opens the palette from anywhere, also while typing in a
      field; the cursor is in the search field at once; Ctrl+K again or
      Esc closes it; pressed again right away it opens again
- [ ] Without words the palette lists the commands (and "Show <component>"
      for every component); with words the hits come in groups with a
      grey line each (where, what kind); the footer says how many and how
      to run them, or "Nothing found" with a hint
- [ ] ↑ ↓ move the highlight (it scrolls along), Enter and a click run the
      hit; the status line says what happened (selected, added, loaded,
      inserted, done) or the error of the op
- [ ] Every section and device of the settings has a command of its own
      ("mackie", "osc", "mtc", "midi clock" …), before the op of the same
      name; Enter opens the settings there: its heading is in view below the
      head of the dialog, the focus in its first field
- [ ] Scope chips narrow the search; the active chip is filled; closed and
      opened again the search is back on All; without a hit the footer names
      the chip ("Nothing found in Commands") and the way to All
- [ ] Samples: ▶ and Shift+Enter only listen (the palette stays open);
      Enter inserts at the cursor
- [ ] Plugins: ▶ and Shift+Enter only listen (the palette stays open, the
      song is unchanged) — an instrument plays a few notes, an effect the
      selected track from the playhead, else the example; the status line
      says what is rendering, then what was played (and the note when the
      track was silent); after ▶ the cursor is back in the search field;
      Enter adds the plugin
- [ ] Projects: a hit names the folder, the last change and "open" /
      "open now"; its buttons Open and Use as reference stay inside the
      row (also on the phone); Enter and Open open it (an open one is
      switched to, the open song itself says so), Shift+Enter and Use as
      reference render its mix, the status line says so and the Reference
      panel shows it; on the open song Use as reference refuses with a
      red line; while the folders are still walked the footer says
      "still looking for projects …" and the hits come a second later
- [ ] An op asks for its parameters in the same field (placeholder names
      the op); Esc goes back to the hits with the old words, not out of
      the palette
- [ ] Every change made through the palette is one undo step like the
      same action elsewhere
- [ ] Instrument list of a MIDI track: "Search instruments…" is a field with
      the focus as soon as the list opens (on a touch screen after a tap);
      typing shows the hits in the list and starts no shortcut (L, R, F …),
      also with the focus on a row or the title; Enter takes the outlined
      first hit, ↓ ↑ walk the rows, Esc closes; the field stays in place
      while the hits get fewer
- [ ] Search in components: the magnifier in the Song tree head and next to
      the field of the instrument list of a MIDI track, "⌕ Search
      plugins…" in every plugin list and "⌕ Search effects…" of a clip
      open the palette with the head "Search · <component>" and only the
      chip of their kind on; Enter does what the component does (continue
      at the node, the instrument for this track, the plugin into this
      chain) and the list goes back to its placeholder; the chip All turns
      it into the global search (head "Search")
- [ ] Presets of a module, the sampler library and the recipe catalogue
      show the hits of the global search for their words; the magnifier
      next to their field opens the palette with the same words, the head
      "Search · <component>" and only the chip of their kind on (not All)
- [ ] Ask the agent: with words there is always a hit "Ask the agent" in
      the group Agent (accent colour, the words in quotes) — the first and
      highlighted one when nothing else is found, else the last one;
      Ctrl+Enter asks at once. While the footer says "searching …" the hit
      is not there and Enter never asks: it waits (the footer says so) and
      runs the first hit; with no hit nothing is sent until another Enter.
      Enter starts the agent CLI if it does not run
      (none installed: the install hint in red in the palette) and swaps the
      hits for the answer: own message right with the grey line where it
      was asked, tool lines with ✓/✗, the answer, "N changes: …"; the
      changed places light up behind the palette; "Undo this step" only
      after a step with changes (then "Undone"), "Open in chat" closes the
      palette and shows the Agent tab with the same step; the footer says
      working / done; Enter asks more, Esc goes back to the hits (the agent
      keeps working), a second Esc closes; an error as a red line, not
      silent; a request while the agent works waits and is answered after; on the phone the buttons stay inside the palette

## Comments on the UI (Comment in the top bar or search → comment mode)

- [ ] Comment (`#commentBtn`, speech bubble) is in the top bar with an open
      project (not without one); on the phone it is the entry "Comment on
      the UI" in ⋯; while the mode is on it is lit
- [ ] In comment mode a click on any panel (timeline, song tree, Routing,
      Mixer, Notes, side panel, floating panel) asks for a comment at the
      spot and does nothing else — no clip selected, no drag, no playhead
      moved; the top bar, area heads, handles and the list still work
- [ ] The box names the panel ("Comment on Timeline"), the cursor is in
      the field, Enter saves, Shift+Enter is a new line, Esc / Cancel
      drops it; an empty text says so in red
- [ ] Every commented panel has a dashed frame, every comment a numbered
      mark on its spot — also after the layout changes, the window is
      resized or the page is reloaded; the list is inside the window on
      the phone
- [ ] The list: number, panel ("· hidden" when the view does not show it),
      text, Edit and Delete each at least 24 px high; a click on an entry
      or a mark shows the panel and flashes its frame; Delete offers Undo
      in the status line
- [ ] Esc closes the box first, then the edit, then the mode; leaving the
      mode hides marks and list, the panels work again
- [ ] "Send to agent" sits in the head of the list (also on the phone,
      inside the window); it starts the agent if it does not run, opens
      the Agent tab and says in the status line where the todos go; with
      nothing to send or no agent CLI it says so in red instead of doing
      nothing
- [ ] The chat shows a line "Todo written: <file>" after each writeUiTodo
      (hover: the full path); when the step ends every sent comment shows
      "sent · todo: <files>" (or "no todo yet")
- [ ] The chat shows "Todo updated: <file>" after updateUiTodo and
      "Todo deleted: <file>" after deleteUiTodo; when the step ends the
      comment list no longer names a deleted file
- [ ] Settings → Agent: "Todo folder" with a label, empty = default, the
      status "Writes to" names the real folder; a bad value puts the field
      back and says why

## Reference songs (Reference panel → list, ▶, Rename…, Remove)

- [ ] The list in the Reference panel shows the project's references by
      name (a gone file says "file missing"); after a reload and in a
      second browser the same list
- [ ] ▶ next to the list plays the chosen source (mix or stem) in its
      range and turns into ■; a format the browser cannot play says so in
      red
- [ ] Rename… and Remove are off without a reference; Remove offers Undo
      in the status line, Undo brings the reference back with its tempo
      and parts
- [ ] A reference the agent adds, renames or removes shows in the list
      when its step ends

## Groove of a reference (Reference panel → Groove → card)

- [ ] Groove is off without a reference; the card shows swing, tempo and one
      cell per grid step, the tooltip of a cell says how late or early
- [ ] To lists every MIDI clip and "all … clips" of a track, starts with
      the selected clip or track and follows new, renamed and deleted clips;
      without a MIDI clip it says so and Apply is off
- [ ] Apply names the moved notes in the status line with Undo; the open piano
      roll shows the new places
- [ ] Another grid or kind of hits without enough hits says so and the card
      keeps the groove it shows

## Reference marks (Reference panel → Mark, list of marks)

- [ ] Mark next to the range is off without a project reference and says
      why; with a range it asks for a note and the new mark shows in the
      list (sorted by start)
- [ ] A click on a mark lights it and puts its source and range into the
      panel; a stem mark whose stem is missing separates it first
- [ ] ✎ changes the note, × deletes with Undo in the status line; the row
      keeps its buttons on the phone (long notes are cut with …)
- [ ] Agent opens the Agent tab with "Subject: reference mark …" above the
      input; × there drops it, sending takes it along once
- [ ] Remove of the reference and its Undo bring the marks back

## Song marks (row "Marks" under the sections → band, card, Agent tab)

- [ ] The row "Marks" shows under the sections with + Mark; every mark is a
      band over its time range with its id, tracks and note (red for
      "Redo here"); a mark shorter than 24 px still has a 24 px band
- [ ] + Mark without a ruler selection and without a selected section says
      how to select a range instead of failing silently
- [ ] + Mark opens the card of the new mark with the focus in the note;
      Save, Delete (Undo in the status line) and Give to agent are reachable
      at phone size inside the window
- [ ] Give to agent opens the Agent tab with "Subject: song mark …" above
      the input; × drops it; after Send it is gone and the message shows the
      mark under it
- [ ] A band the agent changed lights up like other changes of the agent

## New section (+ Section in the Sections label, search "new section")

- [ ] + Section and + Sub are whole and clickable in the label of the
      Sections row, also at phone size (there without the word "Sections")
- [ ] + Section adds after the selected section, without a selection at the
      end; the new section is scrolled into view, the status line names it
      and offers Undo
- [ ] The search finds the command for "new section" and "add section"
      before the op that asks for JSON

## Subsections (+ Sub in the Sections label → row "Subsections", band, card)

- [ ] + Sub is in the label of the Sections row; the row "Subsections"
      under it shows only when the song has subsections (a song without
      them keeps its layout); one strip per level (up to 3), each band
      24 px high in the colour of its section, inside its section and its
      parent; a short subsection still has a 24 px band
- [ ] + Sub without a ruler selection says how to select a range instead of
      failing silently; a refused range (overlap, 4th level) shows the
      error of the daemon in red and changes nothing
- [ ] A click selects the band and sets the loop range (the band shows the
      loop line), a second click clears it; a double-click opens the card
      with the name selected — Enter renames, Delete with Undo in the
      status line; the card fits at phone size
- [ ] A subsection the agent changed or named as a range lights up like
      other changes of the agent

## Song goal (View menu → + Song goal)

- [ ] Summary, points and the field for a new point are visible without a
      project change; the summary saves when the field is left, a bad
      value puts it back and says why in red
- [ ] Every point shows its id, its text, how it is measured (or "judged
      by the agent") and Edit…, Measure…, Delete; Delete offers Undo in the
      status line
- [ ] Measure… opens the form under its point with the current measure;
      Cancel closes it without an op, No measure removes the measure
- [ ] Nobody has to know a metric by heart: every metric is chosen from a list
      with a plain name, its unit and a tolerance to start with; + Metric adds
      a row, × takes it out (the last one stays)
- [ ] Against "nothing" shows a target field per metric and a compare op turns
      into the one that measures the song alone; without a target Save says
      what is missing and puts the focus there
- [ ] A goal the agent changes shows in the panel when its step ends; after
      a reload and in a second browser the same goal
- [ ] Assess is in the head of the panel, off without points; from the
      click until the agent's step ends a spinner with what it does
      ("Assessing…", "Agent works on the step…") stands in for Assess and
      every Do it, also after a redraw of the next steps; without an agent CLI the status
      line names the install, a busy agent says "wait until it is done"
- [ ] A button that hands work to the agent follows the step itself (not
      only through the Agent tab, which polls only while shown): the panel
      reloads when the step ends, also with the Agent tab hidden
- [ ] After Assess every point has a status badge (met, close, far,
      unknown in their colours) and a line with the distances, their
      tolerance and the agent's note; Next steps lists Do it per step;
      after a change of the song the line under the head says "the song
      changed since"

## Track window (click on a track head → window of that track)

- [ ] A click on the free part of a track head (audio and MIDI) opens the
      window next to the head without an op and without covering the head;
      a second click closes it, a click on another head switches, Esc and a
      click outside close it; the buttons in the head (● S M A ❄, meter,
      trash) keep their own job
- [ ] A double-click on the track name still renames — the old name is
      selected, typing replaces it; the window follows the new name. The
      same for a module name (chain, layer, matrix)
- [ ] Chain row as in Simple (drag, ×, wet, +, output, sends, + send);
      MIDI: Replace/Pick instrument opens the instrument list over the
      window, Parameters shows the card inside the window (not the Routing
      panel)
- [ ] Output lists Main and every group; Input and Connections show only
      cells the matrix allows or has; the window stays inside the screen at
      1366×768 and on the phone

## Instrument layers (+ Layer behind the instrument of a MIDI track)

- [ ] + Layer shows in the Simple chain row and in the track window as soon
      as the track has an instrument; it opens the instrument list and adds
      the pick next to the first one; not on a frozen track
- [ ] The box has one line per layer: on, name (click = parameters), Keys,
      Vel, ±, dB, Pan, + fx, ↻, × — the fields side by side, at most two rows
      at 1366×768, nothing cut off on the phone
- [ ] A value that does not fit goes back and the status line says what
      fits; a layer that is off is greyed and struck through
- [ ] With several layers the track window has no "Replace…" for the whole
      track (↻ per layer instead); × down to one layer gives the normal
      chain slot back

## Track presets (track window → Save as preset…, + Preset below the tracks)

- [ ] Save as preset… shows in the track window of audio and MIDI tracks; on
      a frozen track it is off and its tooltip says why
- [ ] The button says Replace as soon as the name is taken; the status line
      names what stays in the song (shared reverb, group)
- [ ] The add row shows Audio, MIDI, Group and Preset whole, also in the
      narrow column of the phone, and covers nothing of the drop area
- [ ] The list says how to save the first preset while it is empty; a click
      on a line loads it into the chosen section, the new track is selected
      and the status line has Undo; × needs two clicks

## External MIDI (a track plays a device outside unidaw)

- [ ] The card shows Port, Channel, Protocol and Delay, in the built-in view
      and under All parameters, above them, in sight without
      scrolling at 1366 x 768, one line with the state: "No port yet", "Plays … with MIDI 2.0" or, in the
      warning colour, the port that is not there; pulling the plug and putting
      it back changes the line of the open card by itself, also while a field
      in the card is in use
- [ ] A device plugged in while the card is open shows in the menu Port by
      itself within a few seconds, one that is gone leaves it (the chosen one
      stays)
- [ ] Controller names: one line per name (CC number, name, ×) and an empty
      line to add one with Enter or +; a wrong number or a name used twice
      says why, and what was typed stays
- [ ] The menu of the controller lane lists the names of the device first and
      has "Names…" at its end, which leads to the card; the lane names the
      controller with its number at the top right
- [ ] After an export the status line says that the sound of the device is
      not in the file, the links to the files stay

## Recording with the agent (arm a track → Prepare take; Record → hint)

- [ ] Prepare take (speech bubble) shows next to the arm button only while
      the track is armed and nothing records; it opens the Agent tab, starts
      the agent if needed and sends one message with the track and section
      as context
- [ ] After a stop with two takes or more the status line says "rating the
      takes of …", then shows the hint with Ask the producer — also with the
      Agent tab hidden; the chat shows the same hint as a box with Ask the
      producer and Dismiss, scrolled into view as a whole
- [ ] The new take shows its score next to its name without a reload; a
      hint that could not rate names the reason and Ask the producer is off
- [ ] Dismiss removes only that hint, also after a reload; Ask the producer leads to one step of
      the chat with its box (comp and redo marks, Undo this step)

## Decisions (View menu → + Decisions)

- [ ] List, Edit…, Delete per decision and the field for a new one are visible;
      an empty list says "none yet"; Delete offers Undo in the status line
- [ ] A refused text (the same twice) stays in the field, the status line says
      why in red
- [ ] A decision the agent or a second window changes shows without a click
- [ ] The first chat message after a change says "Sent along: decisions …"

## Hints of unidaw (Song goal panel: Hints, Speak up)

- [ ] A hint of unidaw shows in the status line with Ask the producer and
      in the chat as a box — also with the Agent tab hidden (position
      carries the seq of the last hint); old hints after a reload do not
      come back into the status line; a hint never replaces a status
      line that still offers an action (Undo)
- [ ] A switch in a panel that costs the user something (Speak up: turns
      of the agent CLI) is off by default, says the cost and the limits in
      its tooltip and shows what it used ("1 of 20 turns this session ·
      next in … · last …"); with its parent switch off (Hints) it is greyed
      out
- [ ] A hint that went to the agent says so ("Sent to the producer") and
      has no Ask button; one that waits says why (gap, chat not started,
      agent busy)

## Audio interface that is gone (Settings → Audio)

- [ ] Chosen output or input unplugged (JACK): the field shows its name with
      "(not connected)", a line in the warning colour below says what is wrong
      and what to do — also at phone size
- [ ] One choice of another device, or of the same one once it is back, takes
      the line away and the sound is back
- [ ] An error of the settings puts the fields back to the values in use

## Late replies (loaded machine)

- [ ] What the user sends shows at once and its field is empty, also while
      unidaw is busy; Enter or a click again sends no second one; an error
      keeps the text and offers to send it again (Agent tab, search)
- [ ] A dialog or popover made of several ops opens in one piece: nothing
      fills in above a control that is already on the screen (Settings)
- [ ] A reply that belongs to the page load (saved view) never overwrites
      what the user changed in the meantime

## Find similar (Audio editor, clip popover, track window)

- [ ] The window names what it compares with (marked part, clip, track with
      its range); every hit has ▶ and + with a 24 px hit area
- [ ] It opens with at least four hits visible, also from a button low in the
      window (Audio editor), and stays inside the window at phone size
- [ ] No analyzed samples: a sentence and Analyze instead of an empty list,
      while it runs the sentence says so (Stop brings the first one back),
      the hits come by themselves when the analysis ends; a filter without
      hits and a locked folder say why
- [ ] The window stays open while the playhead is moved and after +
- [ ] Samples | Presets at the top: the active one is highlighted, the switch
      keeps the reference; the filter, the target list and the line below the
      hits belong to the active kind
- [ ] Presets: ▶ plays a hit without a change in the song, + names plugin and
      track in the status line with Undo (one step back to the old
      instrument); plugins that are not installed are named, not listed
- [ ] Presets while the plugin scan still runs: a sentence says so, no plugin
      is called "not installed", the hits come by themselves after the scan

## Long analyses (over 60 s of audio), stem separation, Classes

- [ ] The status line shows percent, what runs, seconds and Cancel (also at
      phone size); the playhead, meters and all other controls go on
- [ ] Cancel ends it and says so, without an error colour; the same button or
      panel starts it again (Pitch and Repair: off and on)
- [ ] Another project or another clip in the Audio editor meanwhile: the job
      ends, no result of the old one appears
