# 05 — UI-Design-System: „Sculper Dark"

Einzige sichtbare Abweichung zu Blender: das Erscheinungsbild. Es ist deshalb kein „Theme nebenbei",
sondern ein Design-System mit Tokens, Regeln und automatisierten Prüfungen.

**Grundsatz:** Die *Struktur* der Oberfläche bleibt Blender (gleiche Editoren, gleiche Panels,
gleiche Bedienung). Geändert werden Farbe, Typografie, Abstände, Ikonografie und Details wie
Auswahl-Darstellung.

---

## 1. Marke in einem Satz

> Sculper sieht aus wie ein Werkzeug für Präzisionsarbeit bei Nacht: fast schwarze Flächen,
> grünes Leuchten für „aktiv/hier arbeitest du", gelbes Signal für „achtung/messbar".

Die drei Markenattribute: **ruhig** (keine bunten Flächen), **präzise** (1-px-Linien, klare Kanten),
**wach** (Akzentfarben nur dort, wo Aufmerksamkeit hingehört).

## 2. Farbsystem

### 2.1 Basisebenen (Neutral, grünlich getönt)

| Token | Hex | Verwendung |
| --- | --- | --- |
| `bg/base` | `#0B0F0E` | Fensterhintergrund, 3D-Viewport-Leerraum |
| `bg/panel` | `#111715` | Panels, Header, Sidebars |
| `bg/elevated` | `#17201D` | Popups, Menüs, Dialoge, Tooltips |
| `bg/hover` | `#1E2926` | Hover-Zustand |
| `bg/active` | `#243430` | gedrückt/ausgewählt (Fläche) |
| `border/subtle` | `#1F2B27` | Trennlinien innerhalb eines Panels |
| `border/default` | `#2C3B36` | Panel-Rahmen, Feldrahmen |
| `border/strong` | `#3D514A` | Fokus-nah, Resize-Griffe |

### 2.2 Akzente

| Token | Hex | Bedeutung | Typische Verwendung |
| --- | --- | --- | --- |
| `accent/green` | `#8FE04C` | **primär, aktiv, bestätigend** | aktiver Editor, primärer Button, Selektion im 3D-Viewport, Fortschritt |
| `accent/green-hover` | `#A6EE6B` | Hover auf Grün | Buttons, Links |
| `accent/green-press` | `#6FC437` | gedrückt | Buttons |
| `accent/green-dim` | `#4E7C33` | sekundär grün | Rahmen inaktiver Tabs |
| `accent/yellow` | `#FFD447` | **Sekundär, Achtung, Messung** | aktives Objekt (statt Auswahl), Keyframes, Messwerkzeuge, „geändert"-Marker |
| `accent/amber` | `#F2B23C` | Warnung | Overwrite-Warnung, Budget-Druck |
| `accent/red` | `#FF5F56` | Fehler, destruktiv | Löschen, Fehlermeldungen |
| `accent/teal` | `#43D9C4` | Information, Sekundär-Aktion | Hinweise, „neu"-Badges |

**Semantische Regel (wichtig für Erlernbarkeit):**

- **Grün = wo ich arbeite.** Aktiver Bereich, Auswahl, Bestätigung.
- **Gelb = was ich beachten sollte.** Aktives Objekt, Animation, Messung, ungespeicherte Änderung.
- **Rot/Amber = Gefahr.** Nur für destruktive Aktionen und echte Fehler.

Daraus folgt eine bewusste Abweichung von Blender: **Selektion = grüner Umriss,
aktives Objekt = gelber Umriss** (Blender: orange Umriss + hellerer Punkt). Das ist eine
Verbesserung, weil „ausgewählt" und „aktiv" dann auch farblich unterscheidbar sind — und
weil Gelb/Grün bei Deuteranopie ähnlich wirken, wird zusätzlich die **Linienführung**
unterschieden: Aktiv = durchgezogen + 2 px, Ausgewählt = 1,5 px + leicht gepunktet.

### 2.3 Text

| Token | Hex | Kontrast auf `bg/panel` | Verwendung |
| --- | --- | --- | --- |
| `text/primary` | `#E8F2EC` | ≈ 15:1 | Labels, Werte |
| `text/secondary` | `#A9BDB3` | ≈ 8:1 | Beschreibungen, Einheiten |
| `text/tertiary` | `#7C9188` | ≈ 5:1 | Metadaten |
| `text/disabled` | `#5A6B64` | ≈ 3,2:1 | nur nicht-essenzielle Info |
| `text/on-accent` | `#0B0F0E` | ≈ 11:1 auf `accent/green` | Text auf grünen Flächen |

Alle Text-Tokens erfüllen WCAG AA; Primär- und Sekundärtext erfüllen AAA. `text/disabled` ist
bewusst unter AA und darf **nie** die einzige Informationsquelle sein.

### 2.4 3D-Viewport

| Element | Farbe |
| --- | --- |
| Gitter (minor / major) | `#1A2421` / `#243330` |
| Achsen X / Y / Z | `#E45C5C` / `#7CD35C` / `#5C8CE4` (Blender-kompatibel — räumliche Konventionen werden **nicht** geändert) |
| Wireframe | `#4A5F57` |
| Selection Outline | `accent/green` |
| Active Outline | `accent/yellow` |
| Cursor (3D) | `accent/yellow` + `accent/red` Kreuz |
| Overlay-Text | `text/secondary`, Hintergrund `bg/base` @ 80 % |

**Regel:** Achsenfarben bleiben bei Rot/Grün/Blau. Sie sind eine räumliche Konvention, die
Nutzer:innen aus jedem 3D-Programm kennen; sie zu „branden" wäre ein Usability-Rückschritt.

## 3. Typografie

| Rolle | Schrift | Größe/Gewicht | Einsatz |
| --- | --- | --- | --- |
| UI Default | **Inter** | 12 px / 450 | Panels, Menüs |
| UI Dense | Inter | 11 px / 450 | Node-Header, Outliner-Zeilen |
| UI Comfortable | Inter | 13 px / 450 | Dialoge, Preferences |
| Überschrift | Inter | 16 px / 600 | Dialogtitel, Sektionen |
| Zahl/Monospace | **JetBrains Mono** | 12 px, tabellarische Ziffern | Transform-Werte, Konsole, Statistiken |
| Code | JetBrains Mono | 12 px | Python-Konsole, Texteditor |

Beide Schriften unter SIL OFL — gebündelt, keine Systemabhängigkeit, keine Lizenzkosten.
Zeilenabstand 1,4; `letter-spacing` 0 außer bei Überschriften (−0,01 em).

## 4. Raum, Form, Dichte

- **Raster:** 4-px-Grundraster; erlaubte Werte 2 / 4 / 6 / 8 / 12 / 16 / 24 / 32.
- **Radius:** 4 px für Controls, 6 px für Panels/Popups, 999 px für Pills/Badges.
- **Rahmen:** immer 1 px, nie Schatten außer bei Popups (`0 8px 24px rgba(0,0,0,.55)`).
- **Dichte-Modi:** `compact` (Zeile 20 px), `default` (24 px), `comfortable` (28 px) — als
  Token-Set, nicht als Sonderfälle im Layout-Code.
- **Outliner-Zeile (`compact`):** 20 px hoch, 12 px Einrückung je Ebene (ab `kMaxDepth` = 12
  gedeckelt — sonst verlöre der Name seinen Platz), 9 px Aufklapp-Dreieck, 16 px Icon, 8 px
  Scrollbalken mit 16 px Mindestgriff. Alle Zahlen stehen in `OutlinerStyle`
  (`sculper/shell/editors/outliner_draw.h`) und werden dort geprüft, nicht im Editor verstreut.
- **Panel-Header:** 28 px Höhe, Titel 12 px/600, `text/primary`, Trennlinie `border/subtle`.

## 5. Ikonografie

- Raster 16 px (plus 20/24 für Toolbar/Splash), Strichstärke 1,5 px bei 16 px.
- Zweifarbig: Basis `#C9D8D0`; Akzent nur für Zustand (aktiv = grün, Warnung = gelb).
- Bestehende Blender-Icons bleiben als **Geometrie** erhalten (sie sind Teil der Bedienlogik und
  Wiedererkennbarkeit), werden aber mit Sculper-Palette neu gerendert. Neue Icons nur, wenn ein
  Konzept fehlt.
- Icon-Atlas bleibt im bestehenden Pipeline-Format (`datatoc`), damit kein Code angefasst wird.

## 6. Komponenten-Spezifikation (Auszug)

| Komponente | Spezifikation |
| --- | --- |
| Primärbutton | Fill `accent/green`, Text `text/on-accent`, Radius 4, Höhe 24, Hover `green-hover`, Press `green-press` |
| Sekundärbutton | Fill `bg/active`, Border `border/default`, Text `text/primary` |
| Destruktivbutton | Text `accent/red`, Border `accent/red` @ 40 %; erst bei Hover gefüllt |
| Eingabefeld | Fill `bg/base`, Border `border/default`, Fokus: Border `accent/green` + 2 px Ring @ 45 % |
| Numerisches Feld | JetBrains Mono, rechtsbündig, Drag-Indikator als 3 px `accent/yellow` links |
| Tab (Editor-Header) | Aktiv: Text `text/primary` + 2 px Unterstrich `accent/green`; inaktiv: `text/secondary` |
| Property-Zeile | Label links `text/secondary`, Control rechts; Höhe nach Dichte-Modus |
| Tooltip | `bg/elevated`, Border `border/default`, max. 320 px, 1 Zeile Abstand, `text/primary` |
| Progress | Track `bg/active`, Fill `accent/green`; unbestimmt = laufender Gradient |
| Toast/Hinweis | Info `accent/teal`, Erfolg grün, Warnung amber, Fehler rot — jeweils 3 px linke Kante |
| Node | Kopf 22 px, Fill nach Kategorie (gedämpft), Auswahl = 2 px `accent/green`, Aktiv = `accent/yellow` |

### 6.1 Update-Panel

Der Update-Hinweis ist eine **eigene Fläche**, kein Dialog über der Arbeit: er lebt in der Statusleiste,
klappt bei Bedarf auf und verschwindet, wenn er nichts zu sagen hat. Die Zustände und was jeder zeigen
darf, stehen in `sculper/app/update_surface.h` und sind als Text geprüft (`test_update_surface`) — das
Zeichnen liest nur `line()`:

| Zustand | Kopfzeile | Aktionen |
| --- | --- | --- |
| idle | „No update check yet (stable)" | — |
| checking | „Checking the stable channel for updates…" | — |
| up to date | „Sculper 0.9.0 is up to date" | — |
| available | „Sculper 0.9.0 is available" + Größe, bei Patch die Ersparnis | Download, Diese Version überspringen |
| downloading | Fortschritt in MB von MB und Prozent | Abbrechen |
| ready | „… is ready to install on restart" + „signature verified" | Installieren und neu starten, Später |
| installing | „… will be installed when Sculper restarts" | — |
| failed | „The update failed: \<Grund\>" + ein Satz Detail | Erneut versuchen (bzw. Erneut prüfen), Später |

Der Fortschritt benutzt die Progress-Spezifikation oben (Track `bg/active`, Fill `accent/green`), der
Fehler die Fehlerfarbe der Toast-Regel, und die Patch-Ersparnis steht als Zahl daneben statt als Satz:
„2.0 MB instead of 93.0 MB (91.0 MB saved)" ist in einem Blick lesbar, „ein Bruchteil" nicht.

**Node-Farben** bleiben funktional (jede Node-Kategorie hat eine eigene, gedämpfte Farbe), weil sie
Orientierung geben. Sie werden lediglich in Sättigung/Helligkeit an die dunkle Basis angepasst
(max. 55 % Sättigung, L 45–60 %), damit die Akzentfarben die einzigen „lauten" Töne bleiben.

## 7. Bewegung

| Interaktion | Dauer | Kurve |
| --- | --- | --- |
| Panel auf/zu | 140 ms | ease-out |
| Menü/Popup | 90 ms | ease-out |
| Theme-Wechsel | 0 ms (sofort) | — |
| 3D-Viewport | keine Animation | — |

`reduce_motion`-Setting (Systemeinstellung wird respektiert) deaktiviert alle Übergänge.

## 8. Barrierefreiheit

1. **Kontrast:** Text ≥ 4,5:1, UI-Grenzen ≥ 3:1 (geprüft, siehe §2.3).
2. **Nicht nur Farbe:** Zustände immer zusätzlich durch Form/Linie/Icon unterscheidbar
   (aktiv vs. ausgewählt, Fehler vs. Warnung).
3. **Fokus sichtbar:** 2-px-Ring, nie entfernt; vollständige Tastaturbedienung aller Dialoge.
4. **Skalierung:** UI-Skalierung 100–250 % ohne Layoutbruch (Tokens sind skalenrelativ). Das
   Neu-Layout der Editoren rechnet aus dem logischen Rechteck und nie aus den letzten Pixeln
   (`sculper/shell/editors/reflow_draw.h`): ein Ausflug 100 → 250 → 100 % landet exakt auf dem
   Ausgangsbild, `Toolbar + Inhalt + Seitenleiste` ergibt die Außenbreite ohne Naht, und eine
   Haarlinie von 0,4 Einheiten bleibt bei 100 % ein Pixel statt zu verschwinden.
5. **Farbsehschwäche:** Grün/Gelb-Paar wird durch Helligkeit (Grün L≈78, Gelb L≈86) **und**
   Struktur unterschieden; zusätzlich `high_contrast`-Variante der Tokens.
6. **Screenreader:** UI-Automation-Bridge als M7-Ziel (Blender hat keine; Sculper kann hier
   vorangehen, ohne Parität zu brechen, weil es additiv ist).

## 9. Umsetzung: von Tokens zu Pixeln

```
branding/theme/tokens.json          ← single source of truth (Farben, Raum, Typo, Dichte)
        │
        ├─► tools/theme/gen_theme.py  → include/sculper/theme_tokens.h        (C++-Konstanten)   [fertig]
        │                             → branding/theme/dist/sculper-theme.json (Rollen aufgelöst) [fertig]
        ├─► map_btheme.py             → include/sculper/btheme_assignments.h   (Token → bTheme-Feld)
        ├─► (M1) btheme → XML         → release/datafiles/sculper_theme.xml   (Loader-Namen prüfen)
        ├─► (M1) gen_icons.py         → Icon-Atlas (SVG-Recolor + datatoc)
        └─► docs/05-ui-design-system.md (diese Doku)
```

Der Generator prüft Vollständigkeit in beide Richtungen: jeder Farb-Token muss von mindestens
einer semantischen Rolle konsumiert werden, und jede Rolle muss auf einen existierenden Token
zeigen. Beides bricht den Build — tote Tokens und Tippfehler sind damit keine Stilfrage.

Die bTheme-Felder werden **nicht geraten**, sondern geparst: `tools/theme/extract_btheme.py` liest
die im Repo gepinnte Upstream-Definition `sdna/upstream/DNA_theme_types.h` (Blender `v5.2.5`) und
erzeugt `sdna/btheme-5.2.json` — 19 Strukturen, 3.564 Blattfelder, davon **3.251 Farbfelder**.
`tools/theme/map_btheme.py` bildet Tokens auf eine kuratierte Teilmenge dieser Felder ab, prüft
jeden Pfad gegen diesen Katalog und emittiert `include/sculper/btheme_assignments.h`.

Aktuell abgedeckt: **194 Felder (6,0 %)**, davon `tui` 121 von 194 (62 %), `space_view3d` 17,
`space_outliner` 10, `space_node` 10. Nicht abgebildete Felder erben Blenders Upstream-Standard —
bewusst: für Editoren ohne eigenes visuelles Konzept wäre ein „irgendwie passender" Wert schlechter
als der getestete Standard. Die Abdeckung ist als Bericht abrufbar
(`python tools/theme/map_btheme.py --report`) und kann nicht unbemerkt sinken: 31 Felder sind als
`required` markiert.

Was weiterhin offen ist: **wie die Theme-XML die Felder benennt.** Der Parser liefert die
C-Struktur, nicht das XML-Schema des Loaders; das braucht den Referenz-Build in M1
([tools/theme/README.md](../tools/theme/README.md)).

Regeln:

- **Keine Literalfarben im Code.** Ein Lint-Job verbietet `0xRRGGBB` in `sculper/shell/**`.
- **Theme-Wechsel zur Laufzeit** ist ein Neuladen der Token-Tabelle — kein Neustart.
- **Kompatibilitätskern-Theme:** Blenders `bTheme` (DNA) wird vollständig aus den Tokens befüllt
  (Mapping-Tabelle wird in M1 automatisch aus den `bTheme`-Feldern generiert:
  `tools/theme/map_btheme.py`). Damit sieht auch der geerbte UI-Code sofort „Sculper" aus, bevor
  die Shell fertig ist — der Rebranding-Effekt tritt in M1 ein, nicht erst in M6.

## 10. Qualitätssicherung der Optik

| Prüfung | Methode | Gate |
| --- | --- | --- |
| Kontrast | automatisch über Tokens (WCAG-Rechner in CI) | jeder Commit |
| Layout-Bruch | Golden-Images aller Editoren bei 100/150/200 % Skalierung; die Rechtecke selbst
prüfen `test_editor_layout` (511 Checks), `test_outliner` (2.773 Checks), `test_properties`
(4.050 Checks), `test_viewport` (680 Checks — Overlays über einem Bild, nicht an seiner Stelle),
`test_nodes` (4.936 Checks — eine Kamera, deren Umkehrung mitgeprüft wird), `test_timeline`
(2.740 Checks — Frame und Pixel als Projektion und Umkehrung), `test_raster`
(915 Checks, bis zur Deckung eines Buchstabens) `test_ttf_font` (248 Checks, bis zum Pixel,
der im Atlas an der versprochenen Stelle liegt) und `test_sdf` (1.365 Checks, bis zur Distanz in
Pixeln) ohne Bild | M6+, SSIM ≥ 0,99 |
| Farbkonsistenz | Lint: keine Literalfarben | jeder Commit |
| Bedienbarkeit | 10-Aufgaben-Usability-Test mit 5 Blender-Nutzer:innen | vor v1.0 |
| Parität | Tastenkürzel-Diff gegen Referenz-Blender (automatisch) | jeder Commit |

Der letzte Punkt ist entscheidend: Ein Theme darf die **Struktur** nicht verschieben. Wenn ein
Golden-Image sich ändert, obwohl nur Farben geändert wurden, ist das ein Layout-Bug — und der Test
schlägt fehl.
