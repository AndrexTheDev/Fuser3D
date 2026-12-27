# Headless Blender für die Referenzdatei

Diese Umgebung braucht keinen Grafikbildschirm, um eine echte `.blend`-Datei zu erzeugen — aber
sie braucht Blender. Blenders eigene Testdateien liegen in Git LFS (nicht abrufbar), ein
selbstgeschriebener `.blend` wäre als Referenz wertlos, und ein Quellbau von Blender ist ein
Nachmittag Kosten für einen Fingerprint. Der Weg, der bleibt, ist der offizielle: **Blender als
Python-Modul von PyPI**.

## Was hier passiert

| Schritt | Warum |
| --- | --- |
| `bpy==5.2.5` als Wheel von PyPI, per sha256 gepinnt | Es ist genau die Version, gegen die das Projekt konform sein will (`sdna/upstream`, `tools/build/upstream.lock.json`). |
| CPython **3.13** aus dem Quelltext (`codeload.github.com`), gebaut nach `.toolchain/python313` | Das Wheel ist `cp313`. Ein fertiger Standalone-Interpreter wäre einfacher, liegt aber auf `release-assets.githubusercontent.com` — nicht in der erlaubten Host-Liste. Der Bau dauert auf zwei Kernen ~6 Minuten; `build_python.py` macht ihn reproduzierbar. |
| zlib-Extension selbst kompiliert | Der Container hat `libz.so.1`, aber keinen `zlib.h` — CPython baute also ohne zlib: kein `gzip`, kein `zipfile`, und Blenders eigenes Add-on-Modul scheitert beim Installieren aus einer `.zip`. Statt den Interpreter neu zu bauen, wird das eine C-Modul gegen ein selbst gebautes zlib kompiliert (`build_python.py`). |
| bpy-Abhängigkeiten (`cattrs`, `numpy`, `requests`, `zstandard`, `cython`) als cp313-Wheels | Das Wheel per Hand zu entpacken überspringt seine `requires_dist`. Ergebnis wäre: `import bpy` läuft, aber `numpy` fehlt und Blenders Add-on-Verwaltung stirbt später an `cattrs`. |
| Stub-Bibliotheken für fehlende X11/GL-Bibliotheken (`stub_libs.py`) | Das Wheel linkt gegen `libX11`, `libXi`, `libXfixes`, `libXrender`, `libxkbcommon`, `libGL`, `libEGL`, `libpulse`, `libasound`, `libXt`, `libcuda`. Im Container fehlen die meisten, `apt` hat kein Netz, root ist zwar da, hilft aber nicht. Die Stubs erfüllen die `NEEDED`-Einträge des Loaders; im Hintergrundmodus wird keine dieser Funktionen aufgerufen. |
| `make_reference.py` erzeugt `.blend` + Fingerprint | Der eigentliche Zweck; siehe unten. |

**Grenze, ausdrücklich:** mit Stubs gibt es keine GUI, kein OpenGL, kein Rendern. Alles, was
`bpy.ops.wm.save_as_mainfile` braucht, funktioniert; ein EEVEE-Render nicht. Wer Golden Images
will, braucht echte Treiber — Cycles auf der CPU ginge, ist aber ein eigener Schritt.

## Ergebnis

```
sdna/ref-5.2.blend             541.150 B, unkomprimiert (jeder Test liest sie ohne Zusatzpaket)
sdna/ref-5.2-compressed.blend   90.698 B, zstd (so speichert Blender standardmäßig)
sdna/ref-5.2.json              Fingerprint: 5.271 Namen, 1.137 Typen, 993 Structs
  structure_hash  b6a57c2765664c4b2107867ba8160c9578614bc69c77f7b796f5db8ea3408dec
```

Zwei Dinge hat die Datei sofort aufgedeckt, die vorher nur Vermutung waren:

1. **Blender 5.2 speichert standardmäßig zstd-komprimiert**, und zwar in mehreren
   aneinandergehängten Frames (~128 KiB). Ein Leser, der nur den nackten Header kennt, lehnt
   jede gewöhnliche Datei dieser Version ab. `sdna_hash.py` entpackt jetzt alle Frames
   (`decompress_zstd`), mit `zstandard` als gepinnter Abhängigkeit — und mit einer klaren
   Fehlermeldung, wenn das Modul fehlt.
2. **`uiFont` steht in der DNA, wird aber nie geschrieben.** Upstream markiert den Struct mit
   zwei `#`-Zeilen; `dna_parse.cc` sagt dazu: „`# #` markers in the source flag the next struct
   definition to be skipped". Unsere Layout-Referenz führt ihn jetzt als
   `"serialized": false` mit Begründung, statt eine Struktur zu versprechen, die in keiner
   Datei vorkommt.

Der Gegencheck, der die ganze Mühe rechtfertigt: **alle 18 serialisierten Theme-Structs haben in
Blenders SDNA exakt die Größe, die unser gcc-Probe aus den vendorten Headern gemessen hat** —
`bTheme` 15.576, `ThemeUI` 1.064, `ThemeSpace` 712, `uiStyle` 232, `ThemeCommon` 152,
`uiWidgetColors` 40. Der Theme-Writer schreibt also in nachgewiesen die richtigen Offsets.

## Selbst nachvollziehen

```bash
# 1) Interpreter bauen (einmalig, ~6 min auf zwei Kernen), inklusive zlib-Modul
python3 tools/compat/headless/build_python.py

# Was das Skript im Quellbaum tut, falls man es von Hand nachvollziehen will
# (im entpackten cpython-3.13.18/, danach zlibmodule.c gegen eine selbst gebaute libz):
./configure --prefix=.toolchain/python313 --without-ensurepip --disable-test-modules
make -j2 && make install

# 2) Wheel, Abhängigkeiten und Stubs (gepinnt, hash-geprüft, ~1 min)
python3 tools/compat/headless/stub_libs.py --prepare

# 3) Umgebung setzen und die Referenzen erzeugen
eval "$(python3 tools/compat/headless/stub_libs.py --print-env)"
.toolchain/python313/bin/python3.13 tools/compat/make_reference.py      # .blend + SDNA
.toolchain/python313/bin/python3.13 tools/compat/bpy_surface.py         # bpy-API-Dump

# 4) Prüfen (im CI der eigentliche Gate)
.toolchain/python313/bin/python3.13 tools/compat/bpy_surface.py --check
python3 tools/compat/sdna_hash.py build/bin/sculper.blend --expect sdna/ref-5.2.json
```

`--summary` und `--check` schreiben nichts; nur der Aufruf ohne Aktion erzeugt die Datei neu.

`stub_libs.py --prepare` lädt das Wheel (sha256 aus der Tabelle im Skript), entpackt es nach
`.toolchain/bpy/` und erzeugt die Stubs, indem es `ldd -r` auf das Blender-Modul anwendet und so
lange Symbole ergänzt, bis nichts mehr fehlt. Auf einem Rechner mit vollständigen X11/GL-Bibliotheken
ist der Stub-Schritt ein No-op — dann bleibt nur `pip install bpy==5.2.5`.

## Der `bpy`-API-Dump

`sdna/bpy-api-5.2.json` (1,8 MB) beschreibt, was ein Add-on vorfindet: 46 Module, 4.171 Klassen,
18.601 Properties, 1.344 Enums, 2.837 Funktionen/Operatoren — Namen, Property-Typen, Signaturen,
Enum-Einträge und der *Typ* von Konstanten (nicht ihr Wert: `bpy.app.version` ändert sich mit der
Upstream-Version, das ist erwartet).

Zwei Entscheidungen halten die Datei klein und die Diffs lesbar:

- **Nur selbst deklarierte Member.** RNA liefert auf jeder Klasse auch alle geerbten Properties;
  `ShaderNodeMath` wiederholt damit jeden `Node`-Property, und über 4.000 Klassen wird daraus ein
  35-MB-Dump. Geerbte Einträge stehen einmal dort, wo sie definiert sind.
- **`bpy.ops` wird explizit gelaufen.** `dir(bpy.ops)` zeigt nur Kategorien; die Operatoren samt
  ihrer RNA-Argumente sind die Fläche, gegen die Add-ons am häufigsten brechen.

## Warum das im Repository liegt

Interpreter und Wheel sind zusammen über 2 GB und gehören nicht in Git; die Rezeptur gehört sehr
wohl hinein. Nebenbei: `.toolchain/` überlebt eine Sitzung nicht zwangsläufig (Snapshot-Grenzen) —
eine frühere Fassung baute den Interpreter nach `/tmp`, und die nächste Sitzung fand ein leeres
Verzeichnis. Beides ist jetzt eine Frage von zwei Befehlen, nicht von Nachdenken. Ohne sie wäre die Referenzdatei ein Artefakt ohne Herkunft — und die nächste Session
würde dieselben Sackgassen noch einmal ablaufen (LFS, Quellbau von Blender, `apt` ohne Netz,
einzelner zstd-Frame).
