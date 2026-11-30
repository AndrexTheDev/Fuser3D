# SDNA-Referenzdaten

Hier liegt pro Upstream-Version **ein** Referenz-Fingerprint der Datenlayouts:

```
sdna/ref-5.2.json               Fingerprint, erzeugt aus einem Referenz-Build (Gate in M2, offen)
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

## Was noch aus einem echten Build kommen muss

`sdna/ref-5.2.json` braucht einen echten `.blend`-Container. Das Layout der Theme-Strukturen
ist ohne Build messbar (siehe oben), und der Container ist gegen format-genaue Fixtures getestet —
aber eine von Blender selbst geschriebene Datei fehlt. Die Fehlerklasse, die nur sie zeigt, ist
die Interaktion echter Daten mit echter Länge (mehr als 2 GB Blöcke, abgeschnittene Dateien,
Thumbnails): dafür muss jemand einmal Blender starten. Der Parser dafür steht bereits
([`../tools/compat/sdna_hash.py`](../tools/compat/sdna_hash.py), `read_blend()`), es fehlt nur die
Datei. Ein selbstgebauter `.blend` wäre als Referenz wertlos: Er würde nur beweisen, dass unser
eigener Parser zu unserem eigenen Schreiber passt.

## Erzeugen (M2, auf dem Referenz-Build)

```bash
# 1) Referenz-Blender bauen (gepinnt auf den 5.2-LTS-Tag) und eine Datei speichern
blender --background --factory-startup --python-expr "import bpy; bpy.ops.wm.save_as_mainfile(filepath='ref.blend')"

# 2) Fingerprint erzeugen
python tools/compat/sdna_hash.py ref.blend --dump sdna/ref-5.2.json

# 3) Sculper dagegen pruefen (CI-Gate)
python tools/compat/sdna_hash.py build/bin/sculper.blend --expect sdna/ref-5.2.json
```

Das Referenz-JSON enthaelt **keine** Nutzdaten, nur Strukturmetadaten (Typnamen,
Feldreihenfolge, Feldgroessen). Es ist damit unbedenklich eincheckbar.

**Noch nicht vorhanden:** In Phase 0 gibt es keinen Referenz-Build, daher ist dieses
Verzeichnis leer. Das Fehlen ist ein bewusstes, dokumentiertes M1/M2-Gate und kein Versehen.
