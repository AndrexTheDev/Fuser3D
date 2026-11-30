# Toolchain

Alles, was die Werkzeuge in `tools/` brauchen, an **einer** Stelle — damit keine Sitzung damit
beginnt, ein `pip install` aus dem Gedächtnis zu rekonstruieren, und keine Sitzung endet, weil
`/tmp` geleert wurde.

```bash
python3 tools/toolchain/restore.py           # alles Fehlende bauen, dann prüfen
python3 tools/toolchain/restore.py --check   # nur berichten (Exit 1, wenn etwas fehlt)

tools/toolchain/bootstrap.sh                 # .toolchain/venv anlegen/aktualisieren
tools/toolchain/bootstrap.sh --recreate      # von vorn
eval "$(tools/toolchain/bootstrap.sh --env)" # PATH setzen (legt an, wenn nötig)
python3 tools/toolchain/doctor.py            # was diese Maschine kann
```

`restore.py` ist die Abkürzung für „diese Sitzung fängt bei null an": venv, CPython 3.13 mit
zlib-Extension, `bpy`-Wheel samt Stubs und Abhängigkeiten — in dieser Reihenfolge, weil jede Stufe
die vorherige braucht. Danach laufen zwei echte Prüfungen (`import zlib, gzip, zipfile` und
`import bpy, numpy`), denn „Verzeichnis existiert" ist kein Beweis: genau so sah der Zustand aus,
in dem `import bpy` lief und Blenders Add-on-Verwaltung später an `cattrs` starb.

## Was ein Schritt beweisen muss

`restore.py` prüft nicht mehr, ob eine Datei existiert, sondern ob sie funktioniert: jeder
`Step` hat ein `verify`-Kommando, das mit dem zuständigen Interpreter läuft. Der Grund stand
zweimal hintereinander im Log:

1. `.toolchain/python313/bin/python3.13` war da, aber ohne `zlib` gebaut — der nächste Schritt
   scheiterte dann beim Entpacken eines Wheels statt beim Namen des Problems.
2. `.toolchain/bpy/bpy` war ein **leeres Verzeichnis** aus dem abgebrochenen Entpacken. Ein
   leerer Ordner mit diesem Namen importiert als *Namespace-Paket*: `import bpy` meldet Erfolg,
   obwohl nichts dahintersteht. Deshalb fragt der Schritt `bpy.app` **und** `numpy` ab — die
   Abhängigkeit, die in der Wheel-Metadaten steht und beim Entpacken von Hand verlorengeht.

Der erste Lauf mit funktionierendem `bpy` hat dann sofort einen echten Fehler gefunden:
`make_reference.py` verglich `file_format_version` auf der Fingerprint-JSON (die den Schlüssel
gar nicht hat) gegen die Metadaten (die ihn hat) und meldete für jedes gute Paar ein Problem.
Nach dem Fix (`compare_variants` nimmt beide Hälften) erzeugt ein neu gebauter Referenzstand
denselben Fingerprint wie der eingecheckte: `structure_hash` `b6a57c27…`, `layout_hash`
`5dae3051…`, 5271/1137/993 Namen/Typen/Structs. Das ist der Beweis, dass `sdna/ref-5.2.json`
nicht geraten, sondern reproduzierbar ist — ausführbar mit:

```bash
eval "$(python3 tools/compat/headless/stub_libs.py --print-env)"
.toolchain/python313/bin/python3.13 tools/compat/make_reference.py \
    --blend /tmp/refcheck.blend --json /tmp/refcheck.json
```

Die Zahlen von heute: 721 Python-Tests, alle grün — 599 in den zehn Werkzeug-Verzeichnissen
(49 davon Toolchain, 109 Compat inklusive der sieben `compare_variants`-Tests), 42 in
`tests/addons`, 54 in `tests/exporters` und 26 in `tests/python`.

## Nach einem Reset

Zwei Dinge verschwinden, obwohl ihre Rezepte bleiben:

1. **`.toolchain/`** — venv, Interpreter, Wheel. Wiederherstellung: `restore.py` (oben).
   `restore.py --check` meldet zusätzlich, wenn `HEAD` nicht mehr der Remote-Branch ist — genau der
   Zustand, der wie ein normaler Arbeitsbaum aussieht, bis ein Skript aus `tools/build/` fehlt.
2. **Der gesamte Git-Zustand**, wenn die Umgebung den Checkout auf den Basis-Commit
   zurückgesetzt hat. Symptom: `git log` zeigt einen Commit („Initial commit"), und `git status`
   führt sämtliche Projektdateien als untracked. Die Arbeit ist dann **nicht** verloren — sie
   liegt auf dem Remote:

   ```bash
   branch="$(git rev-parse --abbrev-ref HEAD)"
   git fetch origin
   git log --oneline "origin/$branch" | head -3      # ist der eigene Stand da?
   tar --exclude=./.git --exclude=./.toolchain -cf /tmp/backup.tar .   # ungepushte Arbeit sichern
   git reset --hard "origin/$branch"
   tar -xf /tmp/backup.tar -C .                     # und wieder darüberlegen
   ```

   Der Umweg über das Tarball ist Absicht: `reset --hard` überschreibt verfolgte Dateien, und
   ungepushte Änderungen an genau diesen Dateien wären sonst weg.

Nebenbei: Die Snapshot-Mechanik der Umgebung überspringt Verzeichnisse mit Namen wie `build`,
`dist`, `out`, `target`. In diesem Repository liegen darunter **verfolgte** Dateien
(`tools/build/`, `branding/theme/dist/`) — nach einem Reset fehlen sie im Arbeitsbaum, bis
`git reset --hard` (oder `git checkout -- .`) sie zurückholt. Deshalb ist der Git-Zustand der
maßgebliche Speicher, nicht das Dateisystem.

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
