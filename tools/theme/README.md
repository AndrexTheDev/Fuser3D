# Theme-Pipeline

Zwei Schichten, zwei Werkzeuge, eine Quelle.

```
branding/theme/tokens.json            ← Wahrheit (Farben, Raum, Typo, Dichte)
        │
        ├─ tools/theme/gen_theme.py   → include/sculper/theme_tokens.h        (C++-Konstanten)
        │                             → branding/theme/dist/sculper-theme.json (Rollen aufgelöst)
        │
        └─ (M1) tools/theme/map_btheme.py → release/datafiles/sculper_theme.xml (Blender-bTheme)
```

## Warum die bTheme-Datei **nicht** hier erzeugt wird

Blenders Theme ist eine DNA-Struktur (`bTheme`) mit mehreren hundert Feldern
(`wcol_regular`, `wcol_list_item`, `tv3d.sel`, …). Die Feldnamen und die XML-Verschachtelung
lassen sich zwar raten — ein geratenes XML sieht aber gültig aus, lädt ohne Fehler und färbt
nichts. Das ist schlimmer als eine fehlende Datei, weil es wie Fortschritt aussieht.

Deshalb ist die Reihenfolge:

1. Referenz-Blender 5.2 LTS bauen (M1).
2. Ein Theme exportieren (Preferences → Themes → Save) und die Feldnamen extrahieren:

   ```bash
   blender --background --python tools/theme/export_btheme_fields.py -- /tmp/fields.json
   ```

3. `tools/theme/map_btheme.py` erzeugt daraus die Mapping-Tabelle Rolle → `bTheme`-Feldpfad.
   Alles, was sich nicht eindeutig zuordnen lässt, bleibt unmapped und wird **gemeldet**, nicht
   geraten.
4. Erst dann wird `sculper_theme.xml` generiert und per Golden-Image geprüft.

Bis dahin gilt: die C++-Konstanten sind die Wahrheit für die neue Shell; der geerbte UI-Code
behält Blenders Standard-Theme (dunkel), bis M1 den bTheme-Pfad liefert. Das ist eine bewusste
Reihenfolge, kein vergessener Schritt — er steht als Aufgabe in `docs/08-roadmap.md` (M1).

## Befehle

```bash
python tools/theme/gen_theme.py            # Artefakte schreiben
python tools/theme/gen_theme.py --check    # CI-Gate: Artefakte == Tokens?
python tools/theme/gen_theme.py --stdout   # zum Debuggen
python -m unittest discover -s tools/theme -v
```

## Regeln

1. **Keine Literalfarben im Code.** Ein Kopf ohne Token ist ein Bug.
2. **Jeder Farb-Token muss von mindestens einer Rolle konsumiert werden** — sonst bricht der
   Generator ab (`unused token`). Das verhindert tote Tokens und vergessene Zuordnungen.
3. **Jede Rolle muss auf einen existierenden Token zeigen** — Tippfehler brechen den Build.
4. **Generierte Dateien werden eingecheckt.** `--check` vergleicht sie mit den Tokens, damit
   niemand „schnell mal" eine Farbe im Header ändert.
5. **Kontrast ist Teil der Tokens** (`tokens.json → meta.wcag`). Wer eine Farbe ändert, aktualisiert
   die Werte und lässt sie von `tools/theme/check_contrast.py` (M1) nachrechnen.
