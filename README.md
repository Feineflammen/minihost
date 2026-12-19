# MiniHost

Kleiner Windows-Player für **ein** VST3-Instrument: Plugin laden, MIDI-Keyboard anschließen, spielen.
Ohne Installation, eine einzelne EXE.

**Download:** [MiniHost.exe](https://github.com/Feineflammen/minihost/releases/latest/download/MiniHost.exe)
· [alle Versionen](https://github.com/Feineflammen/minihost/releases)

## Was er kann

- Lädt ein VST3-Instrument und zeigt dessen Oberfläche
- MIDI-Eingang über WinMM (USB-Keyboards usw.)
- Audioausgabe über WASAPI oder den installierten ASIO-Treiber (kein ASIO-Treiber enthalten)
- Merkt sich Einstellungen in `settings.ini` neben der EXE und den Plugin-Zustand

Windows 10/11, 64 Bit.

## Bauen

Jeder Push auf `main` baut die EXE per GitHub Actions und veröffentlicht automatisch eine neue Release
(`.github/workflows/build.yml`). Die Version ist `VERSION` plus Laufnummer, z. B. `0.1.7`.

Lokal unter Linux mit MinGW-w64 (getestet mit GCC 13 und 14):

```sh
sudo apt-get install g++-mingw-w64-x86-64-posix binutils-mingw-w64-x86-64
CXX=x86_64-w64-mingw32-g++-posix sh src/build.sh     # erzeugt MiniHost.exe im Hauptordner
```

Lesbarkeit prüfen (läuft auch im Build, Zeilen höchstens 120 Zeichen):

```sh
python3 tools/zeilen-pruefen.py src
```

## Offline-Test unter Linux

```sh
g++ -std=c++17 -Isrc -Ithird_party src/test.cpp -ldl -o integration
./integration /pfad/Nekobi.vst3/Contents/x86_64-linux/Nekobi.so
./integration /pfad/Kars.vst3/Contents/x86_64-linux/Kars.so
```

Getestet mit den Linux-x86_64-Builds aus [DPF-Plugins 1.7](https://github.com/DISTRHO/DPF-Plugins/releases/tag/v1.7)
(nicht enthalten). Geprüft werden unter anderem Note-On, Note-Off über Velocity 0, das Freigeben gehaltener Noten,
MIDI-Zuordnungen, Sample-Konvertierung und der Zustand nach erneutem Laden. Der Test schreibt kurz `roundtrip.tmp`
ins Arbeitsverzeichnis, also in einem eigenen Ordner ausführen. Im Build wird `test.cpp` nur kompiliert, weil die
Plugins dort fehlen.

## Aufbau

| Datei | Inhalt |
|---|---|
| `src/main.cpp` | Fenster, VST3-Loader, MIDI-Eingang |
| `src/audio.hpp` | Audioausgänge und WASAPI-Thread |
| `src/engine.hpp` | Busse, Plugin-Lebenszyklus, Zustand, Audiobearbeitung |
| `src/support.hpp` | VST3-Hostschnittstellen und Ereigniswarteschlangen |
| `src/samples.hpp` | Sample-Konvertierung für ASIO-Puffer |
| `src/test.cpp` | Test des plattformübergreifenden Kerns ohne Hardware |
| `third_party/pluginterfaces/` | VST3-Schnittstellen von Steinberg ([Quelle](https://github.com/steinbergmedia/vst3_pluginterfaces)), MIT-Lizenz |

## Lizenz

MiniHost ist freie Software unter der [GNU General Public License, Version 3](LICENSE).
Die VST3-Schnittstellen in `third_party/pluginterfaces/` stehen unter der MIT-Lizenz von Steinberg.
VST ist eine Marke der Steinberg Media Technologies GmbH; MiniHost ist kein Produkt von Steinberg.

Hobbyprojekt, mit KI entstanden. Benutzung auf eigene Gefahr.
