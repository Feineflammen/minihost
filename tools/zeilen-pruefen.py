#!/usr/bin/env python3
"""Meldet zu lange Codezeilen. Exit-Code 1, wenn etwas gefunden wurde (lässt den Build rot werden).

    python3 zeilen-pruefen.py src tests            Standard: 120 Zeichen
    python3 zeilen-pruefen.py --max 100 src

Ausnahmen: Dateien mit "zeilen-pruefen: aus" in den ersten 5 Zeilen
(z. B. absichtlich gequetschter Code bei Größenlimits) und *.min.js.
"""
import sys
from pathlib import Path

ENDUNGEN = {".c", ".cc", ".cpp", ".h", ".hpp", ".ino", ".js", ".mjs", ".py", ".glsl", ".frag", ".vert", ".css"}


def main(argumente):
    grenze = 120
    if argumente[:1] == ["--max"]:
        grenze = int(argumente[1])
        argumente = argumente[2:]
    ordner = argumente or ["."]
    funde = []
    for start in ordner:
        for datei in sorted(Path(start).rglob("*")):
            if datei.suffix not in ENDUNGEN or datei.name.endswith(".min.js") or not datei.is_file():
                continue
            zeilen = datei.read_text(encoding="utf-8", errors="replace").splitlines()
            if any("zeilen-pruefen: aus" in z for z in zeilen[:5]):
                continue
            for nummer, zeile in enumerate(zeilen, 1):
                if len(zeile) > grenze:
                    funde.append(f"{datei}:{nummer}: {len(zeile)} Zeichen")
    for fund in funde:
        print(fund)
    if funde:
        print(f"\n{len(funde)} Zeilen länger als {grenze} Zeichen. Bitte umbrechen oder aufteilen.")
        return 1
    print(f"Alle Zeilen höchstens {grenze} Zeichen.")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
