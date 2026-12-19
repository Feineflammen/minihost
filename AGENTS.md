# Regeln für KIs in diesem Repo

Code lesbar halten: eine Anweisung pro Zeile, kurze Funktionen,
sprechende Namen. Keine Zeilen über 120 Zeichen. Lesbarkeit geht
vor Kürze, außer bei ausdrücklichen Größenlimits.

- Der Build prüft das mit `python3 tools/zeilen-pruefen.py src`. Ist er rot, nacharbeiten.
- `third_party/` ist fremder Code (Steinberg VST3-Schnittstellen) und wird nicht verändert.
- Jeder Push auf `main` veröffentlicht automatisch eine Release. Nur pushen, was baut.
- Version erhöhen: `VERSION` ändern (z. B. `0.2`). Die Laufnummer hängt der Workflow selbst an.
