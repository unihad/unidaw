# Öffentlicher Stand ohne interne Abläufe und Verweise

- **Status:** gilt (mit dem Approve des PRs)
- **Datum:** 2026-12-03, Entwurf Claude Code
- **Ergänzt:** [2026-11-18 Öffentlicher Stand ohne Git-Historie](2026-11-18-oeffentlicher-stand-ohne-historie.md)

## Kontext

Der Export (`tools/export_public.sh`) ließ nur die Todos, den Steckbrief,
die alte Vertriebsplanung und den Diva-Katalog weg. Im öffentlichen Stand
standen weiter: die Arbeitsregeln der Agenten, die Produktion der Shorts,
die Sample-Platte des Entwicklungsrechners samt Lizenzklauseln der
Hersteller, die interne Planung, rund 60 Dateien mit dem Namen des
Maintainers und über 100 Verweise auf Todos, die nicht öffentlich sind.

## Entscheidung

1. **Ganz aus dem Export** (Liste `EXCLUDE` im Skript): die Arbeitsregeln
   der Agenten (`AGENTS.md`), die Sample-Platte
   (`docs/sample-bibliothek.md`), die Decisions zur Klang-Analyse je
   Hersteller und zu den Analyse-Ops auf gesperrten Samples (zitieren
   Lizenzen der Hersteller), die Decision zu Open Source und Spenden, die
   Feature-Longlist, die Shorts samt Demo-Video (`docs/shorts.md`,
   `docs/demo-video.md`, `tools/short/`, Decision dazu). Die Funktionen
   selbst (Analyse je Ordner sperren, Herkunft) bleiben im Code und in
   `ARCHITECTURE.md`. Bauen und Testen steht im README.
2. **Die übrigen Dateien werden neutral:** kein Personenname
   („Entscheidung 2026-10-24“, „der Maintainer“), kein Verweis auf eine
   Todo-Datei oder einen Todo-Namen (statt dessen das Datum oder der
   Inhalt), keine internen Werkzeuge und Repos. Das gilt im Repo selbst,
   nicht nur im Export — main und der öffentliche Stand haben denselben
   Baum.
3. **Das Skript prüft es:** eine Sperrliste (`tools/export_public.deny`,
   eine Zeichenfolge je Zeile, nicht im Export) bricht den Export mit
   Datei und Zeile ab. `export_public_flow` exportiert den Arbeitsstand,
   also hält die Suite jeden Commit an, der wieder Internes in eine
   exportierte Datei schreibt.

## Folgen

- Neue Decisions tragen als Status „gilt (Datum)“ oder „gilt (mit dem
  Approve des PRs)“, ohne Namen (Regel auch in `README.md` hier).
- Eine neue interne Datei kommt in `EXCLUDE`; ihre Decisions stehen nicht
  in der Liste in `README.md`.
- Die Namen ausgeschlossener Dateien stehen nur noch in `EXCLUDE`, im
  Test des Exports und in der Decision zum öffentlichen Stand — dort mit
  Absicht.
