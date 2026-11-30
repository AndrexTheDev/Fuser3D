# SDNA-Referenzdaten

Hier liegt pro Upstream-Version **ein** Referenz-Fingerprint der Datenlayouts:

```
sdna/ref-5.2.blend              von Blender 5.2.5 selbst geschrieben (541 KB, unkomprimiert)
sdna/ref-5.2-compressed.blend   dieselbe Datei, wie Blender sie standardmaessig speichert (zstd, 91 KB)
sdna/ref-5.2.json               Fingerprint daraus: 5.271 Namen, 1.137 Typen, 993 Structs
sdna/btheme-5.2.json            Theme-Feldkatalog aus der gepinnten Upstream-DNA
sdna/layout-theme-5.2.5-lp64.json  gemessenes Speicherlayout derselben DNA (gcc, sizeof/offsetof)
sdna/upstream/                  gepinnte Upstream-Header + Manifest (Herkunft, Commit, SHA-256)
```

Zwei Referenzen, zwei Fragen — der Unterschied ist wichtig:

| Datei | Antwortet auf | Erzeugt von | Braucht |
| --- | --- | --- | --- |
| `btheme-5.2.json` | *welche* Felder existieren | Parser über den Header | nichts |
| `layout-theme-5.2.5-lp64.json` | *wo* sie liegen (Byte-Offsets) | gcc über denselben Header | einen C-Compiler |

Der Feldkatalog kann keine Offsets liefern: Die hängen von Alignment, Zeigergröße und Padding ab,
und die einzige Autorität dafür ist ein Compiler, der den Header liest. Genau das tut
[`../tools/compat/sdna_layout.py`](../tools/compat/sdna_layout.py): Es schreibt ein C-Programm mit
`sizeof`/`offsetof` für jede Struktur und jedes Feld, kompiliert es, führt es aus und checkt das
Ergebnis ein.

```bash
python tools/compat/sdna_layout.py                 # Referenz neu erzeugen
python tools/compat/sdna_layout.py --check         # CI-Gate
python tools/compat/sdna_layout.py --struct bTheme # 15.576 Bytes, 29 Felder
python tools/compat/sdna_layout.py --path tui.wcol_regular.outline
#   +  1104  bTheme.tui            (ThemeUI)
#   +  1104  ThemeUI.wcol_regular  (uiWidgetColors)
#   +  1104  uiWidgetColors.outline (unsigned char)
```

Warum das zählt: Ein Theme wird als rohe Bytes in die Struktur geschrieben. Ein um vier Byte
verschobener Offset ist keine Fehlermeldung, sondern eine Statusleistenfarbe, die zehn Minuten
später in einer Toolbar auftaucht. Die Referenz macht daraus eine Zahl, die vor dem Schreiben
prüfbar ist — und `--check` prüft sie gegen den Compiler, nicht gegen die eigene Erwartung.

## Theme-Feldkatalog (`btheme-5.2.json`)

Nicht zu verwechseln mit dem `.blend`-Fingerprint: `btheme-5.2.json` beschreibt **eine** Struktur,
`bTheme`, aber vollständig — 19 C-Strukturen, 3.564 Blattfelder, 3.251 davon RGBA-Farben, mit
Typ, Array-Größe und Art. Erzeugt von [`../tools/theme/extract_btheme.py`](../tools/theme/extract_btheme.py)
aus `sdna/upstream/DNA_theme_types.h` (Blender `v5.2.5`, Byte-Pin im Manifest).

Zweck: Ein Theme, das ein Feld setzt, das es nicht gibt, lädt fehlerfrei und färbt nichts. Mit
diesem Katalog ist jeder Feldpfad prüfbar, bevor irgendetwas gerendert wird.

```bash
python tools/theme/extract_btheme.py --check    # Katalog == gepinnte DNA?
python tools/theme/map_btheme.py --check        # Token-Mapping gültig und aktuell?
```

## Zwei Container-Formate (Fund beim Lesen der Upstream-Quellen)

Der `.blend`-Container hat seit Blender 5.0 eine **zweite** Form, und 5.0+ schreibt sie
standardmäßig:

| | historisch (≤ 4.x) | aktuell (≥ 5.0, Standard) |
| --- | --- | --- |
| Header | 12 Byte, `BLENDER` + Pointer- + Endian-Zeichen + 3 Versionsziffern | 17 Byte, `BLENDER17-01v0500` |
| Block-Header | `BHead4` (20 B) / `SmallBHead8` (24 B) | `LargeBHead8` (32 B) |
| Block-Länge | `int32` | `int64` |
| Endianness | `v` / `V` im Header | immer Little-Endian |

Unser Prüfer kannte nur die historische Form — er hätte **jede** Datei der gepinnten Version
5.2.5 abgelehnt („invalid pointer-size marker"). Das ist jetzt behoben: `read_blend()` erkennt
beide Header, wählt das passende Block-Layout und meldet die Form in den Metadaten
(`file_format_version`). Die Byte-Größen sind gegen Blenders eigene Python-Implementierung
(`scripts/modules/_blendfile_header.py`) geprüft: `BHead4` 20 B, `SmallBHead8` 24 B,
`LargeBHead8` 32 B.

Die SDNA-Nutzlast selbst ist in beiden Formen identisch (`DNA_sdna_from_data`), deshalb
ändern sich die Fingerprints nicht: Ein Test vergleicht beide Container und erwartet gleiche
Hashes.

## Die Referenz ist da — und was sie aufgedeckt hat

`sdna/ref-5.2.blend` hat **Blender 5.2.5 selbst geschrieben** (`bpy` von PyPI, headless; das
Rezept liegt in [`../tools/compat/headless/README.md`](../tools/compat/headless/README.md),
erzeugt von [`../tools/compat/make_reference.py`](../tools/compat/make_reference.py)). Damit
prüft das Gate nicht mehr unsere Vorstellung des Formats, sondern eine Datei aus der
Implementierung, gegen die wir konform sein wollen.

Zwei Dinge waren vorher nur Vermutung und sind jetzt belegt:

1. **Der Standard-Save ist zstd-komprimiert**, in mehreren aneinandergehängten Frames. Der Leser
   entpackt sie (`decompress_zstd`, `zstandard` als gepinnte Abhängigkeit) — ohne das hätte
   Sculper keine einzige gewöhnlich gespeicherte Datei dieser Version öffnen können.
2. **`uiFont` steht in der DNA und wird nie geschrieben.** Upstream markiert den Struct mit zwei
   `#`-Zeilen; `dna_parse.cc`: „`# #` markers in the source flag the next struct definition to be
   skipped". Unsere Layout-Referenz führt ihn deshalb als `"serialized": false` mit Begründung.

Der Gegencheck, der die Mühe rechtfertigt: **alle 18 serialisierten Theme-Structs haben in
Blenders SDNA exakt die Größe, die unser gcc-Probe gemessen hat** — `bTheme` 15.576,
`ThemeUI` 1.064, `ThemeSpace` 712, `uiStyle` 232, `ThemeCommon` 152, `uiWidgetColors` 40. Der
Theme-Writer schreibt also nachweislich in die richtigen Offsets, nicht nur in die, die wir
erwartet haben.

## Erzeugen und prüfen

```bash
# Referenz neu erzeugen (braucht einen Interpreter mit bpy, siehe tools/compat/headless/)
/tmp/py313/bin/python3.13 tools/compat/make_reference.py

# Gegen die Referenz prüfen (CI-Gate, braucht kein Blender)
python tools/compat/sdna_hash.py build/bin/sculper.blend --expect sdna/ref-5.2.json

# Tests: die echte Datei lesen, inklusive zstd-Variante
python -m unittest discover -s tools/compat
```

Die Bytes der `.blend` sind **nicht** reproduzierbar (Session-UIDs, Zeitstempel) — der SDNA
schon, und nur der wird verglichen. Genau das behauptet das Referenz-JSON in seinem `meta`-Block,
statt es stillschweigend vorauszusetzen.

Das Referenz-JSON enthaelt **keine** Nutzdaten, nur Strukturmetadaten (Typnamen,
Feldreihenfolge, Feldgroessen). Es ist damit unbedenklich eincheckbar.

**Noch nicht vorhanden:** In Phase 0 gibt es keinen Referenz-Build, daher ist dieses
Verzeichnis leer. Das Fehlen ist ein bewusstes, dokumentiertes M1/M2-Gate und kein Versehen.
