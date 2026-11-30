# Toolchain

Alles, was die Werkzeuge in `tools/` brauchen, an **einer** Stelle — damit keine Sitzung damit
beginnt, ein `pip install` aus dem Gedächtnis zu rekonstruieren, und keine Sitzung endet, weil
`/tmp` geleert wurde.

```bash
tools/toolchain/bootstrap.sh                 # .toolchain/venv anlegen/aktualisieren
tools/toolchain/bootstrap.sh --recreate      # von vorn
eval "$(tools/toolchain/bootstrap.sh --env)" # PATH setzen (legt an, wenn nötig)
python3 tools/toolchain/doctor.py            # was diese Maschine kann
```

## Warum im Repository

Die Umgebung, in der dieses Projekt gebaut wird, ist flüchtig: Sandbox-Verzeichnisse werden
geleert, CI-Images wechseln, `/tmp` verschwindet zwischen zwei Sitzungen. Alles, was nur dort
installiert wurde, ist beim nächsten Mal weg — und die Fehlermeldung ist dann
`ModuleNotFoundError: fontTools`, mitten in einer Aufgabe, die eigentlich eine Wortmarke
rendern wollte.

Was überlebt, ist das Rezept: `requirements.txt` (exakt gepinnt) plus `bootstrap.sh`. Die
virtuelle Umgebung selbst ist in `.gitignore` und wird bei Bedarf in Sekunden neu gebaut.

## Was drin ist und warum

| Paket | Wofür | Pin-Grund |
| --- | --- | --- |
| `fonttools` | Inter-Umrisse lesen | 4.69.1 reproduziert `glyphs.json` byte-exakt |
| `brotli` | WOFF2 entpacken | von fontTools benötigt |
| `skia-pathops` | selbstberührende Konturen normalisieren | 0.9.2 trennt die Punzen von „e" und „p" |
| `cmake` | nativer Build | **3.31, nicht 4.x**: CMake 4 entfernt die Kompatibilität mit `cmake_minimum_required < 3.5`, und Blenders Baum ist voll davon |
| `ninja` | Generator für den nativen Build | schnell, deterministisch |
| `ziglang` | Cross-Kompilierung nach Windows/ARM64 | Zig bringt Clang mit; kein mingw-w64, kein Windows-SDK, kein root |
| `pyyaml` | Konfiguration späterer Werkzeuge | fehlte in der Sandbox, deshalb hier |

`--only-binary :all:` im Bootstrap ist Absicht: keine Compiler-Ausgabe, keine halbe Stunde
gcc für eine PNG-Neuberechnung, und auf Servern ohne Build-Toolchain läuft es trotzdem.

## Nebenwirkung: CMake ist jetzt da

Vorher galt „kein cmake/ninja in der Sandbox" als Blocker für jeden nativen Build. Das ist
erledigt: Beide kommen aus PyPI als Wheels und liegen nach `bootstrap.sh` im Venv. Ein
`cmake -S . -B build -G Ninja` ist damit möglich, sobald der Baum es zulässt — ohne
Systempakete, ohne root.

## Wofür CMake jetzt gebraucht wird

`CMakeLists.txt` im Wurzelverzeichnis baut den Kern (Quality Governor, generierte Theme-Tabellen
und die drei Tests) ohne den Upstream-Baum — auf Linux, Windows und macOS:

```bash
eval "$(tools/toolchain/bootstrap.sh --env)"
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Der Make-Pfad (`make -C sculper/tests test`) bleibt für Umgebungen ohne CMake.

## Windows bauen, ohne Windows zu haben

```bash
python tools/build/cross_compile.py --check
#   x86_64-windows-gnu     ok    372736 bytes  sculper-core-x86_64_windows_gnu.exe
#   aarch64-windows-gnu    ok    338432 bytes  sculper-core-aarch64_windows_gnu.exe
#   x86_64-linux-gnu       ok   1623544 bytes  sculper-core-x86_64_linux_gnu
```

`zig c++` kompiliert dieselben Quellen für Windows — und das Skript prüft das Ergebnis, statt
sich auf den Exit-Code zu verlassen: PE-Signatur, Maschinentyp (`0x8664` bzw. `0xAA64`), PE32+
und Subsystem. Eine x86-64-Binary für das ARM64-Ziel wird abgelehnt; genau dieser Verwechsler
ist der Grund für die Prüfung.

Was das **nicht** beweist: dass die Binärdatei läuft. Dafür braucht es Windows oder einen
Emulator. Der CI-Job `core` baut und testet nativ auf `windows-latest`; dieser Job beweist, dass
der Code unter dem Windows-ABI überhaupt kompiliert — auch lokal, ohne Runner.

## Was diese Runner sonst noch können

Für die Planung relevant, damit keine Aufgabe als „geht hier nicht" abgelegt wird, obwohl sie
geht:

- **Internet** — PyPI, npm, GitHub, Fonts, alles erreichbar (Ausnahmen:
  `release-assets.githubusercontent.com` ist blockiert).
- **Chromium / Headless-Browser** — über `npx playwright` bzw. eine
  `~/.cache/ms-playwright`-Installation. Damit sind PDF-Exporte der Dokumentation,
  Screenshots der Docs und visuelle Prüfungen von HTML möglich. `doctor.py` findet den Browser
  auch dann, wenn er nicht im `PATH` liegt.
- **Node/npm** vorhanden; damit auch Markdown-Werkzeuge, `puppeteer`, `playwright`.
- **gcc/g++/make** vorhanden, clang nicht — für Warnungsparität ggf. nachinstallierbar.
- **Cross-Builds**: `zig c++` im Toolchain-Venv baut Windows-x64 und -ARM64 aus Linux
  (`tools/build/cross_compile.py`). Ein MSIX braucht weiterhin `signtool` bzw. einen
  Windows-Runner.

`doctor.py --require build` macht daraus eine harte Zusage: Fehlt etwas aus der Gruppe, endet
der Aufruf mit Exit 1 statt mit einem Traceback zwanzig Minuten später.

## Aktualisieren

1. Pin in `requirements.txt` ändern.
2. `tools/toolchain/bootstrap.sh` — installiert nur, was sich geändert hat (Hash-Stempel).
3. Gates laufen lassen, **besonders** `extract_wordmark_glyphs.py --check` und
   `render_wordmark.py --check`: Ein fontTools-Update, das die Outline-Normalisierung ändert,
   ist ein sichtbarer Unterschied in einem Logo, kein stilles Detail.
4. Committen — Rezept und Ergebnis zusammen.
