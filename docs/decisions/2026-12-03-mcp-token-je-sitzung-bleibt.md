# MCP-Plugin liest den Token je Sitzung weiter vom Rechner

- **Status:** gilt (mit dem Approve des PRs; Wahl „so-lassen“ am
  2026-12-03)
- **Datum:** 2026-12-03, Entwurf Claude Code

## Kontext

Das Validate im Plugin-Verzeichnis von Anthropic meldet für `mcp/`: das
Plugin liest einen Credential vom Rechner des Nutzers (`UNIDAW_TOKEN` oder
`<config>/api-token-<port>`, `token()` in `mcp/unidaw_mcp.py`). Die
Checkliste
(https://claude.com/docs/plugins/pre-submission-checklist.md, „Review what
the plugin runs and connects to“) will stattdessen eine `userConfig`-Option
mit `sensitive: true`. Der Befund ist dort „held for a reviewer“, kein
Blocker.

Der Token ist kein Konto-Credential: unidaw erzeugt ihn bei jedem Start neu
(32 Zufallsbytes, außer `UNIDAW_TOKEN` ist gesetzt), schreibt ihn mit
Rechten 0600 nach `<config>/api-token-<port>` und nimmt ihn nur auf
127.0.0.1 an (`sessionToken()` in `dawd/source/main.cpp`; `ARCHITECTURE.md`,
localhost-API absichern). Ein fester Wert aus `userConfig` wäre nach dem
nächsten Neustart von unidaw falsch.

## Entscheidung

- Das Plugin liest den Token weiter bei jedem Aufruf vom Rechner. Keine
  `userConfig`-Option, kein fester Token in unidaw.
- Beim Einreichen ins Verzeichnis erklären wir den Befund mit dem Text in
  [`docs/mcp-veroeffentlichen.md`](../mcp-veroeffentlichen.md), Abschnitt
  „Plugin-Verzeichnis: Token-Befund“.

## Alternativen

- **Fester Token**: unidaw bekommt einen Token, den der Nutzer einmal
  erzeugt und im Plugin per `userConfig` einträgt; `manifest.json` des
  MCPB-Bundles ebenso. Verworfen: ein Schritt mehr bei der Installation,
  Token-Wechsel heißt Plugin neu konfigurieren, und ein fester Token ist
  schwächer als einer je Sitzung.

## Folgen

- Installation über den Marketplace (`claude plugin install unidaw@unihad`)
  und das MCPB-Bundle bleiben, wie sie sind.
- Hält der Reviewer den Befund trotz Erklärung, kommt die Frage neu auf
  (dann mit der Alternative oben). Solange unihad keine „Verified
  organization“ ist, nimmt das Verzeichnis lokale MCP-Server ohnehin nicht
  an.
