# Decisions about agent-daw

All decisions about agent-daw (dawd, Flow UI, MCP, distribution of the
product) live here in the repo — one file per decision (2026-10-24).

- File name: `YYYY-MM-DD-short-title.md`.
- Content: status (accepted | superseded by …), context, decision,
  consequences, supersedes (if an older decision is replaced).
- Who decides: the maintainer. Agents write the file as soon as he has decided
  and point here from todos, `ARCHITECTURE.md` and code comments.
- Small API decisions about single findings stay in the agent log of the
  todo ("Entscheidung …"); what lands here is what fundamentally
  fixes architecture, behaviour for the user or the product.
- No person names, no references to todos or internal tools: the
  file is part of the public state (the export script checks it).
  Status e.g. "accepted (2026-12-03)" or "accepted (with the approval of the PR)".
  Decisions that only apply internally are left out of it and
  not in the list below.

## Older decisions (until 2026-10-23 outside the repo)

Before this rule the decisions lived in an internal knowledge store; their
text is not in the repo. They stay valid until a decision here supersedes
them:

- `decision.2026-10-09-agent-first-daw-eigenbau-frontend-auf-tracktion-engine-mit-befehls-api-und-event-log`
- `decision.2026-10-11-song-baum-fuer-dawd-seed-pfad-favoriten-teilbaum-terminierung`
- `decision.2026-10-11-dawd-ist-eigenstaendige-daw-flow-tree-als-strukturschicht-linearer-track-view-geplant`
- `decision.2026-10-12-*` (recording/insert conventions) — limiting the
  recording to the section superseded by
  [2026-10-24-sections-als-zeitbereiche](2026-10-24-sections-als-zeitbereiche.md),
  "every insert its own lane" (addClip) superseded by
  [2026-10-29-ueberlappung-fehler](2026-10-29-ueberlappung-fehler.md)
- `decision.2026-10-13-dawd-op-registry-und-node-aktionen-als-fundament-fur-die-vier-aktions-typen`

## Decisions

- [2026-10-24 Decisions in the repo](2026-10-24-decisions-im-repo.md)
- [2026-10-24 Sections as time ranges](2026-10-24-sections-als-zeitbereiche.md)
- [2026-10-24 Sends after the chain are post-fader sends](2026-10-24-post-fader-sends.md)
- [2026-10-24 Changes in the plugin window are a node action](2026-10-24-plugin-fenster-als-aktion.md)
- [2026-10-24 Groups are nodes of the routing matrix](2026-10-24-gruppen-als-matrix-knoten.md)
- [2026-10-24 Units: `real` is the displayed number](2026-10-24-einheiten-real.md)
- [2026-10-24 Track names are the stable address](2026-10-24-spurnamen-als-adresse.md)
- [2026-10-25 Commits only in todos and docs without the test suite](2026-10-25-doku-commits-ohne-suite.md) — superseded by [2026-12-14](2026-12-14-md-changes-without-suite.md)
- [2026-10-25 ML separation tests before the push instead of on every commit](2026-10-25-ml-tests-vor-dem-push.md)
- [2026-10-26 Master volume 0 dB: playback is the file](2026-10-26-master-0db.md)
- [2026-10-25 Suite in parallel on two dawd instances](2026-10-25-suite-parallel.md)
- [2026-10-25 Plugin sandboxing: third-party plugins in their own processes](2026-10-25-plugin-sandboxing.md)
- [2026-10-25 Crossfades on by default, also in existing projects](2026-10-25-crossfade-standard.md)
- [2026-10-26 OSC remote control: fixed addresses, by default only this machine](2026-10-26-osc-fernsteuerung.md)
- [2026-10-29 Overlapping clip is an error, new lane only on request](2026-10-29-ueberlappung-fehler.md)
- [2026-10-29 Flow UI: sidebar for reference and analysis, dock with tabs](2026-10-29-ui-seitenleiste-referenz.md)
- [2026-10-30 Render with a time window gets a fixed pre-roll](2026-10-30-analyse-vorlauf.md)
- [2026-10-30 Flow UI without the Collect/Select/Process mode switch](2026-10-30-modus-umschalter-weg.md)
- [2026-10-31 Clip bar only on the selected clip, click delayed](2026-10-31-clip-leiste-nur-gewaehlt.md)
- [2026-10-31 Warp markers act in real time](2026-10-31-warp-echtzeit.md)
- [2026-10-31 Flow UI shows changes from outside at once](2026-10-31-aenderungen-von-aussen-live.md)
- [2026-11-18 Public state without Git history, without the Diva catalog](2026-11-18-oeffentlicher-stand-ohne-historie.md)
- [2026-11-19 JUCE's MP3 decoder stays in the public release](2026-11-19-mp3-decoder-bleibt.md)
- [2026-11-19 Product name unidaw](2026-11-19-produktname-unidaw.md)
- [2026-12-03 MCP plugin keeps reading the per-session token from the machine](2026-12-03-mcp-token-je-sitzung-bleibt.md)
- [2026-12-03 Public state without internal workflows and references](2026-12-03-oeffentlicher-stand-ohne-internes.md)
- [2026-12-03 The repo language is English: docs, comments and decisions](2026-12-03-repo-language-english.md)
- [2026-12-04 Every feature ships with a test project and a guided test](2026-12-04-testprojekt-und-gefuehrter-test-je-feature.md)
- [2026-12-04 Parallel development runs share the machine: one build and one ML test at a time](2026-12-04-last-paralleler-laeufe.md)
- [2026-12-05 Several open projects: one active project owns transport and devices](2026-12-05-mehrere-projekte-ein-aktives.md)
- [2026-12-05 Automation recording in the Flow UI: one record button](2026-12-05-automationsaufnahme-ein-knopf.md)
- [2026-12-05 Targeted tests on a commit in a branch, the full suite before the branch is pushed](2026-12-05-targeted-tests-on-commit-full-suite-before-push.md)
- [2026-12-05 Push 2 as a controller: pads, encoders and buttons through unidaw's own driver](2026-12-05-push-2-controller.md)
- [2026-12-05 Push 2 display: unidaw draws it through the Linux usbfs, without a USB library](2026-12-05-push-2-display-ueber-usbfs.md)
- [2026-12-05 MPE: expression per note, the clip plays MPE when a note carries it](2026-12-05-mpe-expression-per-note.md)
- [2026-12-05 Live chain per clip: audio effects in the clip, not as modules](2026-12-05-live-kette-je-clip.md)
- [2026-12-05 Video in the timeline: the browser plays the picture, unidaw stores file and offset](2026-12-05-video-im-browser.md)
- [2026-12-05 MIDI-Learn: controller assignments belong to the song](2026-12-05-midi-learn-je-song.md)
- [2026-12-05 Mackie Control through the engine's profile, every change through the op registry](2026-12-05-mackie-control-engine-profile.md)
- [2026-12-06 Mackie Control extenders, and the master fader sets Main](2026-12-06-mackie-extender-and-main-fader.md)
- [2026-12-06 Flow UI: components in a layout tree, views as JSON files](2026-12-06-ui-layout-and-view-model.md)
- [2026-12-06 Agent chat in the Flow UI: unidaw starts the local agent CLI, no API key in unidaw](2026-12-06-agent-chat-local-cli.md)
- [2026-12-06 opencode may appear in the public state](2026-12-06-opencode-in-the-public-state.md)
- [2026-12-07 Agent chat: OpenCode as the second CLI, one process per message](2026-12-07-agent-chat-opencode.md)
- [2026-12-08 Flow UI: a colour scheme per view, from a fixed set](2026-12-08-colour-scheme-per-view.md)
- [2026-12-11 Pitch correction in audio: own pitch tracker, Rubber Band R3 with formants](2026-12-11-pitch-correction-approach.md)
- [2026-12-11 A full suite run needs the browser checks of the Flow UI](2026-12-11-full-suite-needs-the-browser.md)
- [2026-12-11 Producer agent: song goal, references and marks in the project, unidaw measures, the agent speaks up only when switched on](2026-12-11-producer-agent-goal-references-hints.md)
- [2026-12-11 Routing matrix: every source on every target](2026-12-11-routing-matrix-every-source-every-target.md)
- [2026-12-11 Every offline render starts from silence; held notes extend the pre-roll](2026-12-11-analysis-render-from-silence.md)
- [2026-12-14 Changes only to Markdown files run without the test suite](2026-12-14-md-changes-without-suite.md)
- [2026-12-14 Which tests a change affects: derived from the code, a small rule file for the rest](2026-12-14-tests-mapped-to-source-files.md)
- [2026-12-14 The push of a branch runs only the tests its change affects](2026-12-14-push-runs-affected-tests.md)
- [2026-12-18 The level of a MIDI clip is a gain behind the instrument](2026-12-18-midi-clip-level-behind-the-instrument.md)
- [2026-12-18 What a plugin preview plays](2026-12-18-plugin-preview-material.md)
- [2026-12-20 Subsections: named ranges inside a section, up to 3 levels](2026-12-20-subsections-in-sections.md)
- [2026-12-20 The Timeline edits the song structure, the editors edit what sounds in a clip](2026-12-20-timeline-structure-editors-content.md)
- [2026-12-23 Find similar sounds, starting from the song](2026-12-23-find-similar-from-the-song.md)
- [2026-12-24 Red tests run once more, only the second result counts](2026-12-24-red-tests-run-once-more.md)
- [2026-12-23 ARA 2 editors on an audio clip, hosted in the unidaw process](2026-12-23-ara-editors-on-a-clip.md)
- [2026-12-23 Ableton Link: the playback follows the session, the song stays](2026-12-23-ableton-link-playback-follows.md)
- [2026-12-24 The full suite runs only at night; everything else runs the affected tests](2026-12-24-full-suite-only-at-night.md)
- [2026-12-24 A large selection of tests runs in two groups](2026-12-24-large-selection-in-two-groups.md)
- [2026-12-24 A change behind a widely used op selects only the tests about it](2026-12-24-smaller-selection-for-wide-ops.md)
- [2026-12-24 A green selection of tests counts for the next commit or push](2026-12-24-green-selection-counts-for-the-same-state.md)
- [2026-12-24 Agent chat: messages while the agent works join the running step](2026-12-24-agent-chat-messages-while-working.md)
- [2026-12-24 Capture automation gives what recording would have given](2026-12-24-capture-automation-as-latch-afterwards.md)
- [2026-12-25 Drum stems with the Inverse Drum Machine](2026-12-25-drum-stems-inverse-drum-machine.md)
- [2026-12-25 After a merge of main only the tests of the new code run](2026-12-25-tests-after-merging-main.md)
- [2026-12-27 A new built-in plugin runs its own tests and those of the shared lists](2026-12-27-new-plugin-selects-its-own-tests.md)
- [2026-12-27 A commit runs a few tests, the whole selection runs once before the pull request](2026-12-27-small-commit-selection-before-pull-request.md)
- [2026-12-27 The hooks run only the missing tests, and a merge of main keeps the green ones](2026-12-27-hooks-run-only-the-missing-tests.md)
- [2026-12-25 Linked clip copies share the content, not the place](2026-12-25-linked-clip-copies.md)
- [2026-12-25 Instrument layers are modules of the matrix with one sum](2026-12-25-instrument-layers.md)
- [2026-12-25 Own device views: one per device type, in the config folder](2026-12-25-device-views-per-type.md)
- [2026-12-26 Six stems with MVSep Mega 53](2026-12-26-six-stems-with-mega53.md)
- [2026-12-26 Built-in device views: every device opens with a panel](2026-12-26-built-in-device-views.md)
- [2026-12-25 Decisions in the project: the agent gets them with the message and asks before it goes against one](2026-12-25-decisions-in-the-project.md)
- [2026-12-25 Sound catalog: modules as a frame, a swap is its own rare step](2026-12-25-sound-catalog-modules.md)
- [2026-12-26 External devices are an instrument module; note expression goes as MIDI 2.0 or MPE](2026-12-26-external-midi-module.md)
- [2026-12-26 Recording keeps the expression per note, MPE is recognised from the notes](2026-12-26-record-note-expression.md)
- [2026-12-26 Track presets: a whole track, copied into every song](2026-12-26-track-presets.md)
- [2026-12-26 Mackie Control: the V-Pots set pan, sends or plugin parameters](2026-12-26-mackie-vpot-modes.md)
- [2026-12-26 Audio repair: own linear prediction, the repairs are data on the clip](2026-12-26-audio-repair-on-the-clip.md)
- [2026-12-26 Modular synth engine: racks of modules, free cables](2026-12-26-modular-synth-engine.md)
- [2026-12-27 The drum synth is a whole kit in one instrument](2026-12-27-drum-synth-is-a-kit.md)
- [2026-12-27 MVSep Mega 53: the weights come from the author, unidaw ships only the graph](2026-12-27-mega53-weights-from-the-author.md)
- [2026-12-27 SCNet XL IHF for the four stems](2026-12-27-scnet-for-the-four-stems.md)
- [2026-12-27 Six stems only with MVSep Mega 53](2026-12-27-six-stems-only-with-mega53.md)
- [2026-12-27 Subtractive synth: one instrument with all analog models, swapped in place](2026-12-27-subtractive-synth-one-rack-of-models.md)
- [2026-12-28 At a limit of the engine an op is an error and changes nothing](2026-12-28-engine-limits-are-errors.md)
- [2026-12-29 Analyses of more than 60 s of audio are jobs](2026-12-29-long-analyses-are-jobs.md)
- [2026-12-29 Which limits get moved: steps 1 to 5](2026-12-29-which-limits-to-move.md)
- [2026-12-29 The push of a branch runs the direct tests and at most 30 random ones](2026-12-29-push-runs-direct-and-random-tests.md)
- [2026-12-29 A test run by hand chooses its tests like the push](2026-12-29-runs-by-hand-choose-like-the-push.md)
- [2026-12-30 Automation recording: latch, touch and write in a menu next to the button](2026-12-30-automation-recording-modes-in-a-menu.md)
- [2026-12-30 An insert goes next to the clips that play](2026-12-30-insert-goes-next-to-the-clips-that-play.md)
- [2026-12-30 Melodic stretching runs Rubber Band R3 with the short window](2026-12-30-melodic-stretch-runs-r3.md)
- [2026-12-30 Play on a controller starts at the clock](2026-12-30-controller-play-starts-at-the-clock.md)
- [2026-12-30 Play starts where the clock stands](2026-12-30-play-starts-where-the-clock-stands.md)
- [2026-12-30 Recording starts at the playhead](2026-12-30-recording-starts-at-the-playhead.md)
- [2026-12-30 Section buttons only on the selected section](2026-12-30-section-buttons-only-on-the-selected-section.md)
- [2026-12-30 A slower tempo cuts off no notes: the section gets longer](2026-12-30-slower-tempo-keeps-the-notes.md)
- [2026-12-31 A take over a clip on the track itself moves that clip to a lane](2026-12-31-take-over-a-clip-on-the-track-itself.md)

## Proposals (waiting for the maintainer, not valid yet)

- none
