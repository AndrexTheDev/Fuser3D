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
| CPython **3.13** aus dem Quelltext (`codeload.github.com`) | Das Wheel ist `cp313`. Ein fertiger Standalone-Interpreter wäre einfacher, liegt aber auf `release-assets.githubusercontent.com` — nicht in der erlaubten Host-Liste. Ein Quellbau mit `./configure && make -j2` dauert wenige Minuten. |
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
# 1) Interpreter (einmalig, ~8 min auf zwei Kernen)
curl -sSL -o /tmp/cpython.tar.gz \
  https://codeload.github.com/python/cpython/tar.gz/refs/tags/v3.13.18
tar xzf /tmp/cpython.tar.gz -C /tmp && cd /tmp/cpython-3.13.18
./configure --prefix=/tmp/py313 --without-ensurepip --disable-test-modules && make -j2 && make install

# 2) Wheel + Stubs (gepinnt, hash-geprüft)
python3 tools/compat/headless/stub_libs.py --prepare

# 3) Referenz erzeugen
LD_LIBRARY_PATH=.toolchain/bpy/stubs:.toolchain/bpy/bpy/lib \
PYTHONPATH=.toolchain/bpy \
/tmp/py313/bin/python3.13 tools/compat/make_reference.py
```

`stub_libs.py --prepare` lädt das Wheel (sha256 aus der Tabelle im Skript), entpackt es nach
`.toolchain/bpy/` und erzeugt die Stubs, indem es `ldd -r` auf das Blender-Modul anwendet und so
lange Symbole ergänzt, bis nichts mehr fehlt. Auf einem Rechner mit vollständigen X11/GL-Bibliotheken
ist der Stub-Schritt ein No-op — dann bleibt nur `pip install bpy==5.2.5`.

## Warum das im Repository liegt

Der Interpreter und das Wheel sind ~900 MB und gehören nicht in Git; die Rezeptur gehört sehr
wohl hinein. Ohne sie wäre die Referenzdatei ein Artefakt ohne Herkunft — und die nächste Session
würde dieselben Sackgassen noch einmal ablaufen (LFS, Quellbau von Blender, `apt` ohne Netz,
einzelner zstd-Frame).
