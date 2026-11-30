# SDNA-Referenzdaten

Hier liegt pro Upstream-Version **ein** Referenz-Fingerprint der Datenlayouts:

```
sdna/ref-5.2.json      erzeugt aus dem Referenz-Build von Blender 5.2 LTS (Gate in M2)
sdna/btheme-5.2.json   Theme-Feldkatalog, generiert aus der gepinnten Upstream-DNA (siehe unten)
sdna/upstream/         gepinnte Upstream-Header + Manifest (Herkunft, Commit, SHA-256)
```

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
