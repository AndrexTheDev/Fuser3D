# 13 — Ein Bild, das ein Agent lesen kann

Ein Agent, der in einer eigenen Sandbox läuft, kann das Ergebnis eines GitHub-Runners nicht sehen:
das PNG liegt auf der Maschine, die es gerendert hat, und die Sandbox hat dort keine Shell. Dieses
Dokument sammelt die Kanäle, die es trotzdem gibt, misst ihre Kosten und begründet, welchen Sculper
baut.

**Kurzfassung.** Ein Bild ist das eine Ergebnis, das durch *jeden* Kanal außer Text fällt. Sculper hat
deshalb drei Antworten, und alle drei sind gebaut: wer rechnen kann, rendert selbst — der Rasterizer
ist deterministisch, dieselbe Szene ergibt auf dem Runner und in der Sandbox dieselben Bytes. Wer nur
Text bekommt, liest den Frame als Text: `frame.inspect` macht aus dem fertigen Bild Zeichen, eine
Palette und zwei Fingerprints, 1,7 KB statt 1,6 MB. Und seit dem vierzigsten Schritt ist das PNG
selbst klein: 27 KiB für ein 900×600-Fenster statt 1,6 MB, weil der Writer jetzt komprimiert
(vendortes miniz, MIT). Damit sind auch die Kanäle wieder offen, die an der Dateigröße gescheitert
waren — Golden Frames im Baum und Base64 im Text.

---

## 1. Das Problem, in Zahlen gemessen

Ein Fenster von 900×600 ist 540.000 Pixel, also **1.620.600 Bytes** Rohdaten (drei Bytes pro Pixel,
ein Filterbyte pro Zeile). Der erste PNG-Writer schrieb dafür **1.620.788 Bytes** — er konnte nicht
komprimieren, weil der Build keinen Kompressor hatte, und schrieb *stored* Deflate-Blöcke. Base64
daraus sind 2,16 MB Text: zu groß für eine PR-Zeile, zu groß für eine Antwort, zu groß für alles außer
einer Datei. Mit dem vendorten Kompressor sind es **27.137 Bytes** (Faktor 60) und als Base64 36 KiB —
ein Kommentar (262 KiB) trägt das Bild jetzt wirklich.

Die Kanäle, die ein Runner anbietet, haben alle eine Kante:

| Kanal | Was er liefert | Kante |
|---|---|---|
| Actions-Artefakt | ein ZIP, per API und `gh run download` | ZIP + Redirect, **Ablauf nach 90 Tagen** (1–400 bei privaten Repos), privates Repo braucht einen Token mit `actions:read` |
| Job-Summary | GFM-Markdown auf der Run-Seite | **1 MiB pro Step**, und ein `<img>`/relativer Pfad wird nicht gerendert — Bilder sind dort keine Option, Text schon |
| PR-Kommentar | Markdown, 262.144 UTF-8-Bytes | ein Bild braucht eine URL, die jemand hostet |
| Release-Asset | stabile URL, kein Ablauf | ein Release, und ein Token zum Anlegen |
| Chat-Antwort | Text | kein Binärformat, keine Anhänge |

Quellen:

* [Artefakt-Retention, Download-URL und Ablauf](https://docs.github.com/en/rest/actions/artifacts)
* [Workflow-Commands und Job-Summary](https://docs.github.com/en/actions/reference/workflows-and-actions/workflow-commands)
* [Bilder in Summaries werden nicht gerendert](https://stackoverflow.com/questions/79725224/unable-to-render-image-in-github-actions-workflow-summary)
* [das Kommentarlimit von 262.144 Bytes](https://github.com/orgs/community/discussions/27190)

## 2. Die Kanäle, sortiert nach dem, was sie kosten

**A. Selbst rendern.** Der billigste Kanal ist der, der keinen Runner braucht. Bauen dauert in dieser
Sandbox 25 Sekunden, und der Rasterizer ist deterministisch — dieselbe Szene, dieselbe Kamera,
dieselben Bytes, auf jedem Rechner. Wer die PNGs sehen will, rendert sie dort, wo er sie sehen
kann:

```bash
make -C sculper/tests app
printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.render"}' \
               '{"op":"frame.write","path":"/tmp/fenster.png"}' \
  | ./sculper/tests/build/sculper_app --headless
```

Kosten: ein Build. Kante: setzt einen Compiler in der Sandbox voraus — und genau das ist die
Annahme, die in manchen Agenten-Umgebungen nicht gilt.

**B. Golden Frames im Repository.** Ein Bild, das im Baum liegt, ist nach dem Checkout in der Sandbox,
in der PR-Ansicht, unter `raw.githubusercontent.com` und in jedem Klon — ohne Token, ohne Ablauf.
Der Preis ist Git-Größe, und der ist seit dem vierzigsten Schritt klein: **27.137 Bytes** für das
900×600-Fenster mit Würfel, **2.205 Bytes** für einen 320×240-Render, **13.075 Bytes** für 1600×900.
Ein halbes Dutzend solcher Bilder wäre ein Problem von 100 KiB, nicht von 10 MB — Golden Frames sind
damit eine Option und nicht nur eine Idee.

**C. Base64 im Text.** Ein PNG als Base64 in einer JSON-Zeile oder einem Kommentar. Aus 27 KiB werden
36 KiB Text — das passt in einen Kommentar (262 KiB) und in jede Antwort. Vor der Kompression waren es
2,2 MB und der Kanal existierte nicht; jetzt existiert er, und es fehlt nur der Befehl, der ihn
ausgibt.

**D. Text statt Bild (gebaut).** Der Frame wird gelesen, nicht transportiert: ein Raster aus Zeichen,
eine Palette, zwei 64-Bit-Fingerprints. 1.169 Bytes Zeichen für 1600×900 bei 64 Spalten, 1,7 KB für
die ganze JSON-Zeile. Das passt in ein Log, eine Summary, eine Antwort und in ein Diff — und ein
Log ist der eine Kanal, den jede Agenten-Umgebung lesen kann.

**E. Artefakt / Release / Pages.** Richtig für Menschen und für CI-zu-CI, falsch für eine Sandbox ohne
Token: ZIP, Redirect, Ablauf. Bleibt als Ergänzung dokumentiert, nicht als Lösung.

## 3. Was D konkret liefert

`frame.inspect` (Fenster) und `view.inspect` (der letzte `view.render`) lesen eine Fläche in Text:

```bash
printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.render"}' \
               '{"op":"frame.inspect","region":"viewport","columns":40}' \
  | sculper --headless
```

```
"rect":{"x":280,"y":28,"width":300,"height":550},"columns":40,"rows":37,"pixels":165000,
"mean_luma":56,"distinct_colours":330,"colours":[{"rgba":"18191dff","permille":381},
{"rgba":"242425ff","permille":168},{"rgba":"5d5d5fff","permille":168},
{"rgba":"a6a6abff","permille":111}],"ramp":" .:-=+*#%@",
"hash":"22dfac1658bc239c","dhash":"19e18101e0f0010c","ahash":"0030f0f0fefe0000",
"ascii":"…        ....:-::::--:-:....................::-:.\n…"
```

Mit echten Zeilenumbrüchen ist das ein Bild. Dasselbe Fenster, dieselbe Fläche, nur mit
`"rows":14` statt der 37, die sich aus dem Seitenverhältnis ergeben — sonst wäre die Seite 37 Zeilen
lang:

```
    ...   .. .                     .... 
...............                   ......
...                                . .. 
...                 ...                 
.....::::---====+++++++++++====----:::..
...:---==+++++++++++++++++++++++++++====
.............:::---==+++====------------
.....................-------------------
.....................:------------------
.....................:------------------
...   ...............:-----------:::... 
...           .......:----:::...        
...                  ....               
... ...............                     
```

Das ist der Würfel auf dem Gitterboden, und man erkennt beides: die drei sichtbaren Flächen als
helle Stufen, den Boden als Verlauf, den Rand des Panels als Spalte aus `.`.

Vier Entscheidungen, die den Kanal brauchbar machen:

* **Eine Zelle ist der Mittelwert ihres Blocks, keine Stichprobe.** Sonst macht ein einzelnes helles
  Pixel eine Zelle hell, und die Lektüre zeigt Glanzlichter statt Layout.
* **Zehn Stufen, `" .:-=+*#%@"`.** Genug für Kanten, Flächen und Nähte; zu wenig für Farben, weshalb
  die Palette daneben steht.
* **`rows = 0` leitet die Zeilenzahl aus dem Seitenverhältnis ab**, mit einer Zelle, die doppelt so
  hoch wie breit ist — ein quadratisches 64×36-Raster sieht gestaucht aus, und ein Leser beurteilt
  die Form.
* **Zwei Fingerprints, weil sie unterschiedlich versagen.** `dhash` vergleicht Nachbarn (9×8), `ahash`
  vergleicht mit dem Mittel (8×8). Eine Helligkeitsverschiebung lässt beide stehen, ein Spiegelbild
  kippt alle 64 Bits. Krawetz' Schwelle: **Hamming-Abstand > 10 heißt „anderes Bild"**
  ([Hacker Factor](https://www.hackerfactor.com/blog/?/archives/529-Kind-of-Like-That.html)).

Dazu die Eigenschaft, die einen Vergleich ohne Bild möglich macht: eine Lektüre der **ganzen**
Fläche trägt den Hash der Fläche — also genau die Zahl, die `frame.render` gemeldet hat. Wer den
Frame-Hash kennt, kann beweisen, dass er den richtigen Frame liest; eine Lektüre eines Panels trägt
den Hash des Panels, weil zwei Panels zwei Bilder sind.

## 4. Wie es in die CI kommt

Der 3D-Job rendert jetzt zusätzlich das Fenster mit und ohne Modell, liest den Viewport als Text
und prüft drei Dinge: ohne Szene kommt **kein** helles Zeichen (eine flache Fläche), mit Würfel
kommen hunderte, und der `dhash` der beiden ist verschieden. Dieselbe Lektüre landet in der Job-
Summary, in einem Code-Block mit echten Umbrüchen — das ist der Teil, den ein Mensch auf der Run-
Seite sieht und ein Agent aus dem Log zieht:

```bash
printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.render"}' \
               '{"op":"frame.inspect","region":"viewport","columns":40}' \
  | "$app" --headless | grep '"op":"frame.inspect"' >> frame.log
```

Damit ist die Kette geschlossen: der Runner rendert, der Runner liest, und was übrig bleibt, ist
Text.

## 5. Die Komponente, die jetzt drin ist — und die, die es nicht wurden

Der Text-Kanal ist ohne jede Fremdkomponente gebaut: reine Arithmetik über Pixeln, die schon im
Speicher liegen. Für den PNG-Kanal fehlte Deflate, und seit dem vierzigsten Schritt liegt es im Baum:
**miniz 3.1.2**, MIT, acht Dateien in `vendor/miniz/`, jede mit Hash in `vendor/miniz/MANIFEST.json`,
Lizenztext als `licenses/MIT-miniz.txt`, geprüft von `tools/legal/check_licenses.py`.

Wie das gebaut ist, sagt mehr über die Entscheidung als der Name:

* **Nur was gebraucht wird.** `miniz.c` (CRC-32, Adler-32, Allokatoren), `miniz.h`, `miniz_common.h`,
  die beiden Hälften `miniz_tdef.c` (Kompressor) und `miniz_tinfl.c` (Dekompressor) und die Header
  dazwischen. Nicht dabei: `miniz_zip.c` (ZIP brauchen wir nicht) und die Beispiele.
* **Fremder Code, eigene Regeln.** Die drei `.c`-Dateien werden mit `-w` übersetzt, ihre Header als
  `-isystem` eingebunden. Unser `-Werror` ist ein Versprechen über Code, den wir schreiben; eine
  Warnung, die man in fremdem Code wegpatcht, ist eine Warnung, die niemand mehr sieht.
* **Eine Zeile von uns.** `miniz_export.h` (drei Zeilen) erzeugt upstreams CMake beim Amalgamieren
  selbst; ohne sie kompiliert keiner der Header. Sie steht im Manifest unter `authored`.
* **Der Beweis kommt von außerhalb.** `tools/image/png_verify.py` liest das PNG mit Pythons `zlib` —
  einer Implementierung, die miniz nie gesehen hat —, rechnet jeden CRC nach, macht die Zeilenfilter
  rückgängig und vergleicht die Pixel mit dem PPM derselben Szene. Ein Test, der mit demselben
  Kompressor dekomprimiert, prüft die Rundreise; dieser prüft das Format.

Die Alternativen, die es nicht wurden:

| Komponente | Lizenz | Warum nicht |
|---|---|---|
| [libdeflate](https://github.com/ebiggers/libdeflate) | MIT | schneller, aber wir komprimieren 1,6 MB pro Bild — Geschwindigkeit ist hier kein Engpass |
| [zlib](https://zlib.net/) | zlib-Lizenz | der De-facto-Standard, aber ein Build-System plus Konfiguration für eine Funktion, die wir an zwei Stellen rufen |
| [stb_image_write](https://github.com/nothings/stb) | Public Domain / MIT | schreibt PNG nur mit zlib im Rücken; wir hätten den Container von jemand anderem plus den Kompressor |
| [lodepng](https://github.com/lvandeve/lodepng) | zlib | PNG rein/raus in einer Datei, aber ein PNG-Writer, wo wir nur den Stream brauchen |
| eigener Huffman-Code | — | die letzte Wahl: Kompression ist der Ort, an dem ein selbstgeschriebener Fehler als „Datei kaputt" beim Nutzer ankommt |

**Was das gekostet hat, in Zahlen:** 1.620.600 Rohbytes → 27.137 Bytes für das Fenster
(Faktor 60), 230.640 → 2.205 für einen 320×240-Render (Faktor 105), 1.440.900 → 13.075 für
1600×900 (Faktor 330, die meiste Fläche ist Hintergrund). Und was das geändert hat: ein PNG ist
jetzt eine Datei, die man in ein Repository legen kann, und ein Bild, das in einen Kommentar passt.

## 6. Was dieser Kanal nicht kann

* **Farbe.** Die Zeichen sind Luminanz. Die Palette sagt *welche* Farben vorkommen und wie oft, nicht
  *wo* — für „ist die Marke richtig eingefärbt" ist das zu wenig.
* **Feinheit.** Eine 1-px-Naht verschwindet in einem 64×18-Raster. Das ist Absicht: der Kanal
  beantwortet „ist das Modell im Viewport", nicht „ist der Rahmen einen Pixel zu breit".
* **Ein Bild für Menschen.** Die Summary zeigt Text; wer das Bild will, nimmt Kanal A oder B.

Die Grenze ist also klar gezogen: **Text für die Aussage, PNG für das Aussehen.** Beides existiert,
und keiner der beiden Wege setzt voraus, dass die Sandbox den Runner sieht.
