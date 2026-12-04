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
  file is part of the public state (`tools/export_public.sh` checks it).
  Status e.g. "accepted (2026-12-03)" or "accepted (with the approval of the PR)".
  Decisions that only apply internally are listed in `EXCLUDE` of the script and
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
- [2026-10-25 Commits only in todos and docs without the test suite](2026-10-25-doku-commits-ohne-suite.md)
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

## Proposals (waiting for the maintainer, not valid yet)

- none
