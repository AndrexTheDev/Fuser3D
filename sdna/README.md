# SDNA-Referenzdaten

Hier liegt pro Upstream-Version **ein** Referenz-Fingerprint der Datenlayouts:

```
sdna/ref-5.2.json      erzeugt aus dem Referenz-Build von Blender 5.2 LTS (Gate in M2)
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
