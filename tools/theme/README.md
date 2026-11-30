# Theme-Pipeline

Vier Schichten, vier Werkzeuge, eine Quelle.

```
branding/theme/tokens.json                  ← Wahrheit (Farben, Raum, Typo, Dichte)
        │
        ├─ gen_theme.py         → include/sculper/theme_tokens.h          (C++-Konstanten)
        │                       → branding/theme/dist/sculper-theme.json   (Rollen aufgelöst)
        │
sdna/upstream/DNA_theme_types.h             ← gepinnte Upstream-Wahrheit für bTheme-Felder
        │
        ├─ extract_btheme.py    → sdna/btheme-5.2.json    (19 Strukturen, 3.564 Felder, 3.251 Farben)
        │
branding/theme/btheme-map.json              ← kuratierte Abbildung Token → Feld
        │
        └─ map_btheme.py        → include/sculper/btheme_assignments.h     (194 Felder, geprüft)
```

## Warum die Feldnamen geparst statt geraten werden

Blenders Theme ist eine DNA-Struktur (`bTheme`) mit Tausenden Feldern
(`tui.wcol_regular.outline`, `space_view3d.wire`, `common.anim.playhead`, …). Ein geratener Name
sieht im XML gültig aus, lädt ohne Fehler und färbt nichts — das ist schlimmer als eine fehlende
Datei, weil es wie Fortschritt aussieht.

Deshalb kommt die Feldliste aus der Definition, die der Renderer selbst kompiliert:
`sdna/upstream/DNA_theme_types.h`, byte-gepinnt auf Blender `v5.2.5`
(`5f2fd03c…`, Blob `db33b928…`, SHA-256 im [Manifest](../../sdna/upstream/manifest.json)).
`extract_btheme.py` parst daraus jede Struktur, jedes Feld, Typ, Array-Größe und Art (Farbe,
Float, Int, String, Struktur, Padding, Pointer). Was der Parser nicht versteht, **bricht ab** —
ein stillschweigend übergangenes Feld wäre eine Farbe, die nie gesetzt wird.

## Was noch nicht bewiesen ist

Der Parser liefert die **C-Struktur**, nicht das **XML-Schema des Theme-Loaders**. Die Abbildung
Feldpfad → XML-Element/Attribut braucht den Referenz-Build (M1):

```bash
blender --background --python tools/theme/export_btheme_fields.py -- /tmp/fields.json
```

Bis dahin gilt: Feldnamen sind gesichert, XML-Namen nicht.

## Befehle

```bash
python tools/theme/extract_btheme.py            # sdna/btheme-5.2.json neu erzeugen
python tools/theme/extract_btheme.py --report   # Inventar: Felder je Struktur
python tools/theme/extract_btheme.py --check    # CI: Katalog == gepinnte DNA?

python tools/theme/map_btheme.py                # btheme_assignments.h neu erzeugen
python tools/theme/map_btheme.py --report       # Abdeckung je Struktur
python tools/theme/map_btheme.py --check        # CI: Pfade gültig, required vollständig, Header aktuell?
```

Der Build kompiliert den erzeugten Header zusätzlich als C++ (`sculper/tests/test_btheme_assignments.cc`):
Ein Generator, der gültig aussehenden Text produziert, ist noch kein Beweis, dass der Text baut.

## Abdeckung (Stand M1-Vorbereitung)

194 von 3.251 Farbfeldern (6,0 %). Schwerpunkt: `tui` 62 %, `space_view3d` 10 %,
`space_outliner` und `space_node` je 6 %. Nicht abgebildete Felder erben den Upstream-Standard;
für Editoren ohne eigenes visuelles Konzept ist der getestete Standard besser als ein beliebiger
Wert. 31 Felder sind als `required` markiert, damit die Abdeckung nicht unbemerkt sinken kann.
