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

## Die Bytes (`write_btheme.py`)

Der Feldkatalog sagt, *welche* Felder es gibt; das gemessene Layout
(`sdna/layout-theme-5.2.5-lp64.json`) sagt, *wo* sie liegen; `write_btheme.py` schreibt die
Farben dorthin:

```bash
python tools/theme/write_btheme.py            # btheme.bin + btheme.json neu erzeugen
python tools/theme/write_btheme.py --check    # CI: Bytes == Generator, Manifest == Generator
python tools/theme/write_btheme.py --verify   # Bytes zurücklesen und mit den Tokens vergleichen
python tools/theme/write_btheme.py --report   # Offset-Tabelle
```

```
Sculper Dark  sizeof(bTheme) = 15576
  +    16  name                        Sculper Dark
  +  1104  tui.wcol_regular.outline    #2c3b36ff
  +  2018  tui.editor_border           #3d514aff
  +  2312  common.curves.handle_free   #ffd447ff
  ...
  zero bytes left: 0
```

Das Ergebnis liegt in `branding/theme/dist/btheme.bin` (exakt `sizeof(bTheme)`) mit einem
Manifest daneben, das Layout-Hash, Mapping-Hash und jeden Offset festhält. `--verify` liest die
Bytes **über die Offsets** zurück und vergleicht mit den Tokens — also so, wie ein Leser sie
sieht, nicht so, wie der Schreiber sie gemeint hat.

Was bewusst fehlt: der `.blend`-Container (Header, `BHead64`-Kette, `DNA1`). Er ist nur gegen
eine echte Datei prüfbar; ein Container aus unserem eigenen Schreiber würde nur beweisen, dass
unser Leser unseren Schreiber versteht. Die Nutzlast ist der Teil, der heute byteweise
überprüfbar ist.

## Die Brücke nach C++ (`gen_offsets.py`)

Damit die C++-Seite dieselben Zahlen benutzt wie der Python-Schreiber, werden sie generiert —
und zwar mit Beweis:

```bash
python tools/theme/gen_offsets.py          # beide Header neu erzeugen
python tools/theme/gen_offsets.py --check  # CI: Header == Generator
```

| Datei | Inhalt |
| --- | --- |
| `include/sculper/btheme_offsets.h` | `kOffsetTuiEditorBorder = 2018` … 194 Konstanten + `kSizeofBTheme` |
| `include/sculper/btheme_offsets_check.h` | 195 `static_assert`s gegen `offsetof()` auf Blender-Headern |

Der zweite Header ist der eigentliche Punkt: Er wird von `sculper/tests/test_btheme_offsets.cc`
inkludiert, und wenn das gemessene Layout und Blenders eigene Strukturen auseinanderlaufen,
**bricht der Build**. Ein falscher Offset kann so nicht in ein Release wandern — nicht als
Warnung, die man überliest, sondern als Compilerfehler mit dem Feldpfad als Meldung.

```cpp
static_assert(offsetof(blender::bTheme, tui) + offsetof(blender::ThemeUI, wcol_regular) +
                  offsetof(blender::uiWidgetColors, outline) ==
              sculper::theme::offsets::kOffsetTuiWcolRegularOutline,
              "tui.wcol_regular.outline");
```

(Blender wickelt seine DNA-Header für C++ in `namespace blender` — die Prüfungen qualifizieren
die Typen deshalb aus.)

## Zwei Schreiber, ein Byte-Ergebnis

`write_btheme.py` erzeugt die Referenzdatei; `sculper/core/btheme_writer.cc` erzeugt dieselben
Bytes zur Laufzeit in der Anwendung. `test_btheme_writer.cc` vergleicht beide **byteweise** —
15.576 Bytes, 194 Felder, keine Abweichung erlaubt:

```
theme writer: 1372 checks, 194 fields, 15576 bytes identical to the reference
```

Der Weg dorthin ist die generierte Pfad→Offset-Tabelle (`kBThemeFields` + `offset_of()`), damit
der Writer die C-Strukturen nicht kennen muss: Er läuft die Zuweisungstabelle (Pfad + RGBA)
durch und setzt jede Farbe an ihren gemessenen Offset. Alles außerhalb der 194 Farben und des
Namensfelds bleibt null — nicht aus Zufall, sondern weil der Puffer vorher genullt wird und ein
Test zählt, wie viele Bytes außerhalb der Felder ungleich null sind (Antwort: null).

## Abdeckung (Stand M1-Vorbereitung)

194 von 3.251 Farbfeldern (6,0 %). Schwerpunkt: `tui` 62 %, `space_view3d` 10 %,
`space_outliner` und `space_node` je 6 %. Nicht abgebildete Felder erben den Upstream-Standard;
für Editoren ohne eigenes visuelles Konzept ist der getestete Standard besser als ein beliebiger
Wert. 31 Felder sind als `required` markiert, damit die Abdeckung nicht unbemerkt sinken kann.
