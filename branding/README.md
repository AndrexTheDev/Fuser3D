# Branding

| Datei | Inhalt |
| --- | --- |
| `logo-konzept.png` | Früher Entwurf (Konzept, KI-generiert) — nur noch Stil-Referenz |
| `logo/sculper-mark.svg` | **Finales Zeichen**, generiert aus `tools/branding/render_logo.py` |
| `logo/sculper-mark.png` | 512 × 512, transparenter Grund — aus derselben Geometrie gerendert |
| `logo/sculper-mark-mono.svg`, `.png` | Ein-Tinten-Fassung für Druck, Stempel, Gravur |
| `wordmark/sculper-wordmark.svg`, `.png` | Wortmarke „Sculp" + „er" als Inter-Umrisse |
| `wordmark/glyphs.json` | gepinnte Glyphendaten (Herkunft, SHA-256, OFL) |
| `logo/sculper-appicon.ico` | App-Icon-Satz 16–256 px, inkl. vereinfachter Kleinformat-Fassung |
| [`logo-spezifikation.md`](logo-spezifikation.md) | Geometrie, Farben, Schutzraum, Varianten, Verbote, Rechtliches |
| [`theme/tokens.json`](theme/tokens.json) | Design-Tokens (single source of truth) |

## Kurzfassung

**Marke:** Sculper — dunkle Präzisionswerkzeug-Ästhetik mit **grünem** Aktiv-Akzent und
**gelbem** Signal-Akzent.

**Logo-Idee:** Ein dunkler Steinblock mit einer geschlagenen Fase an der oberen rechten Kante.
Die frische Fläche ist grün, der Block bleibt Stein, der gelbe Punkt auf der Schlaglinie ist der
Meißelkontakt. Gleiche Gattung wie moderne 3D-Tool-Icons (isometrisch, ein Akzent), aber eigene
Silhouette — bewusst **kein** dreairmiges Motiv, **keine** Orange/Blau-Kombination.

**Idee in einem Satz:** *Ein Hieb, eine neue Fläche — der gelbe Punkt ist der Moment, in dem der
Meißel den Block trifft.*

**Status:**

- [x] Konzept ausgewählt
- [x] **Vektor-Fassung** (SVG) + PNG + ICO-Satz, generiert aus einer Geometrie-Quelle
- [x] Kontrast-, Determinismus- und Drift-Gate (`render_logo.py --check`, 20 Tests)
- [x] Monochrom-Fassung (eine Tinte, geprüft)
- [ ] Hell-Variante in Vollfarbe
- [x] Wortmarke (Inter-Umrisse, 23 Tests)
- [ ] Bildmarke + Wortmarke in einer Sperrzone getestet (Lockup)
- [ ] Markenrecherche + anwaltliche Freigabe (Gate G1)

**Warum generiert statt gezeichnet:** Drei Ausgabeformate × sieben Icon-Größen von Hand zu
pflegen heißt, sie auseinanderlaufen zu lassen. Die Geometrie steht in
[`../tools/branding/render_logo.py`](../tools/branding/render_logo.py); CI prüft, dass kein
Artefakt vom Generator abweicht. Details und Begründungen: [Logo-Spezifikation](logo-spezifikation.md).

```bash
python tools/branding/render_logo.py            # Bildzeichen: SVG, PNG, ICO neu erzeugen
python tools/branding/render_logo.py --check    # CI-Gate: Artefakte == Generator?
python tools/branding/render_wordmark.py        # Wortmarke neu erzeugen
python tools/branding/render_wordmark.py --check # CI-Gate: Wortmarke == Generator?
```

## Farben in einem Blick

```
bg/base       #0B0F0E   ████
bg/panel      #111715   ████
accent/green  #8FE04C   ████
accent/yellow #FFD447   ████
text/primary  #E8F2EC   ████
```
