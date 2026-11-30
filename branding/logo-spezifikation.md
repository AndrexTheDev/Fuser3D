# Logo-Spezifikation — Fuser3D

> **Rechtlicher Hinweis:** Das Blender-Logo ist urheberrechtlich geschützt und **nicht** Teil der
> GPL. Diese Spezifikation beschreibt ein **eigenständiges** Zeichen in derselben *Gattung*
> (modernes 3D-Software-Icon), nicht eine Nachbildung. Vor Veröffentlichung: Bewertung durch
> Anwält:in (Gate G1, siehe [`../docs/07-recht-lizenz-marke.md`](../docs/07-recht-lizenz-marke.md)).

---

## 1. Idee

**„Fuse" = Verschmelzung.** Das Zeichen zeigt einen Würfel, der in drei Facetten „zerlegt und
wieder zusammengefügt" ist — als würde Geometrie an einer Kante verschweißt. Der gelbe Punkt an
der Faltkante ist der Verschmelzungsmoment: der Energiepunkt, an dem aus Teilen ein Objekt wird.

Damit erzählt das Logo die Produktgeschichte („3D-Werkzeug, das Dinge zusammenfügt"), ohne ein
bekanntes Zeichen zu zitieren.

## 2. Konstruktion

- **Grundraster:** 128 × 128 Einheiten (Export 1024 px, SVG ohne Rasterbindung).
- **Grundform:** isometrischer Würfel, Kantenlänge 76 E, Mittelpunkt bei (64, 64).
- **Drei Facetten:** Deckfläche (hellster Ton), linke Fläche (Mittelton), rechte Fläche
  (dunkelster Ton). Fugen zwischen den Facetten: 2 E Abstand — die Fugen sind die „Fuse"-Linien.
- **Akzent:** Kreis mit Radius 9 E, Position auf der vorderen Faltkante bei (78, 76), Gelb
  `#FFD447` mit 98 % Deckkraft.
- **Eckenradius** der Facetten: 3 E (soft, aber nicht kindlich).
- **Kein Buchstabe, keine Wortmarke im Icon.** Der Name steht immer separat.

```
        ┌──────────────┐
       ╱╲  Deckfläche  ╱╲
      ╱  ╲            ╱  ╲
     ╱    ╲          ╱    ╲
    ╱______╲________╱______╲
    ╲      ╱        ╲      ╱
     ╲    ╱   ●      ╲    ╱     ● = gelber Energiepunkt
      ╲  ╱  links      ╲  ╱
       ╲╱______________╲╱
```

## 3. Farbe

| Element | Verlauf | Hex |
| --- | --- | --- |
| Deckfläche | `#B6F07E` → `#8FE04C` (diagonal) | Tokens `accent/green-hover` → `accent/green` |
| Linke Fläche | `#6FC437` → `#4E7C33` | `accent/green-press` → `accent/green-dim` |
| Rechte Fläche | `#4E7C33` → `#2C3B36` | `green-dim` → `border/default` |
| Energiepunkt | flach | `#FFD447` |
| Fugen | transparent (Hintergrund scheint durch) | — |

Maximal drei Grüntöne + ein Gelb. Keine weiteren Farben — das Zeichen muss auch in einer
einfarbigen Umgebung funktionieren.

## 4. Varianten und Dateien

| Variante | Datei | Einsatz |
| --- | --- | --- |
| Primär (dunkler Grund) | `logo/fuser3d-mark.svg`, `logo/fuser3d-mark.png` (1024) | Splash, About, Store |
| Auf hellem Grund | `logo/fuser3d-mark-light.svg` | Druck, helle Websites |
| Monochrom | `logo/fuser3d-mark-mono.svg` | Stempel, Fax, Gravur, 1-Farb-Druck |
| App-Icon | `logo/fuser3d-appicon.ico` (16/24/32/48/64/128/256) | `fuser3d.exe`, Installer |
| Wortmarke | `logo/fuser3d-wordmark.svg` | Header, Doku-Titel |

**Mindestgrößen:** Icon 16 × 16 px (dann ohne Energiepunkt, nur Silhouette), Wortmarke 120 px Breite.
**Schutzraum:** mindestens 12,5 % der Icon-Breite rundum, frei von Text und anderen Elementen.

## 5. Wortmarke

„Fuser3D" in **Inter SemiBold**, Laufweite −0,02 em. „Fuser" in `text/primary` (`#E8F2EC`),
„3D" in `accent/green` (`#8FE04C`). Auf hellem Grund: `#0B0F0E` und `#4E7C33`.

## 6. Verbote

1. Nicht drehen, spiegeln, verzerren, mit Schatten versehen.
2. Kein Orange/Blau, kein dreairmiges Motiv, keine Kreisform mit Punkt als Hauptelement —
   das wäre eine unzulässige Annäherung an ein fremdes Zeichen.
3. Nicht auf unruhige Fotohintergründe legen (immer `bg/base` oder `bg/panel`).
4. Nicht mit dem Blender-Logo kombinieren oder in einer Reihe mit ihm zeigen.
5. Nicht als Schriftzeichen tarnen (`F`-förmige Negative in den Facetten).

## 7. Produktionsschritte (verbindlich)

1. **Konzept (erledigt):** KI-generierter Entwurf als Stil-Referenz — kein finales Asset.
2. **Vektor-Neuzeichnung:** Designer:in zeichnet SVG auf 128er-Raster nach dieser Spezifikation.
3. **Prüfung:** Kontrast (Icon auf `bg/base` ≥ 3:1), Verhalten bei 16 px, Monochrom-Test.
4. **Rechte:** Urheberschaft/Freigabe dokumentieren (`provenance/logo.md`), Markenrecherche
   abwarten (G1), erst dann Anmeldung.
5. **Integration:** `tools/theme/gen_icons.py` erzeugt den App-Icon-Satz; Splash-Integration in M1.

## 8. Abnahme-Checkliste

- [ ] Silhouette bei 16 px noch als „gefalteter Kubus" erkennbar
- [ ] Ohne Gelb noch als Marke erkennbar (monochrom)
- [ ] Keine Ähnlichkeit mit bestehenden 3D-Software-Logos (Blender, Maya, 3ds Max, Cinema 4D, Houdini)
- [ ] Kontrast ≥ 3:1 auf `bg/base`
- [ ] SVG ohne eingebettete Raster, ≤ 12 kB
- [ ] Anwaltliche Freigabe (G1)
