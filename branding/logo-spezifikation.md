# Logo-Spezifikation — Sculper

> **Rechtlicher Hinweis:** Das Blender-Logo ist urheberrechtlich geschützt und **nicht** Teil der
> GPL. Diese Spezifikation beschreibt ein **eigenständiges** Zeichen in derselben *Gattung*
> (modernes 3D-Software-Icon), nicht eine Nachbildung. Vor Veröffentlichung: Bewertung durch
> Anwält:in (Gate G1, siehe [`../docs/07-recht-lizenz-marke.md`](../docs/07-recht-lizenz-marke.md)).

---

## 1. Idee

**Sculper = der Meißel.** Das Zeichen zeigt einen Steinblock, aus dem ein Stück geschlagen ist:
eine Fase an der oberen rechten Kante. Die neue Fläche ist grün — frisch bearbeitet, „hier
arbeite ich". Der Block selbst bleibt dunkler Stein. Der gelbe Punkt sitzt auf der Schlaglinie,
dort wo die Fase die Deckfläche trifft: der Moment des Kontakts.

Damit erzählt das Zeichen die Produktgeschichte („3D-Werkzeug, das Form aus Material schlägt")
und bleibt bei 16 px lesbar, weil die Silhouette der eines Würfels entspricht — dem vertrautesten
Objekt der 3D-Welt — und nicht einer Komposition aus vielen Details.

## 2. Konstruktion

**Eine Geometrie-Quelle:** [`tools/branding/render_logo.py`](../tools/branding/render_logo.py).
SVG, PNG und ICO entstehen daraus; `--check` schlägt fehl, wenn ein eingechecktes Artefakt vom
Generator abweicht. Es gibt keine handgezeichnete Datei, die abdriften könnte.

| Parameter | Wert |
| --- | --- |
| Canvas | 512 × 512 (`viewBox="0 0 512 512"`), Mark füllt 88 % (Rand 6 % je Seite) |
| Projektion | isometrisch, 30°-Achsen (`cos30`, `sin30`), Blickrichtung (1,1,1) |
| Grundkörper | Würfel, Kantenlänge 1,0 in Modellkoordinaten |
| Schlag | 45°-Fase, Ebene `x + z = 1,78` — entfernt die obere rechte Kante |
| Sichtbare Flächen | Deckfläche, linke Fläche, rechte Fläche, **Fase** (grün) |
| Malreihenfolge | nach `x+y+z` des Flächenschwerpunkts, hinten → vorn (automatisch) |
| Kontaktpunkt | auf der Fase, leicht innerhalb des Bands `(0,88 | 0,5 | 0,90)`, Kreis r = 4,2 % der Breite |
| Kanten | scharf, keine Rundungen |

**Warum der Punkt im Band liegt und nicht auf der Kante:** Ein Punkt auf der Schlaglinie
verschwindet in der Monochrom-Fassung zur Hälfte — schwarz auf schwarz. Im Band ist er von der
Schnittfläche umgeben und funktioniert in beiden Fassungen.

**Warum Fase statt „drei Schnitte":** Der frühe Entwurf sah drei Facetten mit Fugen vor. Beim
Test bei 16 px verschwanden die Fugen zu Matsch. Eine einzige breite Fase erzeugt genau **zwei**
Werte (Stein, Grün) plus einen Punkt — das überlebt jede Größe.

**Warum flache Farben statt Verläufe:** Verläufe sind bei 16–24 px nicht mehr unterscheidbar und
lassen sich vom Rasterpfad (ImageMagick-Primitive) nicht identisch erzeugt werden. Flache
Token-Farben halten Vektor und Raster deckungsgleich — das ist die Bedingung dafür, dass
`--check` überhaupt sinnvoll ist.

**Warum scharfe Kanten statt 3 E Radius:** Sub-Pixel-Rundungen erzeugen bei 16 px Halbbilder;
scharfe Kanten bleiben knackig. Die Rundung übernimmt erst die Kachel (App-Icon, 22 % Radius).

## 3. Farbe

Alle Werte kommen aus [`theme/tokens.json`](theme/tokens.json) — der Generator liest sie, es gibt
keine Hex-Literale im Zeichencode (ein Test erzwingt das).

| Element | Token | Hex | Kontrast auf `bg/base` |
| --- | --- | --- | --- |
| Deckfläche | `border/strong` | `#3D514A` | 2,27 : 1 |
| Linke Fläche | `bg/hover` | `#1E2926` | 1,29 : 1 |
| Rechte Fläche | `border/default` | `#2C3B36` | 1,64 : 1 |
| **Fase (Schnitt)** | `accent/green-press` | `#6FC437` | **8,84 : 1** |
| **Kontaktpunkt** | `accent/yellow` | `#FFD447` | **13,56 : 1** |
| Block bei ≤ 32 px | `accent/green-dim` | `#4E7C33` | **3,91 : 1** |
| Fase bei ≤ 32 px | `accent/green` | `#8FE04C` | **11,88 : 1** |

Die Steinflächen sind bewusst kontrastarm (Identität: dunkler Block auf dunklem Grund). Die
**informierenden** Teile — Fase, Punkt, Kleinformat-Block — liegen über 3 : 1; das ist als Test
kodiert (`ContrastTest`), also keine Absichtserklärung, sondern eine Prüfung.

## 4. Varianten und Dateien

| Variante | Datei | Zustand |
| --- | --- | --- |
| Primär, transparent | `logo/sculper-mark.svg` (Vektor) | **erzeugt** |
| Primär, transparent | `logo/sculper-mark.png` (512 × 512) | **erzeugt** |
| App-Icon mit Kachel | `logo/sculper-appicon.ico` (16/24/32/48/64/128/256 px) | **erzeugt** |
| Monochrom (1 Farbe) | `logo/sculper-mark-mono.svg`, `logo/sculper-mark-mono.png` | **erzeugt** |
| Auf hellem Grund (Vollfarbe) | `logo/sculper-mark-light.svg` | offen |
| Wortmarke | `logo/sculper-wordmark.svg` | offen (§5) |

**Monochrom-Regel (kodiert):** eine Tinte — der dunkelste Token-Wert (`bg/base`) — plus eine
45-%-Deckkraft derselben Tinte für die Fase. Kein zweiter Farbton, damit ein Einfarben-Druck
(Stempel, Gravur, Prägung) exakt reproduzierbar ist. Die Geometrie ist identisch zur farbigen
Fassung (Test `MonoVariantTest`): gleiche Polygone, gleiche Punkte, nur andere Füllungen.

**Kleinformat-Regel (kodiert):** unter 40 px zeichnet der Generator eine vereinfachte Fassung —
Block als *eine* grüne Silhouette (konvexe Hülle des Festkörpers), Fase als heller Streifen,
Punkt etwas größer (8,5 % statt 4,2 %), Kachelrand 9 % statt 12 %. Die drei Steintöne entfallen,
weil sie bei 16 px zu einer Fläche verschmelzen.

**Schutzraum:** 12,5 % der Breite rundum. **Mindestgröße:** 16 px; darunter nur die
Silhouette ohne Punkt.

## 5. Wortmarke

```
Sculper      "Sculp" in text/primary (#E8F2EC), "er" in accent/green (#8FE04C)
```

| Parameter | Wert |
| --- | --- |
| Schrift | Inter SemiBold (SIL OFL 1.1), Umrisslinien einmalig extrahiert |
| Dateien | `wordmark/sculper-wordmark.svg`, `.png` (1600 px breit) |
| Glyphendaten | `wordmark/glyphs.json` — 7 Glyphen, Fortschritte, Bounding-Boxen, Herkunft + SHA-256 |
| Laufweite | −0,02 em |
| Split | nach 5 Zeichen: „Sculp" / „er" |
| Rand | 40 Einheiten (4 % einer Em) optischer Abstand, im Asset enthalten |

**Warum Umrisse und kein `<text>`:** Ein Logo muss auf einem Rechner identisch aussehen, der die
Schrift nie hatte. Live-Text im Logo ist ein Versprechen, das eine Archivdatei nicht halten kann —
und ein Font-Fehlen sieht aus wie ein Layout-Fehler, nicht wie ein fehlender Font.

**Warum eine separate Extraktion:** Schriften zu lesen braucht `fontTools` + `skia-pathops`;
das SVG zu bauen braucht nichts. `tools/branding/extract_wordmark_glyphs.py` läuft einmal (und
wieder nur bei Schriftwechsel); sein Ergebnis wird mit Herkunft (Paket, Version, Datei, SHA-256,
Lizenz) eingecheckt. `render_wordmark.py` und damit das CI-Gate bleiben abhängigkeitsfrei.

**Ein Fehler, den die Normalisierung behoben hat:** Inter speichert die Innenräume („Gegenzüge")
als Teil einer einzigen, sich selbst berührenden Kontur — das „e" ist ein 40-Punkte-Pfad mit einer
Nullbreite-Brücke. Vektor-Renderer mit Nonzero-Winding zeigen das Loch, ein Rasterizer mit
Even-Odd füllt den Innenraum und malt einen Balken quer durch den Buchstaben. `pathops.simplify`
trennt die Konturen mit korrekter Wicklung, seither sind Vektor und Raster deckungsgleich
(Test `GlyphDataTest.test_counters_are_separate_subpaths`).

**Lizenz:** Inter steht unter SIL OFL 1.1; das Einbetten von Umrissen in ein Logo ist erlaubt.
Der Lizenztext liegt als `licenses/OFL-1.1-Inter.txt` bei und wird von
`tools/legal/check_licenses.py` byte-genau geprüft.

## 6. Verbote

1. Nicht drehen, spiegeln, verzerren, mit Schatten oder Glow versehen.
2. Kein Orange/Blau, kein dreairmiges Motiv, keine Kreisform mit Punkt als Hauptelement —
   das wäre eine unzulässige Annäherung an ein fremdes Zeichen.
3. Nicht auf unruhige Fotohintergründe legen (immer `bg/base` oder `bg/panel`).
4. Nicht mit dem Blender-Logo kombinieren oder in einer Reihe mit ihm zeigen.
5. Nicht als Schriftzeichen tarnen (`F`-förmige Negative in den Flächen).
6. Nicht die Fase auf die Deckfläche legen oder den Punkt von der Schlaglinie lösen.

## 7. Produktionsschritte

1. ~~Konzept~~ — erledigt (Phase 0, KI-Entwurf als Stilreferenz).
2. ~~Vektorzeichnung~~ — erledigt, aber **generativ**: Geometrie in `render_logo.py`, nicht von
   Hand. Begründung: drei Ausgabeformate × sieben Icon-Größen lassen sich sonst nicht
   konsistent halten.
3. **Prüfung** — automatisiert: Kontrast (≥ 3 : 1 für informative Teile), 16-px-Lesbarkeit
   (Sichtprüfung der ICO-Frames), SVG ohne Raster/Filter/Text, Determinismus, `--check` im CI.
4. **Rechte** — Urheberschaft/Freigabe dokumentieren (`provenance/logo.md`), Markenrecherche
   abwarten (G1), erst dann Anmeldung.
5. **Integration** — Splash/About in M1; `gen_icons.py` wird nicht benötigt, `render_logo.py`
   erzeugt den kompletten Satz.

## 8. Abnahme-Checkliste

- [x] Silhouette bei 16 px noch als Block erkennbar (vereinfachte Fassung, geprüft an den
      ICO-Frames 16/24/32)
- [x] Kontrast ≥ 3 : 1 für informative Teile (Test `ContrastTest`)
- [x] SVG ohne eingebettete Raster, ohne Filter, ohne Text (Test `SvgTest`)
- [x] Vektor und Raster aus einer Quelle (`render_logo.py --check` im CI)
- [x] Ohne Gelb noch als Marke erkennbar (Monochrom-Fassung erzeugt und geprüft)
- [ ] Keine Ähnlichkeit mit bestehenden 3D-Software-Logos (Blender, Maya, 3ds Max, C4D, Houdini)
- [ ] Anwaltliche Freigabe (G1)
