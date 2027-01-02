# Sculper

<img src="branding/logo/sculper-mark.png" width="112" alt="Sculper">

**Eine performante, iGPU-first 3D-Suite für Windows — funktional deckungsgleich mit Blender, architektonisch neu gebaut.**

> Status: **M0, M2, M4 und M6 abgeschlossen; M5 (Geometrie + Shading) und M7 (Plugin-Host) laufen in
> ihren CPU-prüfbaren Teilen, M1 wartet auf die Build-Maschine — belegter Stand: 67,6 % des Aufwands** (Herleitung in [Dokument 08, §1.1](docs/08-roadmap.md),
> berechnet von
> `tools/docs/progress.py`). Das Repository enthält den vollständigen
> Forschungs-, Architektur- und Umsetzungsplan (Dokumente 00–11) sowie die Werkzeuge, die
> Regeln in ausführbare Prüfungen verwandeln: Brand-Konformanz, Theme-Generierung, Build-Bootstrap,
> SDNA-Konformanz, bpy-API-Diff, Add-on-Korpus, Exporter-Golden-Files, Blenders eigene
> Python-Testsuite und der Keymap-Abgleich — zusammen ein Performance-Vertrag mit 880
> Python-Tests, 50.764 C++-Checks und CI-Gates in `.github/workflows/quality.yml` — 22 Jobs, darunter
> ASan+UBSan+LSan, ein zweiter Compiler (clang), die Pyflakes-Regeln für Python, mypy über alle
> Werkzeuge (Produktionscode bei null Fehlern), die
> SDNA-Parität gegen die Referenz und ein Gate, das die **hier genannten Zahlen** mit dem
> vergleicht, was die Testbinaries tatsächlich ausgeben.
> Der erste Produktionscode steht: der **Adaptive Quality Governor** in [`sculper/core/`](sculper/)
> (baut und testet ohne den Upstream-Baum), der **Draw-Layer** der Shell
> ([`sculper/shell/renderer.h`](sculper/shell/renderer.h)) und die **Text-Hälfte ohne Rasterizer**
> ([`sculper/shell/text/font.h`](sculper/shell/text/font.h)) samt der Eingabe-Schicht
> ([`sculper/shell/input/keymap.h`](sculper/shell/input/keymap.h)), deren Vokabular gegen Blenders
> 137 gebundene Tastennamen geprüft wird. Die Anwendung selbst entsteht ab M1 auf Basis von
> Blender 5.2 LTS. Die Paritätsprüfung hat ihre Referenzen: [`sdna/ref-5.2.blend`](sdna/) wurde von
> Blender 5.2.5 selbst geschrieben, alle Theme-Strukturen haben darin exakt die Größe, die unser
> Compiler-Probe gemessen hat, und [`sdna/bpy-api-5.2.json`](sdna/) hält fest, welche API ein
> Add-on dort vorfindet (46 Module, 4.171 Klassen, 18.601 Properties).

---

## Worum es geht

Sculper soll für Anwender:innen ununterscheidbar von Blender sein — gleiche Funktionen, gleiche
Tastenkürzel, gleiche `.blend`-Dateien, gleiche Python-API (`bpy`), gleiche Add-on-Schnittstellen,
gleiche Render-Engine-Schnittstelle, gleiche Exporte (glTF, FBX, USD, Alembic, OBJ, STL, PLY),
gleiche Kommandozeile. **Anders ist die Architektur**: ein eigens entwickelter Renderer-Unterbau,
ein neuartiger Evaluierungs-Scheduler, eine GPU-residente Geometrie-Pipeline und eine UI-Schicht,
die auf schwacher Hardware (Intel UHD / Iris Xe, 8 GB RAM, 2 GB Shared VRAM) flüssig bleibt.

Die einzige bewusst sichtbare Abweichung ist das Erscheinungsbild: dunkle Oberfläche mit
**grünen und gelben Akzenten** statt Blender-Orange/Blau.

**Die zentrale Erkenntnis der Recherche:** Ein „1:1-Klon" istökonomisch nur als **GPL-konformer
Fork mit gestufter Neu-Architektur** erreichbar. Ein Clean-Room-Nachbau, der `bpy`-Semantik,
DNA-Dateilayout und Exporter-Ausgaben byte-genau trifft, ist ein Jahrzehnte-Projekt. Sculper
geht deshalb den Weg: **Kompatibilitätskern erben, Perfomance-Substrat ersetzen.**

## Dokumentation

| Dokument | Inhalt |
| --- | --- |
| [00 — Executive Summary](docs/00-executive-summary.md) | Empfehlung, Kennzahlen, Kosten, Zeitplan in 2 Seiten |
| [01 — Recherche: Blender-Baseline](docs/01-recherche-blender-baseline.md) | Wie Blender intern gebaut ist, wo die Performance weh tut (mit Quellen) |
| [02 — Strategieoptionen & Entscheidung](docs/02-strategie-optionen.md) | 4 Wege im Vergleich, Entscheidungsmatrix, ADRs |
| [03 — Zielarchitektur](docs/03-architektur.md) | Modulkarte, Sculper RHI, Sculper Graph, Sculper Geometry, Sculper Shell |
| [04 — Performance-Playbook](docs/04-performance-playbook.md) | Budgets, iGPU-Taktiken, Adaptive-Quality-Regler, Messmethodik |
| [05 — UI-Design-System](docs/05-ui-design-system.md) | Dark-Green/Yellow-Theme, Tokens, Komponenten, Barrierefreiheit |
| [06 — Kompatibilitätskontrakt](docs/06-kompatibilitaetskontrakt.md) | `.blend`/DNA, `bpy`, Add-ons, RenderEngines, Exporte, CLI — und wie man sie prüft |
| [07 — Recht, Lizenz, Marke](docs/07-recht-lizenz-marke.md) | GPL-Pflichten, Markenrecht, Logo-Originalität, Geschäftsmodell |
| [08 — Roadmap & Team](docs/08-roadmap.md) | M0–M8, Exit-Kriterien, Personal, Budget |
| [09 — Risikoregister](docs/09-risiken.md) | Risiken, Frühwarnindikatoren, Gegenmaßnahmen |
| [10 — QA & CI](docs/10-qa-ci.md) | Gates, Hardware-Lab, Golden Files, Determinismus |
| [11 — Rebranding](docs/11-rebranding.md) | Runbook: wie die gesamte Anwendung systematisch auf „Sculper" umgestellt wird |
| [12 — Signierung](docs/12-signierung.md) | Runbook: Zertifikat, MSIX-Identity, Package Family Name, SmartScreen |
| [13 — Ein Bild, das ein Agent lesen kann](docs/13-agent-bilder.md) | Wie ein Agent ohne Runner-Zugriff an das Bild kommt: Kanäle, Kosten, `frame.inspect` |
| [Branding](branding/README.md) | Logo, Logo-Spezifikation, Theme-Tokens |
| [Toolchain](tools/toolchain/README.md) | Gepinnte Werkzeugumgebung — was die Runner können, was nicht |

Maschinenlesbare Artefakte:

- [`bench/budgets.yaml`](bench/budgets.yaml) — Performance-SLOs als CI-Vertrag
- [`branding/theme/tokens.json`](branding/theme/tokens.json) — Design-Tokens (single source of truth)
- [`sculper/shell/renderer.h`](sculper/shell/renderer.h) — Draw-Layer der Shell: Display-Liste mit stabilen Ids, disjunkte Damage-Region, Batching über Farbe/Radius/Layer/Atlas
- [`sculper/shell/text/font.h`](sculper/shell/text/font.h) — Text ohne Rasterizer: UTF-8, Atlas-Packer, Umbruch/Ausrichtung, `emit()` in die Display-Liste
- [`sculper/shell/input/keymap.h`](sculper/shell/input/keymap.h) — Ereignisse, Bindings, Keymap-Stack (vordere Keymap gewinnt, auch bei deaktiviertem Treffer) und Gesten-Werte `CLICK`/`DOUBLE_CLICK`/`CLICK_DRAG`
- [`sculper/shell/input/dispatch.h`](sculper/shell/input/dispatch.h) — Gesten-Erkennung ohne Uhr im Matcher: Press sofort, Drag als zusätzliches Press, `CLICK` beim Loslassen, `DOUBLE_CLICK` nur beim genau zweiten Klick
- [`sculper/shell/scaling.h`](sculper/shell/scaling.h) — UI-Skalierung 100–250 %: Kanten statt Größen runden (keine Nähte), sichtbare Haarlinien bleiben 1 px, Restverteilung ohne Lücke, Monitorwahl nach größter Schnittfläche
- [`sculper/shell/input/ime.h`](sculper/shell/input/ime.h) — Eingabemethoden: Komposition (Enter schließt ab, Escape verwirft, sonst schluckt sie die Tastatur), Todes-Tasten aus 291 erzeugten Unicode-Paaren, Kandidatenfenster, das auf dem Monitor bleibt
- [`sculper/shell/input/default_keymaps.h`](sculper/shell/input/default_keymaps.h) — Blenders 280 Factory-Keymaps / 3.095 Bindings als echte `Keymap`-Objekte, und ein JSON-Dump, der beweisbar identisch mit der Referenz ist (der Diff läuft über die Datenstrukturen der Shell, nicht über die Tabelle, aus der sie gebaut wurden)
- [`sculper/shell/input/tablet.h`](sculper/shell/input/tablet.h) — Stift und Finger: Druck je Gerät normalisiert („unten" ist nie Gewicht null), Windows-Azimut/Altitude zu zwei Neigungen, Handballen wird verworfen statt modelliert
- [`sculper/shell/input/ndof.h`](sculper/shell/input/ndof.h) — 3D-Maus: Dead Zone als Umrechnung statt Abschneiden, und ein ruhendes Gerät ist exakt null, damit der Viewport stehen bleibt
- [`sculper/shell/input/platform_events.h`](sculper/shell/input/platform_events.h) — Win32-Nachrichten und X11-Events auf einen `Event`: Scan-Codes vs. Keysyms, NumLock, AltGr, Surrogatpaare, Uhr-Überlauf, Raststufen statt Rad-Nachrichten
- [`sculper/shell/scaling_reflow.h`](sculper/shell/scaling_reflow.h) — was beim Monitorwechsel passiert: logische Größe bleibt, Hysterese gegen Layout-Flattern an der Grenze, Klemmung ans Zielgerät, und ein Plan, der sich nicht selbst erneut auslöst
- [`sdna/keymap-5.2.json`](sdna/keymap-5.2.json) — Blenders Factory-Keymaps: 280 Keymaps, 3.095 Bindings, 137 Tastennamen, 1.160 Operatoren; geprüft von `tools/compat/keymap_dump.py --check`
- [`provenance/third-party.md`](provenance/third-party.md) — jeder fremde Byte mit Pin, Hash und Lizenz; geprüft von `check_licenses.py`
- [`tools/compat/sdna_hash.py`](tools/compat/sdna_hash.py) — SDNA-Konformanzprüfer für `.blend`-Dateien
- [`tools/build/upstream.lock.json`](tools/build/upstream.lock.json) — gepinnter Upstream (Blender `v5.2.5`, `5f2fd03c…`)
- [`tools/build/deps.lock.json`](tools/build/deps.lock.json) — 7 Dependencies mit `sha256` und Herkunftsqualität
- [`sculper/core/quality_governor.h`](sculper/core/quality_governor.h) — Frame-Budget-Regler (C++20, header-dokumentiert)
- [`sculper/core/device_profile.h`](sculper/core/device_profile.h) — Geräteklassifikation T0/T1/T2, Safe Mode, Feature-Freigaben
- [`sculper/core/residency.h`](sculper/core/residency.h) — VRAM-Budget, Eviction-Rangfolge, „nie OOM" als Ablehnung mit Grund
- [`sculper/graph/graph.h`](sculper/graph/graph.h) — Frame-Graph: deklarierte Kanten, transitives Culling, deterministische Reihenfolge
- [`sculper/graph/execute.h`](sculper/graph/execute.h) — Barrieren-Planung: Zustand pro Ressource, Read-after-read kostenlos
- [`sculper/rhi/device.h`](sculper/rhi/device.h) — RHI-Vertrag (Handles, Deskriptoren, Caps) mit [`null_device`](sculper/rhi/null_device.cc) als headless Referenz
- [`sculper/rhi/pso_cache.h`](sculper/rhi/pso_cache.h) — Pipeline-Cache: Zustandsmaschine, LRU ohne laufende Kompilierung, deterministischer Blob
- [`licenses/licenses.lock.json`](licenses/licenses.lock.json) — GPL-3.0- und Apache-2.0-Volltext, byte-exakt mit Herkunft und SHA-256
- [`sdna/btheme-5.2.json`](sdna/btheme-5.2.json) — alle 3.564 `bTheme`-Felder, geparst aus der gepinnten Upstream-DNA
- [`sdna/layout-theme-5.2.5-lp64.json`](sdna/layout-theme-5.2.5-lp64.json) — gemessene Byte-Offsets (19 Strukturen, 405 Felder, gcc)
- [`branding/theme/dist/btheme.bin`](branding/theme/dist/btheme.bin) — „Sculper Dark" als `bTheme`-Bytes (15.576 B, 194 Farben)
- [`include/sculper/btheme_offsets.h`](include/sculper/btheme_offsets.h) — Feld-Offsets als C++-Konstanten, gegen `offsetof()` geprüft
- [`sculper/core/btheme_writer.cc`](sculper/core/btheme_writer.cc) — schreibt das Theme zur Laufzeit, byte-identisch zur Python-Referenz
- [`branding/theme/btheme-map.json`](branding/theme/btheme-map.json) — Token → `bTheme`-Feld (194 Felder, geprüft)
- [`branding/wordmark/glyphs.json`](branding/wordmark/glyphs.json) — gepinnte Inter-Umrisse für die Wortmarke (OFL 1.1)
- [`packaging/msix/AppxManifest.xml`](packaging/msix/AppxManifest.xml) — MSIX-Identität, geprüft gegen `identity.json`
- [`tools/toolchain/requirements.txt`](tools/toolchain/requirements.txt) — exakt gepinnte Werkzeugumgebung (`fonttools`, `cmake`, `ninja`, `numpy`, `pillow`, …)
- [`sdna/bpy-api-5.2.json`](sdna/bpy-api-5.2.json) — die `bpy`-Oberfläche, die ein Add-on vorfindet (46 Module, 4.171 Klassen, 18.601 Properties)
- [`bench/golden.yaml`](bench/golden.yaml) — die zehn Bilder des Render-/Layout-Gates, mit Toleranzen und Status "pending"
- [`branding/wordmark/fonts/FONT.json`](branding/wordmark/fonts/FONT.json) — die vendorte Inter-Datei, aus der die Wortmarke stammt
- [`branding/wordmark/fonts/inter-latin-600-normal.ttf`](branding/wordmark/fonts/inter-latin-600-normal.ttf) — dieselbe Datei als TrueType, das Derivat, das die Shell zeichnet (OFL 1.1)

## Werkzeuge benutzen

```bash
tools/toolchain/bootstrap.sh      # gepinnte Umgebung in .toolchain/venv (fonttools, cmake, ninja …)
eval "$(tools/toolchain/bootstrap.sh --env)"
python3 tools/toolchain/doctor.py # was diese Maschine kann: Compiler, ImageMagick, Chromium …

for d in tools/*/; do python3 -m unittest discover -s "$d" || break; done

# C++-Kern bauen und testen (Linux, Windows, macOS)
cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build --output-on-failure

# Windows-Binaries von Linux aus bauen und prüfen (PE32+, x64 und ARM64)
python3 tools/build/cross_compile.py --check
```

Headless betreiben — für Agenten, CI und Server ohne Bildschirm und ohne GPU (Vorbild:
`blender -b --python`). Ein Befehl pro Zeile, eine JSON-Antwort pro Befehl, kein Wanduhr-Wert:

```bash
sculper --headless --expr '{"op":"env"}'                 # was dieses Programm kann, maschinenlesbar
printf '%s\n' '{"op":"window","width":1280,"height":720}' \
               '{"op":"frame.render","count":2}' \
               '{"op":"frame.write","path":"/tmp/shot.png"}' | sculper --headless
```

## 3D ohne Grafikkarte

Ein Agent mit einem Skript und ohne GPU konnte bisher eine Szene bauen, batchen, zählen — und sie nie
ansehen. `view.render` schließt diese Lücke: ein Software-Rasterizer rechnet das Modell in Pixel, mit
Tiefenpuffer, perspektivisch korrekten Normalen und einer Lichtrichtung. Kein Vulkan, kein D3D12, kein
Treiber; dasselbe PNG auf einem Laptop, in einem CI-Container und auf einem Server ohne Bildschirm.

```bash
printf '%s\n' \
  '{"op":"scene.camera","yaw":35,"pitch":25,"distance":7}' \
  '{"op":"scene.add","primitive":"cube","size":2,"r":205,"g":150,"b":92}' \
  '{"op":"scene.import","path":"modell.obj","at_x":-2}' \
  '{"op":"view.render","width":960,"height":720,"samples":2}' \
  '{"op":"view.write","path":"modell.png"}' \
  | sculper --headless
```

Elf Befehle gehören dazu: `scene.reset`, `scene.camera`, `scene.light`, `scene.background`,
`scene.add` (Würfel, Kugel, Ebene, Zylinder), `scene.import` (OBJ), `scene.info`, `scene.pick`, `view.render`,
`view.write`, `view.inspect`.
`scene.*` braucht kein Fenster — ein Modell ist keine Oberfläche. `samples` ist 1, 2 oder 4:
Supersampling mit Box-Filter, weil eine Kante in 320 Pixeln sonst eine Treppe ist.

Und das Fenster zeigt dasselbe Modell. `frame.render` nach einem `scene.add` rastert die Szene in ein
Bild, blittet es zwischen die zwei Pässe des Fensters (über dem Panel, unter der Leiste, dem Gizmo und
dem Cursor) und meldet, was dabei herauskam:

```bash
printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.render"}' \
               '{"op":"frame.write","path":"/tmp/modell-im-fenster.png"}' | sculper --headless
# … "viewport_triangles":12, "viewport_pixels":74078, "viewport_blit_pixels":138000,
#     "viewport_rendered":true, "viewport_hash":"9207601793195f45" …
```

Neu gerastert wird nur, wenn sich das Bild ändern kann — ein Schlüssel über Rect, Kamera, Licht,
Hintergrund und Szeneninhalt entscheidet. Ein stehendes Fenster kostet deshalb nichts für 3D: bei
1600×900 20,9 ms im ersten Frame (davon 3,2 ms Rasterizer) und 18,4 ms in jedem folgenden, gegenüber
18,1 ms ohne Szene — das Modell ist billiger als der Hash des Fensters.

Was der Rasterizer bewusst nicht tut: Schatten, Texturen, mehr als ein Licht, und schnell sein. Er ist
die **Referenz**, an der ein GPU-Backend gemessen wird — und der Grund, warum „headless" hier nicht
„ohne Bild" heißt.

### Ein Klick auf das Modell

Ein Bild ist eine Antwort auf „wie sieht es aus". Die zweite Frage eines Editors ist „was ist *das*
da" — und sie lässt sich nicht mit Farbe beantworten: zwei Objekte können dieselbe haben, und das
Bild im Viewport ist aus einer 2×-Fläche heruntergerechnet, also ein Gemisch. Also fragt der Klick
die **Geometrie**: `scene.pick` schickt einen Strahl durch das Pixelzentrum und rechnet gegen die
Dreiecke (Möller–Trumbore, nur Vorderseiten — eine Fläche, die man von hinten sieht, ist nicht da).

```bash
printf '%s\n' '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"scene.pick","x":160,"y":120,"width":320,"height":240}' | sculper --headless
# … "hit":true, "object":0, "name":"cube 2", "triangle":5, "distance":4.814,
#     "point":{"x":1.000,"y":-0.990,"z":0.738} …
```

Dass Bild und Klick dasselbe meinen, ist keine Zusicherung, sondern eine gemeinsame Funktion:
`project_point` (Welt → Pixel) und `camera_ray` (Pixel → Strahl) bauen ihre Basis aus **einem**
`make_basis()`, das auch `draw_mesh` benutzt. Ein Test schreibt das fest — für jeden sichtbaren
Objektmittelpunkt gilt: der Strahl durch sein eigenes Pixel trifft genau dieses Objekt, sonst nichts.

`frame.pick` ist derselbe Klick im Fenster: es rechnet Fensterpixel über das geblittete Rechteck in
Bildpixel zurück, wählt das Objekt aus und meldet es beim nächsten Frame (`selection`,
`selection_name`, `viewport_handles_selected`). Ein Klick auf die Leiste wählt ab; `scene.reset`
nimmt die Auswahl mit, weil ein Index in eine Liste, die es nicht mehr gibt, keine Auswahl ist.

### Eine Auswahl, die man sieht

Eine Auswahl, die niemand sieht, ist ein Zustand ohne Anzeige. Also malt der Rasterizer die
**Silhouette** des gewählten Objekts ins Bild — außen, einen Pixel breit, 4-fach zusammenhängend. Der
Id-Puffer, den der Tiefentest ohnehin schon kennt (er entscheidet, wem ein Pixel gehört), wird dafür
nicht zweimal gefüllt, sondern einmal mehr beschrieben; das Bild wird nach dem Herunterrechnen
markiert, nicht davor, weil ein Ring bei 2× ein halber Pixel und nach dem Filter ein Dunst wäre.

```bash
printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"scene.add","primitive":"cube","size":1,"at_z":2.2}' \
               '{"op":"frame.render"}' \
               '{"op":"frame.pick","x":440,"y":300}' \
               '{"op":"frame.pick","x":380,"y":100,"add":true}' \
               '{"op":"frame.render","count":2}' | sculper --headless
# … "viewport_outline":552 … "selection_count":1,"selection_names":["cube 2"] …
# … "viewport_outline":858 … "selection_count":2,"selection_names":["cube 2","cube 1"] …
```

Die Auswahl ist eine **Liste**: Klick ersetzt sie, `add` (die Shift-Taste) toggelt — ein Klick auf
nichts ist mit Shift ein Fehlschlag und kein Abwählen —, und `frame.select` wählt per Index, ohne dass
ein Skript rechnen muss, wo das Objekt auf dem Schirm liegt.

### Ein Rahmen, der durchsieht

Ein Klick beantwortet „was ist an diesem Pixel" und bekommt die nächste Fläche. Ein aufgezogener Rahmen
beantwortet „was ist in diesem Bereich" — und das ist eine **räumliche** Frage, keine Sichtbarkeits-,
frage: ein Bein hinter einem Tisch liegt im Bereich. Ein Rahmen, der es stillschweigend überspringt,
wäre ein Rahmen, dem man nicht trauen kann. Deshalb projiziert `objects_in_rect` die acht Ecken der
Objektbox, nimmt deren Hülle und prüft den Überlapp — inklusive Kanten, sodass ein Rahmen, der ein
Objekt berührt, es wählt.

```bash
printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"scene.add","primitive":"cube","size":1,"at_z":2.2}' \
               '{"op":"frame.render"}' \
               '{"op":"scene.box","x0":0,"y0":0,"x1":319,"y1":239}' \
               '{"op":"frame.box","x0":304,"y0":78,"x1":579,"y1":577}' | sculper --headless
# … "objects":2,"indices":[0,1],"names":["cube 2","cube 1"] …          (ohne Fenster)
# … "objects":2,"selection_count":2,"selection_names":["cube 2","cube 1"] …  (im Fenster)
```

Zwei Fälle sind Absicht und keine Lücke: eine Ecke **hinter der Kamera** heißt, dass die Projektion
nicht durch die Ecken begrenzt ist — das Objekt zählt als überlappend (eins zu viel auswählen kann man
rückgängig machen, eins zu wenig nicht), und ein Rahmen, der die Bildfläche nie erreicht, ist ein Klick
auf die Leiste: er wählt ab, statt eine leere Auswahl zu behaupten. Dass die Marke billig und
folgenlos ist, sind Zahlen, keine Absichten: `RasterStats::outline` zählt die Ringpixel, die
Objektpixel bleiben dieselben, und dieselbe Szene **ohne** Auswahl ist byte-gleich — der
Frame-Hash geht beim Wählen weg und beim Abwählen exakt auf den alten Wert zurück.

Ein Rahmen hat **drei Verben** und **zwei Formen**. Das Verb ist die Taste: ohne Taste ersetzt er die
Auswahl, `add` (Shift) fügt hinzu, `subtract` (Alt) nimmt weg — und Wegnehmen ist nicht Leeren, ein
Rahmen über nichts lässt die Auswahl stehen. Die Form ist die Frage: `enclose` nimmt nur, was **ganz**
im Rechteck liegt. Damit kehrt sich die Regel von oben um, mit Absicht: was sich nicht begrenzen lässt
(eine Ecke hinter der Kamera), kann nicht *innen* liegen und wird nicht umschlossen. Die beiden Regeln
sind dieselbe Idee von zwei Seiten — sei auf der Seite falsch, die du rückgängig machen kannst —, und
der Test prüft die Invariante, die sie verbindet: **umschlossen ist immer auch berührt**.

```bash
printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"scene.add","primitive":"cube","size":1,"at_z":2.2}' \
               '{"op":"frame.render"}' \
               '{"op":"frame.box","x0":304,"y0":78,"x1":579,"y1":577}' \
               '{"op":"frame.box","x0":304,"y0":78,"x1":579,"y1":120,"subtract":true}' \
               '{"op":"frame.box","x0":304,"y0":78,"x1":579,"y1":577}' \
               '{"op":"scene.add","primitive":"cube","size":0.4}' \
               '{"op":"frame.render"}' \
               '{"op":"frame.box","x0":304,"y0":78,"x1":579,"y1":577,"enclose":true}' | sculper --headless
# … "op":"replace","objects":2,"selection_count":2 …                       (beide Würfel)
# … "op":"subtract","objects":1,"selection_names":["cube 2"] …             (der Streifen nimmt den kleinen mit)
# … "op":"replace","objects":3,"selection_count":3 …                       (jetzt drei)
# … "band":"enclose","objects":1,"selection_names":["cube 0.4"] …          (nur der kleine passt ganz hinein)
```

Der Unterschied ist am deutlichsten an dem Objekt, das hineinpasst: derselbe Rahmen findet drei Würfel
mit `touch` und einen mit `enclose` — und im hochkant Viewport ist der ganze Rahmen für die beiden
großen zu klein, weil jeder von ihnen über den Bildrand ragt. Wer „alles, was ich umschlossen habe"
meint, meint genau das: ein Objekt, das halb draußen ist, ist nicht umschlossen, auch wenn der Rahmen
es berührt.

### Eine Presse ist kein Klick

Bis hierher hatte die Auswahl Verben, aber keine Geste: `pick(x, y)` und `box_pick(x0, y0, x1, y1)` sind
genau das, was ein Skript aufruft, und genau das, was eine Hand nicht erzeugt. Eine Hand erzeugt eine
**Presse**, ein paar **Bewegungen** und ein **Lösen**, und die Entscheidungen stecken in den Übergängen.

Drei davon sind es wert, benannt zu werden. Erstens: **eine Presse, die sich nicht bewegt, ist ein
Klick** — kein Band von einem Pixel. Ein Band fragt „was ist in dieser Fläche", ein Klick fragt „was
liegt oben auf diesem Pixel", und bei einem Objekt hinter einem anderen sind das zwei Antworten. Die
Schwelle sind drei Gerätepixel: klein genug, dass ein gewollter Zug nie als Klick endet, groß genug,
dass das Zittern einer Hand kein Band aufzieht. Zweitens: **das Verb wird bei der Presse gelesen, nicht
beim Lösen** — ein Band, das als „ersetzen" beginnt und als „wegnehmen" endet, weil unterwegs Alt
gedrückt wurde, hat etwas getan, das niemand verlangt hat. Drittens: **Alt gewinnt gegen Shift**. In
einem Skript sind zwei widersprüchliche Flags ein Fehler, den man verweigert; auf einer Tastatur sind
es zwei Finger, die noch nicht losgelassen haben, und eine Geste zu verweigern ist eine tote
Oberfläche. Das falsche Objekt wegzunehmen ist rückgängig zu machen; das gemeinte nicht wegzunehmen
fällt niemandem auf.

Das Band wird gezeichnet, sobald es eines ist, und **als Rahmen, nicht als Wäsche** — eine
halbtransparente Fläche würde das Bild nicht tönen, sondern ein Loch hineinschlagen, weil ein voll
bedecktes Pixel in dieser Fläche ersetzt und nicht gemischt wird. Der Rahmen kostet vier Items und
keinen 3D-Render, und weil er nur ein Overlay ist, kehrt ein Abbruch den Frame **byte-gleich** zurück:

```bash
printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.render"}' \
               '{"op":"pointer.down","x":304,"y":78}' \
               '{"op":"pointer.move","x":400,"y":200}' \
               '{"op":"frame.render"}' \
               '{"op":"pointer.cancel"}' \
               '{"op":"frame.render"}' | sculper --headless
# … "items":265,"marquee":false,"marquee_edges":0 … "hash":"b0db76e3b3c9d7f5"
# … "items":269,"marquee":true,"marquee_edges":4 … "hash":"d863aa168386502d"
# … "items":265,"marquee":false,"marquee_edges":0 … "hash":"b0db76e3b3c9d7f5"   ← derselbe Frame
```

Vier Befehle sind dazugekommen (`pointer.down`, `pointer.move`, `pointer.up`, `pointer.cancel`), und
damit hatte die Headless-Sprache 30 Befehle. Eine Sache fehlte damals noch, und sie wurde nicht
verschwiegen: das Plattformfenster hatte keine Eingabeschlange — es pumpte Nachrichten, um zu schließen
und zu skalieren, und reichte weder Maus noch Tastatur weiter. Die Geste endete deshalb dort, wo sie
prüfbar war: an der Anwendung. Der nächste Schritt war damit die Schlange und nicht ein weiterer
Zustandsautomat — er steht im Abschnitt [Die Maus kommt an](#die-maus-kommt-an).

### Ein PNG, das man weitergeben kann

Der erste PNG-Writer konnte nicht komprimieren — kein zlib im Build, also *stored* Deflate-Blöcke, und
ein 900×600-Fenster war **1,6 MB**. Seit dem vierzigsten Schritt liegt der Kompressor im Baum:
`vendor/miniz/`, acht Dateien aus `richgel999/miniz@3.1.2` (MIT), jede mit Hash in einem Manifest,
Lizenztext in `licenses/`, geprüft von `tools/legal/check_licenses.py`. Fremder Code wird mit
ausgeschalteten Warnungen übersetzt und als System-Header eingebunden — unser `-Werror` ist ein
Versprechen über Code, den wir schreiben.

Dasselbe Fenster ist jetzt **27.137 Bytes** (Faktor 60), ein 320×240-Render **2.205 Bytes** (Faktor
105) und 1600×900 **13.075 Bytes**. Das ist der Unterschied zwischen einem Bild, das nur als Datei
existiert, und einem, das in einen Kommentar, ein Repository oder eine Job-Summary passt.

Und der Beweis kommt von außerhalb: `tools/image/png_verify.py` liest das PNG mit Pythons `zlib`,
rechnet jeden CRC nach, macht die Zeilenfilter rückgängig und vergleicht die Pixel mit dem PPM
derselben Szene. Ein Test, der mit demselben Kompressor dekomprimiert, prüft die Rundreise; dieser
prüft das Format.

### Die Maus kommt an

Die Geste aus dem fünfundvierzigsten Schritt war an der Anwendung zu Ende, weil das Fenster nichts
einsammelte. Das ist jetzt geschlossen, und zwar in der Reihenfolge, in der es prüfbar bleibt:
**Nachricht → Übersetzung → Schlange → Geste → Frame**.

Eine Fensterprozedur läuft *innerhalb* der Nachrichtenauslieferung des Systems. Wer dort zeichnet,
alloziert oder in die Anwendung ruft, baut sich den Klassiker: ein Fenster, das beim Ziehen einfriert,
weil der Rückruf auf etwas wartet, das nur der Rückruf hätte freigeben können. Also sammelt die
Prozedur nur ein — ein Ring von 64 Nachrichten, entpackt in die Felder, die die Übersetzung liest, und
das ohne eine einzige Allokation.

Die Schlange dazwischen trifft drei Entscheidungen, die sonst implizit wären. **Bewegung ist Zustand,
nicht Geschichte:** eine Bewegung, die auf eine Bewegung trifft, ersetzt sie — was ein Zug braucht, ist
die letzte Position, nicht der Weg; wie oft das passierte, sagt `merged`. **Eine volle Schlange
verwirft den Neuling und zählt ihn:** den ältesten zu verwerfen macht aus einer Presse ein Lösen ohne
Presse, und die Anwendung hätte einen Klick, den niemand begonnen hat. **Fokusverlust ist ein Abbruch,
kein Ereignis:** wenn das Fenster den Fokus verliert, geht das Lösen an ein anderes Fenster, also
entwertet `cancel_pending()` die Schlange und die Geste wird abgebrochen — statt auf ein Ereignis zu
warten, das nicht mehr kommt.

Dazu zwei Details, die nur auffallen, wenn man sie falsch macht: Rad-Nachrichten tragen
**Bildschirm**koordinaten, alle anderen Maus-Nachrichten Client-Pixel (`ScreenToClient`), und die
Modifikatoren kommen aus `GetKeyState`, nicht aus dem `wparam` der Nachricht.

```bash
printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"press","x":440,"y":320}' \
               '{"op":"input.event","kind":"move","x":450,"y":330}' \
               '{"op":"input.event","kind":"move","x":460,"y":340}' \
               '{"op":"input.event","kind":"release","x":460,"y":340}' \
               '{"op":"input.drain"}' | sculper --headless
# … "pending":1,"merged":0 …        (die Presse)
# … "pending":2,"merged":0 …        (die erste Bewegung)
# … "pending":2,"merged":1 …        (die zweite faltet sich hinein)
# … "events":3,"bands":1,"found":1 … "selection_names":["cube 2"]
```

Vier Bewegungen sind eine, und der Drain berichtet beide Zahlen: `events` ist, was die Anwendung
bearbeitet hat, `merged` was die Schlange vorher zusammengelegt hat. Siebenunddreißig Befehle hat die
Headless-Sprache heute (`input.event`, `input.drain`). Was diese Schicht **nicht** besitzt, zählt sie:
Rad und rechte Taste landen als `unhandled` im Bericht, weil „das tat nichts" sonst nicht nachprüfbar
wäre. Die Tasten sind inzwischen Daten — der Abschnitt darunter.

### Die Tasten sind Daten

Im Shell-Code steht kein `if (ctrl && key == 'S')`. Eine Taste ist ein Ereignis, das Ereignis geht
durch einen **Stapel von Keymaps**, und was herauskommt, ist ein Operatorname. Die Keymaps sind
Blenders eigene, aus `sdna/keymap-5.2.json` generiert: 280 Keymaps, 3.095 Bindings. Die Anwendung hatte
damit drei Operatoren (heute zweiundvierzig, siehe die nächsten Abschnitte). Der Abstand zwischen 3.095 und drei
ist der Punkt dieses Schritts — er wird **gezählt**, nicht überspielt.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":1,"at_z":0}' \
               '{"op":"scene.add","primitive":"sphere","size":1,"at_z":2.2}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"a"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"c"}' \
               '{"op":"input.drain"}' | sculper --headless
# … "keys":1,"operators":1,"refused":0 … "operator":"object.select_all" … "selection_count":2
# … "keys":1,"operators":0,"refused":1 … "operator":"view3d.select_circle"
```

`a` ist keine Zeile in unserem Code: es ist die Zeile `A → object.select_all` in Blender's
`Object Mode`-Keymap, mit dem Argument `action="SELECT"`. Unser Operator liest das Argument und wählt
alles aus. `c` ist `view3d.select_circle` — ein Name, den die Referenz kennt und dieser Build nicht,
und der Bericht sagt **welchen**. „Nichts passiert" und „das Gebundene ist nicht gebaut" sind zwei
verschiedene Tatsachen, und nur eine davon ist ein Fehler in der Keymap.

Vier Entscheidungen, die den Stapel ausmachen:

* **Der spezifischere Keymap zuerst.** Unser eigener Stapel ist
  `Sculper` → `3D View` → `Object Mode` → `Object Non-modal` → `Window`. `Window` ist Blenders
  globale Keymap und wird zuletzt gefragt; `3D View` ist der Editor vor dem Benutzer. Ein Modal wird
  später *vor* allem anderen liegen, und eine deaktivierte Bindung ist dann ein absichtlicher Block,
  kein Loch — der Stapel bleibt an ihr stehen und meldet `swallowed`.
* **Escape ist unsere Zeile, und sie ist namespaced.** Blender hat keine globale
  Escape-Bindung: Escape ist die `CANCEL`-Zeile der *modalen* Keymap, die gerade oben liegt. Diesen
  Build gibt es ohne Modals, also trägt die Shell-Keymap diese Zeile, und sie heißt
  `sculper.gesture_cancel` — ein Name, der nicht mit einem Blender-Operator verwechselt werden kann
  und in einem Dump-Vergleich als Zugabe erscheint, nicht als Abweichung. Sie ist nicht die einzige
  geblieben: `Shift+N` (`sculper.recalculate_normals`) hat seine Zeile in `Mesh` — einer Schicht, die
  es hier nicht gibt —, und eine Taste ohne Operator wäre ein Loch mit einem Namen. Zwei Zeilen, und
  beide haben einen Grund, den die Referenz für diesen Build nicht liefern kann.
* **Modifikatoren gelten exakt.** `A` wählt alles aus, `Shift+A` ist in der Referenz `wm.call_menu` —
  und wird deshalb abgelehnt, mit genau diesem Namen. Ein Wildcard-Fallback würde aus jedem
  unbekannten `Ctrl+<Taste>` einen Werkzeugwechsel machen.
* **`B` ist ein Modal, das man sieht.** `view3d.select_box` bewaffnet das Band-Werkzeug: ein Zug
  *von überall* — auch aus dem Outliner — zeichnet ein Rechteck, das auf das Bild beschnitten wird,
  und der Release beendet es. Einmalig, denn ein Modal, das einen Blick zur Seite überlebt, ist ein
  Modus, den man nicht sieht. Nach dem Release steht `"tool":"select"` im Bericht; solange es
  bewaffnet ist, `"tool":"box"`.

### Der Viewport lässt sich drehen

Ein 3D-Fenster, in dem man das Modell nicht von hinten ansehen kann, ist ein Bild. Die drei Züge, die
jedes 3D-Programm zuerst lernt, stehen in Blenders eigener `3D View`-Keymap — es braucht also keine
einzige neue Bindung, nur den Operator dahinter:

| Zug | Zeile in der Referenz | Wirkung |
| --- | --- | --- |
| Mittlere Maustaste ziehen | `MMB → view3d.rotate` | zwei Winkel um den Zielpunkt, Abstand bleibt |
| Shift + MMB ziehen | `Shift+MMB → view3d.move` | Ziel und Auge gemeinsam, in Weltunits pro Pixel |
| Strg + MMB ziehen | `Ctrl+MMB → view3d.zoom` | Abstand, exponentiell — rein und raus landet wieder da |
| Rad horizontal | `WheelLeft/Right → view3d.view_pan` | ein Schub, kein Zug |

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":1}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"press","x":440,"y":320,"button":"middle"}' \
               '{"op":"input.event","kind":"move","x":485,"y":340}' \
               '{"op":"input.event","kind":"release","x":485,"y":340,"button":"middle"}' \
               '{"op":"input.drain"}' | sculper --headless
# … "operator":"view3d.rotate","nav":"none","view_moved":true,
#    "view_yaw":-63.000,"view_pitch":35.938,"view_distance":6.403
```

45 Pixel nach rechts und 20 nach unten sind bei 0,4° pro Pixel −18° und +8° — die Zahlen stehen im
Bericht, weil „es hat sich gedreht" keine Prüfung ist. Vier Entscheidungen:

* **Der Zug wird von der Kamera aus gerechnet, mit der er begann** — nicht von der des letzten
  Ereignisses. Sonst driften hundert kleine Bewegungen woandershin als eine große, und wer zittert,
  landet woanders. Aus demselben Grund ist `Escape` gratis: die Startkamera liegt noch da.
* **Die Szene behält ihre Kamera.** Der Viewport rendert mit einer Kopie in der Anwendung; ein Blick
  nach hinten darf nicht die Einstellung ändern, die in einer Datei steht.
* **Pan rechnet in Weltunits pro Pixel**, aus Blickfeld und Bildhöhe — eine Pan-Rate, die den
  Zoomstand ignoriert, ist entweder nutzlos (nah dran) oder brachial (weit weg).
* **Das vertikale Rad zoomt nicht.** Blenders Factory-Keymaps binden im 3D-Fenster nur das
  *horizontale* Rad (`view3d.view_pan`); `WheelUp/Down` sind dort ungebunden. Eine Zoom-Zeile zu
  erfinden wäre die eine Bindung neben vier, die wir nicht erfunden haben — also steht `unhandled` im
  Bericht, und der Zoom liegt auf Strg+MMB, wo die Referenz ihn hat.

### Die Standardansichten sind auch nur Zeilen

Seit dem neunundvierzigsten Schritt kommt der Rest der Ansichten aus derselben Tabelle — und die
Shell hat **wieder genau eine eigene Zeile**, weil der Weg zurück in der Referenz steht:

| Taste | Zeile in der Referenz | Wirkung |
| --- | --- | --- |
| `Numpad 1` / `Strg` | `view3d.view_axis type=FRONT` / `BACK` | von vorn, von hinten |
| `Numpad 3` / `Strg` | `…=RIGHT` / `LEFT` | von rechts, von links |
| `Numpad 7` / `Strg` | `…=TOP` / `BOTTOM` | von oben, von unten |
| `Numpad 5` | `view3d.view_persportho` | orthografisch — **abgelehnt**, s.u. |
| `Home` | `view3d.view_all` | alles ins Bild |
| `Numpad .` | `view3d.view_selected` | die Auswahl ins Bild |
| `Numpad 0` | `view3d.view_camera` | durch die Kamera der Szene |

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":1}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"numpad1"}' \
               '{"op":"input.drain"}' | sculper --headless
# … "operator":"view3d.view_axis","view_yaw":-90.000,"view_pitch":0.000,"view_distance":6.403
```

Drei Details, die man sonst erst am Bild merkt:

* **Die Polansichten gehen nicht durch `orbit`.** Bei genau 90° sind Blickrichtung und Hochachse
  parallel, und das Bild ist undefiniert; `view_axis(TOP)` setzt darum die Hochachse auf `+Y` und den
  Pitch exakt auf 90 — kein Clamp bei 89,9°, der sichtbar keine Draufsicht ist.
* **`Home` zentriert auf eine Kugel, nicht auf eine Kiste.** Eine Kugel ist drehinvariant, also rahmt
  `view_all` aus jeder Richtung gleich ein; die Richtung, aus der man schaut, bleibt dabei erhalten
  (Rahmen ist Zoom plus Zielpunkt, kein Sprung auf eine Achse).
* **`Numpad 5` wird abgelehnt, nicht ignoriert.** Dieser Rasteriser ist perspektivisch; ein
  Orthografie-Schalter, der nichts tut, wäre schlimmer als ein „kann ich nicht" mit Namen
  (`view3d.view_persportho` im `refused`-Zähler).

Die eigene `sculper.view_reset`-Zeile aus dem achtundvierzigsten Schritt ist damit wieder weg: sie war
der Weg zurück, solange es `Numpad 0` nicht gab. Eine eigene Bindung, die die Referenz ausdrücken kann,
ist eine eigene Bindung zu viel.

### Die linke Maustaste ist eine Zeile

Bis zum neunundvierzigsten Schritt galt im Handler die Sonderregel „die linke Taste gehört der
Anwendung, alles andere der Keymap". Sie war ehrlich, aber falsch: die Referenz bindet die linke Taste
in einer **Werkzeug**-Keymap (`3D View Tool: …`), und ein Werkzeug ist eine Keymap, die vor der des
Editors liegt. Seit dem fünfzigsten Schritt ist sie genau das:

| Zeile in der Referenz | Argumente | Wirkung |
| --- | --- | --- |
| `3D View Tool: Select Box` — `LMB(CLICK_DRAG)` | — | Band, das die Auswahl **ersetzt** |
| `…` — `Shift+LMB(CLICK_DRAG)` | `mode="ADD"` | Band, das **hinzufügt** |
| `…` — `Ctrl+LMB(CLICK_DRAG)` | `mode="SUB"` | Band, das **wegnimmt** |
| `…` — `Ctrl+Shift+LMB(CLICK_DRAG)` | `mode="AND"` | Schnittmenge — **abgelehnt**, s.u. |
| `3D View Tool: Tweak` — `LMB` | `deselect_all`, `select_passthrough` | Klick/Band, das ersetzt |
| `…` — `Shift+LMB` | `deselect_all=false`, `toggle` | Klick/Band, das umschaltet |
| `3D View` — `RMB` | `deselect_all`, `select_passthrough` | derselbe Operator, rechte Taste |

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":1,"at_z":0}' \
               '{"op":"scene.add","primitive":"cube","size":1,"at_z":2.2}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"a"}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"press","x":440,"y":320,"ctrl":true}' \
               '{"op":"input.drain"}' | sculper --headless
# … "operator":"view3d.select_box","tool":"builtin.select_box","box_armed":false,"selection_count":2
```

Drei Dinge, die damit anders sind als vorher:

* **Das Verb steht in den Argumenten, nicht in unseren Modifier-Bits.** Vorher hat der Code aus
  `Shift`/`Alt` „hinzufügen/wegnehmen" gerechnet; jetzt liest `read_select_verb` die Zeile. `Ctrl`
  nimmt weg, weil `mode="SUB"` dort steht — und `Alt+Klick` tut **nichts mehr**, weil die Referenz
  diese Bindung nie hatte. Eine Regel, die wir erfunden haben, ist keine Kompatibilität.
* **Eine Presse, die kein `PRESS` will, ist der Anfang eines Zugs.** Beide Werkzeug-Keymaps binden die
  linke Taste als `CLICK_DRAG`, weil erst die Freigabe weiß, ob es ein Klick war. Der Handler fragt
  darum zweimal: erst `PRESS`/`ANY`, und nur wenn das schweigt, noch einmal als `Drag`. Ein Klick
  landet so in derselben Zeile wie ein Band, und `view3d.select_box` entscheidet beim Loslassen.
* **`Ctrl+Shift` (Schnittmenge) und `Strg+Ziehen` unter Tweak werden abgelehnt, nicht umgedeutet.**
  `mode="AND"` ist ein vierter Band-Verb, den dieser Marquee nicht hat, und unter Tweak fällt
  `Ctrl+LMB` auf die Editor-Zeile `view3d.select_lasso` durch. Beides steht mit Namen im
  `refused`-Zähler (`view3d.select_box` bzw. `view3d.select_lasso`) statt still etwas anderes zu tun.

`B` schaltet das Werkzeug **nicht** um: es bewaffnet ein Band für einen Zug (`box_armed`), das auch
außerhalb des Bildes beginnen darf und beim Anwenden auf das Bild geklippt wird. Das Werkzeug selbst
wechselt `set_tool` — der Aufruf, den das Werkzeug-Popup im nächsten Schritt benutzt. Ein Werkzeug ist
dort keine Flagge, sondern eine Keymap: `set_tool(Tool::kTweak)` nimmt die eine Ebene heraus und legt
die andere an die Front, hinter die eigene Zeile der Shell.

### Das Werkzeug-Popup ist eine Keymap, keine Liste

Seit dem einundfünfzigsten Schritt ist auch der Werkzeugwechsel eine Zeile: `Space` ist im
`Window`-Keymap `wm.toolbar`, und das Fenster, das sich öffnet, zeigt die Keymap **`Toolbar Popup`** —
fünf Bindings, alle `wm.tool_set_by_id` mit einem Werkzeug-Namen:

| Taste | Zeile | Werkzeug |
| --- | --- | --- |
| `L` | `wm.tool_set_by_id name="builtin.select_lasso"` | Lasso — **nicht in diesem Bau** |
| `M` | `… name="builtin.measure"` | Messen — **nicht in diesem Bau** |
| `Space` | `… name="builtin.cursor"` | 3D-Cursor — **nicht in diesem Bau** |
| `T` | `… name="builtin.transform"` | Transformieren — **nicht in diesem Bau** |
| `W` | `… name="builtin.select"` | **Tweak** — die Zeile, die es hier gibt |

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":1}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"space"}' '{"op":"input.drain"}' \
               '{"op":"frame.render"}' | sculper --headless
# … "operator":"wm.toolbar","toolbar":true …
# … "toolbar":true,"toolbar_rows":5,"hash":53f52d446403d2fd
```

Vier Details:

* **Die Reihenfolge ist die der Keymap, nicht eine, die wir gewählt hätten.** Die Fabrikdaten speichern
  `L, M, Space, T, W`; das Popup zeigt sie so. Eine sortierte Liste wäre schöner und wäre eine
  Behauptung über die Referenz.
* **Ein Werkzeug, das dieser Bau nicht hat, bleibt in der Liste** — gedimmt, mit seiner
  Referenz-Kennung (`builtin.transform`), und die Taste ist ein `refused` mit Namen statt eines
  stillen Nichts. Ein Popup, das nur zeigt, was funktioniert, versteckt genau die Lücke, die man sehen
  will.
* **Das Popup ist sichtbar und schließt sich.** Es ist ein Kasten über der Bildecke mit einer Zeile pro
  Werkzeug, der aktive Eintrag mit einem Balken in derselben Amber-Farbe wie eine Auswahl; Escape, ein
  gewählter Eintrag oder Fokusverlust schließen es. Ein Popup, das nach der Wahl offen bleibt, ist ein
  Modus, den man nicht sieht.
* **`Toolbar Popup` liegt zwischen der eigenen Zeile und dem Werkzeug** in der Keymap-Kette: `Space`
  öffnet (`Window`), `W` wählt (`Toolbar Popup`), und danach ist die linke Taste die des neuen
  Werkzeugs (`3D View Tool: Tweak` → `view3d.select`). Die Kette hat dann acht Ebenen statt sieben,
  und keine davon ist eine Sonderregel im Code.

### Der Zug gehört sich selbst: das Modal-Keymap

Seit dem zweiundfünfzigsten Schritt ist auch `Escape` keine Behauptung mehr. Während ein Band offen ist,
liegt die Keymap der Geste **vor** allem anderen — gefüllt aus der Referenz:

| Zeile in `Standard Modal Map` | Verb | Wirkung hier |
| --- | --- | --- |
| `Any+Esc` | `CANCEL` | `sculper.gesture_cancel` — Band verwerfen |
| `Any+Enter` | `APPLY` | `sculper.gesture_confirm` — Band dort anwenden, wo der Zeiger steht |
| `Any+NumpadEnter` | `APPLY` | dasselbe |
| `Any+LMB(ANY)` | `APPLY` | **nicht übernommen**, s.u. |
| `Any+LeftCtrl` / `RightCtrl` | `SNAP` / `SNAP_OFF` | **nicht übernommen** (kein Snapping) |

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":1}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"press","x":304,"y":78}' \
               '{"op":"input.event","kind":"move","x":579,"y":577}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"enter"}' \
               '{"op":"input.drain"}' | sculper --headless
# … "operator":"view3d.select_box","keymap":"3D View Tool: Select Box","modal":true
# … "operator":"sculper.gesture_confirm","keymap":"Sculper Modal","bands":1,"modal":false
```

Drei Details:

* **Dieselbe Taste, zwei Antworten — und die Antwort sagt, woher sie kommt.** `escape` ohne offene
  Geste fällt auf die eine eigene Zeile der Shell durch (`"keymap":"Sculper"`), mit offener Geste ist es
  der `CANCEL`-Eintrag der Modalkarte (`"keymap":"Sculper Modal"`). Beides ist ein Name im Bericht und
  keine Zeile im Handler.
* **Ein Verb, das dieser Bau nicht hat, wird nicht übernommen, sondern gezählt.** Snapping sind vier
  der acht Zeilen; eine Zeile zu übernehmen, deren Operator es nicht gibt, würde jeden `Strg`-Druck
  während eines Zugs zu einem `refused` machen — Lärm über ein Feature statt einer Antwort über eine
  Taste. `LMB(ANY) → APPLY` fehlt aus einem anderen Grund: das Band wird hier beim **Loslassen** der
  Taste angewendet, und ein Druck, der das auch täte, würde ein Rechteck anwenden, das sich noch nicht
  bewegt hat, und danach noch einmal beim Loslassen.
* **Die Ebene kommt und geht mit der Geste.** Sie wird beim Beginn eines Bands (oder Klicks) angelegt
  und beim Anwenden, Verwerfen oder Fokusverlust wieder entfernt; `modal` im Bericht sagt, ob sie
  gerade liegt, und die Kette hat dann acht Ebenen statt sieben — ganz vorn, vor der eigenen Zeile.

### Der erste Operator, der auf eine Taste wartet

Ein Band ist ein Modus, den man sieht. `G` ist einer, den man hört: die Taste geht los, der Zeiger
führt, und erst ein zweiter Druck entscheidet, ob die Bewegung bleibt. Bis jetzt hatte dieser Bau
keinen Operator, der eine **Zahl** verändert und dabei offen bleibt — und wieder braucht er dafür
keine einzige neue Bindung: `G` ist in Blenders `Object Mode` `transform.translate`, und die Karte,
die während des Zugs ganz oben liegt, heißt in der Referenz `Transform Modal Map`.

| Zeile in der Referenz | Verb | hier |
| --- | --- | --- |
| `Any+Esc`, `Any+RMB` | `CANCEL` | **übernommen** — die Vertices gehen exakt zurück |
| `Any+LMB`, `Any+Enter`, `Any+NumpadEnter`, `Any+Space` | `CONFIRM` | **übernommen** — die Bewegung bleibt |
| `X`, `Y`, `Z` sowie `Shift+X`, `Shift+Y`, `Shift+Z` | `AXIS_X…`, `PLANE_X…` | **übernommen** — `sculper.transform_axis` maskiert den Offset (s. „Eine Achse ist eine Maske") |
| `Any+Shift` (links und rechts) | `PRECISION` | **übernommen** — `sculper.precision` liest den Zustand der Taste; gedrückt ist der Weg ein Zehntel (s. „`Shift` hält den Zeiger an") |
| `PageUp` / `PageDown`, Rad, je mit `Shift` | `PROPORTIONAL_SIZE_UP/DOWN` | **übernommen** — `sculper.falloff` vergrößert/verkleinert die Falloff-Weite (s. „Der Falloff zieht die Nachbarn mit") |
| `Any+Ctrl` (links und rechts, Druck und Loslassen), `Shift+Tab` | `SNAP_INV_ON`, `SNAP_INV_OFF`, `SNAP_TOGGLE` | **übernommen** — `sculper.snap` rastet auf ein, `sculper.snap_toggle` schaltet die Einstellung (s. „`Ctrl` rastet ein") |
| `PageUp`/`PageDown`/Rad, je mit `Shift` (zweite Zeile) | `AUTOIK_CHAIN_LEN_UP/DOWN` | **nicht übernommen** (keine IK-Ketten) |
| `G`, `R`, `S` während des Zugs | `TRANSLATE`, `ROTATE`, `RESIZE` | **übernommen** — `sculper.transform_switch` übergibt den laufenden Zug an eine andere Transformation (s. „`G`, `R` und `S` wechseln mitten im Zug") |
| `C` | `CONS_OFF` | **übernommen** — `sculper.constraint_off` nimmt die Beschränkung zurück, die explizite *und* die automatische (s. „Die Achse, die der Hand folgt") |
| `Mittel`, `Shift+Mittel` | `AUTOCONSTRAIN`, `AUTOCONSTRAINPLANE` | **übernommen** — `sculper.autoconstrain` liest die Achse aus dem Zug ab (längste Komponente gewinnt, `Shift` nimmt die Ebene quer dazu) |
| `A`, `Ctrl+A`, `Alt+A` | `ADD_SNAP`, `REMOVE_SNAP` | **übernommen** — `sculper.snap_source` legt einen Punkt unter den Zeiger bzw. nimmt den nächsten weg (s. „Eine Quelle ist ein Punkt, kein Schritt") |
| `B` (zwei Zeilen auf einem Akkord) | `EDIT_SNAP_SOURCE_OFF/_ON` | **übernommen, als ein Schalter** — die Keymap hält die erste Zeile, `sculper.snap_source_edit` schaltet den Zustand, den die zweite nennt |
| `R` (zweite Zeile auf demselben Akkord) | `TRACKBALL` | **übernommen, über die `ROTATE`-Zeile** — eine Keymap hält einen Akkord einmal, also antwortet der Operator der ersten Zeile auf den zweiten Druck: `R` zweimal rollt die Drehung als Kugel (s. „`R` noch einmal: die Kugel") |
| `N` | `ROTATE_NORMALS` | **übernommen** — `sculper.rotate_normals` schaltet während einer Drehung, ob die Normalen mitdrehen (s. „`N` dreht die Normalen mit") |
| `Alt` (drei Zeilen auf einem Akkord) | `PASSTHROUGH_NAVIGATE`, `NODE_ATTACH_OFF/_ON` | **übernommen, eine von drei** — `sculper.passthrough_navigate` gibt während eines Zugs die Mitteltaste an die Navigation zurück; die beiden `NODE_ATTACH_*`-Zeilen bleiben gezählt, weil es keinen Node-Editor gibt, an dem sie etwas befestigen könnten (s. „`Alt` lässt die Navigation durch") |

Neununddreißig der 56 Zeilen werden gepusht, die anderen 17 **gezählt** — dieselbe Regel wie bei der
Geste: eine Zeile, deren Akkord schon vergeben ist, wäre toter Datensatz in einer Keymap, die vollständig
aussieht. Eine davon ist eine Ausnahme, die keine ist: `TRACKBALL` steht in der Referenz auf `R`, genau wie `ROTATE`,
und zwei Zeilen auf einem Akkord sind eine Zeile — die erste gewinnt. Sie wird also nicht gepusht und
zählt mit, aber sie ist deshalb nicht verloren: die *Zustand*antwort, die eine Keymap nicht geben kann,
gibt der Operator, den die erste Zeile ruft. Deshalb: eine Zeile zu übernehmen, deren Operator fehlt, macht aus jedem `Strg`-Druck während eines Zugs
ein `refused`, also Lärm über ein Feature statt einer Antwort über eine Taste. Drei Besonderheiten der
Karte: die sechs Achsenzeilen sind erst dazugekommen, als es den Operator gab, den sie rufen (s. „Eine
Achse ist eine Maske, kein Modus"); die zwei `PRECISION`-Zeilen teilen sich einen Operator und
unterscheiden sich nur in der Taste (s. „`Shift` hält den Zeiger an"); und die acht Falloff-Zeilen sind
**acht**, weil die Referenz auf jede `PageUp`-Taste *zwei* Zeilen legt (`AUTOIK_CHAIN_LEN_UP` und
`PROPORTIONAL_SIZE_UP`). Beide zu kopieren hiesse, die zweite unerreichbar zu machen — in einer Keymap
gewinnt die erste Zeile mit demselben Akkord —, also wird die IK-Zeile gezählt und nicht gepusht.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":1}' \
               '{"op":"frame.render"}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"input.event","kind":"key","key":"g"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":600,"y":300}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"enter"}' \
               '{"op":"input.drain"}' | sculper --headless
# … "operator":"transform.translate","keymap":"Object Mode","modal":true,"offset":{"x":0.000,"y":0.000,"z":0.000}
# … "operator":"transform.translate","keymap":"Object Mode","modal":true,"offset":{"x":0.955,"y":1.128,"z":0.231}
# … "operator":"sculper.gesture_confirm","keymap":"Sculper Transform","modal":false,"offset":{"x":0.000,…}
```

Vier Entscheidungen:

* **`G` steht in `Object Mode`, nicht in `3D View`** — und der Bericht sagt, welche Karte geantwortet
  hat. Das ist der Unterschied zwischen „die Taste funktioniert" und „die Taste funktioniert, weil ich
  sie irgendwo eingetragen habe": die Startbedingung ist eine Zeile der Referenz, die Maus führt in
  der Transform-Karte, und beide Namen stehen im Textkanal.
* **Die Szene selbst, nicht ihr Abbild.** Ein Move schreibt die Vertices der Szene, die die Sitzung
  hereingegeben hat — was danach `scene.info` liest, sind die verschobenen Zahlen, also etwas, das man
  speichern kann. Was das gefahrlos macht, steht im nächsten Abschnitt: eine Kopie der Szene von vor
  dem ersten Zug, aus der jeder Schritt gerechnet wird und die der Undo-Schritt wird.
* **Absolute Offsets.** Jedes Vertex wird aus `Original + Offset` gerechnet, nie aus dem letzten
  Stand. Zwanzig Züge und ein `Esc` landen **exakt** dort, wo der Move angefangen hat, und der
  bestätigte Move bleibt dabei stehen — mit aufsummierenden Deltas wäre nach ein paar hundert
  Bewegungen ein Tausendstel weg, und ein „exakt" wäre eine Behauptung statt eines Tests.
* **Der Bildschlüssel kommt aus der Szene.** Bisher veraltete nur die Kamera den Viewport-Cache. Ein
  Move, der die Kamera nicht anfasst, hätte also das alte Bild stehen lassen; `Scene::revision()`
  fließt jetzt in den Schlüssel, und der Zeiger bewegt das Modell, ohne dass irgendwo ein Cache von
  Hand weggeworfen wird. Ein Move ohne Auswahl ist ein `refused` mit Namen — und ein `LMB`, das den
  Move bestätigt, hinterlässt kein Band und keine offene Ebene, denn ein Klick, der etwas beendet,
  fängt nichts Neues an.

### Ein Schritt zurück, mit den Zahlen von vorher

Ein Editor, in dem man etwas verschieben und nicht zurücknehmen kann, ist eine Demo. `Ctrl+Z` ist in
der Referenz `ed.undo`, `Ctrl+Shift+Z` ist `ed.redo` — und beide stehen nicht in `Window`, sondern in
der Keymap `Screen`, die die Referenz hinter `Window` führt: die `KM_HIERARCHY`-Liste in Blenders
`keyconfig_utils`-Modul (Teil von `bpy_extras`) listet `Window` über `Screen`. Der Stapel hat damit
**sieben Ebenen**, und die hinterste ist die Referenz' eigene.

| Ebene | Zeilen | wovon übernommen |
| --- | --- | --- |
| `Screen` (unsere Kopie `Sculper Screen`) | 26 | **3**: `Ctrl+Z → ed.undo`, `Ctrl+Shift+Z → ed.redo`, `F9 → screen.redo_last` |

Dreiundzwanzig Zeilen werden **gezählt**, nicht gepusht — und aus einem Grund, der erst beim Lesen der
Tabelle auffällt: die Referenz bindet `Ctrl+Z` **zweimal** (`asset.catalog_undo` für das Asset-System,
danach `ed.undo`). Eine ungefilterte Kopie würde die erste Zeile antworten lassen und „nicht gebaut" auf
eine Taste sagen, die gebaut ist. (`F9` kam im Abschnitt „Was man gerade getan hat, bleibt einstellbar"
dazu; die Zahl in der Tabelle ist der Stand von heute, nicht der dieses Schritts.)

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":1}' \
               '{"op":"frame.render"}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"input.event","kind":"key","key":"g"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":600,"y":300}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"enter"}' \
               '{"op":"input.drain"}' \
               '{"op":"scene.info"}' \
               '{"op":"input.event","kind":"key","key":"z","ctrl":true}' \
               '{"op":"input.drain"}' \
               '{"op":"edit.redo"}' | sculper --headless
# … "operator":"sculper.gesture_confirm","keymap":"Sculper Transform","undo":1,"redo":0,"undo_label":"Move"
# … "min":{"x":0.455,"y":0.628,"z":-0.269}            <- die Szene der Sitzung ist die verschobene
# … "operator":"ed.undo","keymap":"Sculper Screen","undo":0,"redo":1,"undo_label":""
# … "redone":true,"undo":1,"redo":0,"label":"Move"
```

Fünf Entscheidungen:

* **Schnappschüsse, keine Befehle.** Ein Undo als Liste von Kommandos („verschiebe um v") ist kleiner
  und ist zugleich eine zweite Implementierung jedes Operators: das Rückwärts eines Moves muss genau
  dort richtig sein, wo das Vorwärts richtig ist. Ein Schnappschuss ist im schlimmsten Fall, den dieser
  Bau zulässt (400 000 Dreiecke), ein paar Megabyte und exakt richtig für jede Operation, die jemand
  später schreibt — auch für die, die ein Mesh verändert statt es zu verschieben. Wenn die Szenen groß
  genug sind, dass das der falsche Handel ist, ist es ein Handel mit einer Zahl dahinter; `history.h`
  ist der Kommentar, mit dem ein späterer Schritt streiten darf.
* **Eine Stufe ist eine Vertex-Stufe, und sie gilt nur für ein Dokument gleicher Form.** Der
  Schnappschuss enthält die Vertices jedes Objekts und sonst nichts — Kamera, Licht und Hintergrund
  gehören keinem Schritt, weil kein Schritt sie anfasst. Und wenn das Dokument seit der Stufe ein
  Objekt **dazubekommen** hat, wird die Stufe abgelehnt statt angewendet: ihre Vertices zurückzusetzen
  würde das gerade hinzugefügte Objekt löschen, und ein Undo, das Arbeit wegnimmt, die niemand
  rückgängig machen wollte, ist der eine Fehler, den ein Undo nicht machen darf. Deshalb sagt der
  Besitzer des Dokuments es auch selbst (`scene.add`, `scene.import`, `scene.reset` rufen
  `forget_history`) — und die Prüfung sitzt trotzdem im Stapel, nicht im guten Benehmen des Aufrufers.
* **Begrenzt, und die Grenze steht im Bericht.** `History::kDepth` = 32 Schritte, der älteste fällt
  unten heraus. Ein Undo-Stapel ohne Grenze ist ein Speicherleck, das der Nutzer mit einem Absturz im
  falschen Moment bezahlt; einer, der still aufhört zu schreiben, ist schlimmer. Die Tiefe steht in
  jedem `input.drain` (`"undo":1,"redo":0`), also muss niemand raten, wie weit `Ctrl+Z` reicht.
* **Ein Schritt pro Operation, nicht pro Pixel.** Der Schnappschuss wird beim Beginn des Moves
  genommen, aber erst beim Bestätigen zur Stufe; ein abgebrochener Move hinterlässt **keine**, und ein
  Move, der bestätigt wird ohne sich zu bewegen, auch nicht — sonst müsste man zweimal `Ctrl+Z` drücken,
  bevor irgendetwas passiert. Und `Ctrl+Z` *während* eines offenen Moves verwirft zuerst den Move (er
  war nie im Dokument) und nimmt dann die Stufe davor: sonst würde der offene Move seinen Offset auf
  eine Szene anwenden, die ihm gerade unter den Händen ersetzt wurde.
* **Undo fasst die Auswahl nicht an.** Blender legt Auswahl, Kamera und Werkzeug mit in die Stufen; hier
  sind es reine Geometrie-Stufen. Ein Undo, das den Blick zurückspringen lässt, ist das, worüber Leute
  sich beschweren, und eine Auswahl, die sich unter `Ctrl+Z` ändert, lässt „rückgängig" zwei Dinge
  gleichzeitig bedeuten. Was `set_scene` ankommt, ist ein **neues Dokument** — und mit ihm geht die
  Historie, weil eine Historie, die ihr Dokument überlebt, die Änderungen von jemand anderem
  rückgängig macht.

### Was man gerade getan hat, bleibt einstellbar

Ein Move ist bestätigt, und dann fällt auf: er war zwei Pixel zu weit. In Blender drückt man `F9`, und
die Zahlen der letzten Operation stehen in einem Kasten in der Ecke. `F9` ist hier die Referenzzeile
`screen.redo_last` aus `Screen` (Zeile 9 von 26), und der Kasten ist **kein neuer Schritt**: er schreibt
die Vertices der Operation aus ihren gemerkten Originalen plus einem Offset, den der Zeiger führt.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"g"}' \
               '{"op":"input.event","kind":"move","x":520,"y":330}' \
               '{"op":"input.event","kind":"key","key":"enter"}' \
               '{"op":"input.drain"}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"f9"}' \
               '{"op":"input.drain"}' \
               '{"op":"frame.render"}' | sculper --headless
# … "operator":"sculper.gesture_confirm","keymap":"Sculper Transform","undo":1,"last_operation":"translate"
# … "hash":"3740250dac9bb329","viewport_hash":"50af899fcea92d3e","redo_panel":false
# … "operator":"screen.redo_last","keymap":"Sculper Screen","modal_name":"redo_last","undo":1,
#    "offset":{"x":0.520,"y":0.508,"z":-0.016}
# … "hash":"7d9cb94a68ab75fd","viewport_hash":"50af899fcea92d3e","redo_panel":true,"redo_rows":4
```

Drei Entscheidungen:

* **Ein Schritt bleibt ein Schritt.** Der Undo-Stapel hält die Vertices von *vor* dem Move; ein
  einjustierter Move ist immer noch derselbe Move, also ist die Stufe nach dem Justieren immer noch
  richtig — und `Ctrl+Z` nimmt das Ganze zurück, nicht die halbe Justierung. `undo` bleibt deshalb bei
  `1`, während der Kasten offen ist. Eine Justierung, die eine zweite Stufe anlegte, würde `Ctrl+Z` zu
  einem Werkzeug machen, das man zweimal drücken muss, um einmal rückgängig zu machen.
* **`Esc` schließt den Kasten, nicht den Move.** Der Wert, zu dem `Esc` zurückkehrt, ist der Offset, mit
  dem der Kasten geöffnet wurde — nicht null. Ein Justier-Kasten, der beim Zumachen den Move wegwirft,
  wäre ein zweiter Undo-Knopf an einer Stelle, an der niemand einen erwartet.
* **Der Kasten steht unten links, der Werkzeug-Popup oben links.** Beide sind Kästen mit Zeilen, aber sie
  beantworten verschiedene Fragen („was war das?" gegen „was kommt als Nächstes?"), und zwei Kästen in
  einer Ecke sind zwei Kästen übereinander, sobald ein Move mit offenem `Space` bestätigt wird. Das Bild
  darunter bleibt dasselbe: `viewport_hash` ändert sich nicht, der Frame-`hash` schon — der Kasten ist im
  Frame und nicht im Modell.

Was `F9` **nicht** ist: ein zweiter Move. Der Kasten gehört der letzten Operation - einem Move, einer
Drehung oder einer Skalierung, und welche Zahl er zeigt, sagt die Operation selbst (siehe „Ein Kasten,
drei Zahlen") -, und sobald die Historie sich bewegt (`Ctrl+Z`, ein neues Dokument, eine neue
Transformation), ist er weg: `last_operation` ist dann leer, und der Bericht sagt das, statt einen
Kasten über eine Operation zu öffnen, die nicht mehr im Bild ist. Ein Schritt, der nichts bewegt hat,
hinterlässt ebenfalls keine einstellbare Operation: drei Nullen sind keine Zahlen, an denen jemand
dreht.

### Eine Achse ist eine Maske, kein Modus

`X` während eines Moves ist in Blender keine zweite Bewegung, sondern eine Frage an die, die schon
läuft: nur die x-Komponente zählt. Sechs Zeilen der `Transform Modal Map` stellen diese Frage —
`X`, `Shift+X`, `Y`, `Shift+Y`, `Z`, `Shift+Z` —, und bis zu diesem Schritt waren sie **gezählt**, weil
der Operator fehlte, den sie rufen. Jetzt gibt es ihn: `sculper.transform_axis` liest
`[["axis","X"]]` und optional `[["plane",true]]`, und der Bericht jedes Moves trägt den Zustand in
einem Feld `constraint` (`none`, `x`, `plane_x`, …).

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":1}' \
               '{"op":"frame.render"}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"input.event","kind":"key","key":"g"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":560,"y":330}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"x"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":620,"y":360}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"x","shift":true}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"enter"}' \
               '{"op":"input.drain"}' | sculper --headless
# … "operator":"transform.translate","keymap":"Object Mode","constraint":"none",
#    "offset":{"x":0.784,"y":0.772,"z":-0.016}
# … "operator":"sculper.transform_axis","keymap":"Sculper Transform","constraint":"x",
#    "offset":{"x":0.784,"y":0.000,"z":0.000}
# … "operator":"sculper.transform_axis","keymap":"Sculper Transform","constraint":"x",
#    "offset":{"x":1.272,"y":0.000,"z":0.000}
# … "operator":"sculper.transform_axis","keymap":"Sculper Transform","constraint":"plane_x",
#    "offset":{"x":0.000,"y":1.075,"z":-0.264}
# … "operator":"sculper.gesture_confirm","keymap":"Sculper Transform","constraint":"plane_x","undo":1
```

Vier Entscheidungen:

* **Eine Maske, kein Zweig.** Ein `TransformAxis` ist ein Wert, den `transform_axis_mask` in einen
  Vektor übersetzt — `kX` → (1,0,0), `kPlaneX` → (0,1,1) —, und der Offset ist das Produkt aus der
  Zeigerbewegung und dieser Maske. Der Move, der Justier-Kasten und der Bericht rechnen mit demselben
  Produkt, also gibt es auf die Frage „welche Komponenten zählen?" **eine** Antwort im Code statt drei
  Stellen, die sich einig sein müssen. Ein `switch` an jeder Stelle wäre die Einladung, an einer davon
  den Fall zu vergessen.
* **Dieselbe Taste lässt wieder los.** `X` zweimal heißt „frei", `X` dann `Y` heißt „y statt x" — die
  Regel der Referenz, und die einzige, unter der ein zweiter Druck auf dieselbe Taste nicht eine
  zweite, unsichtbare Einschränkung ist. Der Offset wird dabei **neu aus dem Zeiger** gerechnet, nicht
  aus dem alten Offset beschnitten: ein diagonal gezogener Move, der auf `X` ging, muss beim
  Zurücknehmen den diagonalen Weg wiederfinden, nicht zwei Nullen geerbt haben.
* **Die Einschränkung gehört zum Schritt.** Sie wird beim Bestätigen in die letzte Operation
  übernommen, `F9` öffnet den Kasten deshalb auf derselben Achse, und was der Zeiger dort justiert,
  bleibt in der Ebene von vorhin. Ein **neuer** Move startet frei: die Achse war die des Schritts, nicht
  ein Modus, den man irgendwo ausschalten muss.
* **Die Null ist eine Null.** `-0.016 * 0` ist in IEEE-754 `-0.0`, und das steht als `-0.000` im
  Bericht und als negative Null im Modell. Eine maskierte Komponente wird deshalb auf `+0.0` gesetzt,
  nicht multipliziert — die Prüfung im Headless-Test sucht ausdrücklich nach dem fehlenden Minus, weil
  ein Bericht, der `-0.000` zeigt, wie ein Rechenfehler aussieht.

Was **nicht** passiert: ausserhalb eines Moves ist `X` nicht unsere Taste, sondern die der Referenz
(`object.delete` in `Object Mode`) — die der nächste Abschnitt beantwortet. Die Achsenzeilen sind nur in
der Ebene aktiv, die der Move selbst auflegt — dieselbe Karte, aus der sie stammen.

### Der Falloff zieht die Nachbarn mit

Bis hierher bewegte ein Move die gewählten Objekte und sonst nichts. In Blender zieht Proportional
Editing die **Umgebung** mit: was nahe am Griff liegt, kommt fast ganz mit, was am Rand des Radius
liegt, gar nicht, und dazwischen fällt das Gewicht nach einer Kurve. `O` in `Object Mode` schaltet das
ein — `wm.context_toggle` mit `tool_settings.use_proportional_edit_objects`, eine Referenzzeile, die es
in der Keymap schon gab und hinter der bis jetzt nichts stand —, und acht Zeilen der
`Transform Modal Map` stellen den Radius ein: `PageUp`/`PageDown` und das Rad, jede mit und ohne
`Shift`.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"scene.add","primitive":"cube","size":1,"at_x":1.5}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"frame.render"}' \
               '{"op":"tool.proportional","enabled":true,"size":3}' \
               '{"op":"input.event","kind":"key","key":"g"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":560,"y":330}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"pageup"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"enter"}' \
               '{"op":"input.drain"}' \
               '{"op":"edit.redo_last"}' | sculper --headless
# … "proportional":true,"falloff":3.000
# … "operator":"transform.translate","keymap":"Object Mode","proportional":true,"falloff":3.000,
#    "offset":{"x":0.784,"y":0.772,"z":-0.016}
# … "operator":"sculper.falloff","keymap":"Sculper Transform","falloff":3.300
# … "operator":"sculper.gesture_confirm","keymap":"Sculper Transform","undo":1
# … "adjustable":true,"proportional":true,"falloff":3.300,"offset":{"x":0.784,"y":0.772,"z":-0.016}
```

Vier Entscheidungen:

* **Das Gewicht gehört zum Vertex, nicht zum Objekt.** Der zweite Würfel wird nicht als Ganzes
  mitgeschoben — seine nahe Seite kommt weiter mit als seine ferne, und der Test misst genau das: die
  Reiselänge jedes Vertex ist `|Offset| · weight(Abstand)`, und sie fällt monoton. Eine Falloff, die ein
  Objekt starr verschiebt, wäre eine zweite Auswahl statt einer Kurve.
* **`O` ist ein Werkzeugzustand, kein Modus des Moves.** Der Move kopiert beim Start, was `O` gesetzt
  hat, und behält es: `O` mitten im Zug gehört dem nächsten. Das ist die Referenz — ihr Transform liest
  seinen Zustand beim Invoke —, und es ist die einzige Lesart, unter der ein Tastendruck während des
  Ziehens nicht rückwirkend die Geometrie umformt.
* **Eine Stufe, auch mit Falloff.** Der Undo-Schnappschuss ist die ganze Szene, also nimmt `Ctrl+Z` die
  Nachbarn mit zurück — geprüft über den Bild-Hash: derselbe Hash vor dem Zug, nach dem Zug mit Falloff
  ein anderer, nach `edit.undo` wieder der erste. `F9` öffnet den Kasten mit demselben Radius, und
  `Esc` nimmt die im Kasten gedrehte Weite **mit** dem Offset zurück.
* **Das Rad läuft rückwärts.** Die Referenz bindet `WHEELDOWNMOUSE` an `PROPORTIONAL_SIZE_UP` und
  `WHEELUPMOUSE` an `PROPORTIONAL_SIZE_DOWN`; das ist keine Verwechslung, die man glattbügeln dürfte,
  sondern die Zeile, die im Bericht als `up`/`down` ankommt. Der Schritt ist multiplikativ (×1,1) und
  an beiden Enden geklemmt (0,01 bis 100 Einheiten) — eine gehaltene Taste läuft ins Minimum, nicht in
  die Unendlichkeit.

Was dieser Schritt **nicht** tut: er verschiebt keine Vertices *innerhalb* eines gewählten Objekts
gegeneinander, weil eine Auswahl in diesem Bau ein Objekt ist und kein Vertex-Set. Was er tut, ist die
eine Aussage, die daraus folgt: alles ausserhalb der Auswahl, das in Reichweite liegt, bewegt sich
anteilig — und `pageup`/`pagedown` sowie das Rad ändern genau diese Reichweite.

### `Shift` hält den Zeiger an

Ein Zug von zwanzig Pixeln ist am ganzen Objekt zu viel, wenn das Objekt zwei Zentimeter groß ist: in
Blender hält man `Shift`, und derselbe Weg bewegt ein Zehntel. Das sind die zwei `PRECISION`-Zeilen der
`Transform Modal Map` (`LEFT_SHIFT` und `RIGHT_SHIFT`, beide `any`), und sie sind der erste Operator
dieses Baus, der nicht auf einen **Druck** hört, sondern auf den **Zustand** einer Taste.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"g"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":600,"y":300}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"leftshift"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"keyup","key":"leftshift"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"enter"}' \
               '{"op":"input.drain"}' | sculper --headless
# … "operator":"transform.translate","keymap":"Object Mode","precision":false,"offset":{"x":0.955,"y":1.128,"z":0.231}
# … "operator":"sculper.precision","keymap":"Sculper Transform","precision":true,
#    "offset":{"x":0.096,"y":0.113,"z":0.023}
# … "operator":"sculper.precision","keymap":"Sculper Transform","precision":false,
#    "offset":{"x":0.955,"y":1.128,"z":0.231}
# … "operator":"sculper.gesture_confirm","keymap":"Sculper Transform","precision":false,"undo":1
```

Vier Entscheidungen:

* **Der Zustand, nicht der Druck.** Die Zeilen sind in der Referenz `ANY`, also beschreibt der Operator
  das, was die Taste *tut*, während sie unten ist: Druck und Auto-Repeat heissen «an», Loslassen heisst
  «aus». Ein Skriptaufruf ohne Ereignis wird deshalb mit `kUnknown` abgelehnt — ein geratenes «an»
  würde den nächsten Zug zehnmal langsamer machen, und niemand sähe, warum.
* **Der Offset wird neu gerechnet, nicht nachträglich skaliert.** Der Faktor sitzt in `offset_for`, der
  einen Antwort, die Move, Justier-Kasten und Bericht gemeinsam benutzen. Also springt das Objekt in dem
  Moment auf ein Zehntel, in dem `Shift` hinuntergeht — und beim Loslassen wieder hinaus, ohne dass die
  Maus losgelassen wird. Ein Faktor, der erst auf die *nächsten* Ereignisse wirkt, wäre eine Taste, die
  man zweimal drücken muss, um zu sehen, dass sie etwas tut.
* **Der Zustand stirbt mit der Operation.** `Enter`, `Esc` und das Schliessen des `F9`-Kastens setzen
  ihn zurück: ein Move, der mit gehaltener Taste bestätigt wurde, macht den nächsten nicht dauerhaft
  fein. Und ein `G` **während** `Shift` schon unten ist, beginnt frei — die Karte sieht den Druck eines
  Modifiers, nicht seinen Zustand, und die Referenz liest ihren Transform-Zustand beim Invoke.
* **Der Kanal kann jetzt «loslassen».** `input.event` kennt `kind` `keyup` und die Tastnamen
  `leftshift`/`rightshift`; ohne ein Release hätte jeder Test dieser Zeilen die Taste für immer unten.
  Der Bericht von `input.drain` und `edit.redo_last` trägt `precision`, damit «die Taste ist noch unten»
  nachprüfbar ist und nicht nur im Bild steht.

Was **nicht** passiert: `Shift` allein ist ausserhalb des Moves keine Taste dieses Baus (die Referenz
bindet `PRECISION` nur in der Transform-Karte), und `Shift+G` öffnet keinen Move — dafür bräuchte die
Karte eine eigene Zeile, und die hat sie nicht. Der Faktor ist Blenders: ein Zehntel.

### `R` dreht um die eigene Mitte

Bewegen war die halbe Transformation. Die andere Hälfte ist eine Taste, die in der Referenz seit dem
ersten Tag in `Object Mode` steht: `R` → `transform.rotate` — bis eben war die Antwort darauf
`refused`. Der Sprung ist kleiner, als er aussieht: es ist **dieselbe Modalkarte**. `Esc`, `Enter`,
`X`/`Y`/`Z`, `Shift` und das Rad bedeuten dasselbe; was sich ändert, ist was der Zeiger *schreibt*.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"r"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":560,"y":300}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":560,"y":420}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"leftshift"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"keyup","key":"leftshift"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"enter"}' \
               '{"op":"input.drain"}' | sculper --headless
# … "operator":"transform.rotate","keymap":"Object Mode","modal_name":"rotate","angle":0.000
# … "operator":"transform.rotate","keymap":"Object Mode","modal_name":"rotate","angle":0.000
# … "operator":"transform.rotate","keymap":"Object Mode","modal_name":"rotate","angle":51.040
# … "operator":"sculper.precision","keymap":"Sculper Transform","precision":true,"angle":5.104
# … "operator":"sculper.precision","keymap":"Sculper Transform","precision":false,"angle":51.040
# … "operator":"sculper.gesture_confirm","keymap":"Sculper Transform","undo":1,"angle":0.000
```

Vier Entscheidungen:

* **Die Mitte ist die Auswahl, nicht der Zeiger.** Der Drehpunkt ist der Mittelwert der gewählten
  Vertices - derselbe Punkt, den schon der Falloff benutzt - und er wird mit derselben Kamera auf die
  Bildebene projiziert, mit der der Viewport zeichnet. Ohne diese Projektion wäre „der Winkel der Hand"
  nur eine Behauptung: der Test legt den Zeiger mit `render::project_point` ein Viertel Umdrehung
  entfernt hin und liest die neunzig Grad aus dem Bericht zurück.
* **Der Winkel wird in Schritten gezählt, nicht absolut.** Ein Punkt um einen anderen kennt seinen
  Winkel nur modulo einer Umdrehung; die Differenz zwischen zwei Ereignissen ist die kurze Richtung,
  und aufsummiert wird sie zur Umdrehung. Deshalb darf eine Hand zweimal im Kreis gehen, und deshalb
  springt nichts, wenn sie hinter dem Drehpunkt die Naht kreuzt.
* **Erst der Blick, dann `X`/`Y`/`Z`.** Ohne Taste dreht `R` um die Blickachse - das ist Blenders
  Vorgabe und die einzige Achse, die in jeder Ansicht sichtbar ist. `X`, `Y` und `Z` nennen eine
  Weltachse; die `Shift`-Zwillinge (`PLANE_X`…) nennen für eine Drehung dieselbe Achse, denn eine
  Drehung *in* einer Ebene ist eine Drehung um ihre Normale. Die Achse ist damit der Zustand, den der
  Bericht als `constraint` führt.
* **`Shift` teilt den Winkel, `Esc` nimmt ihn ganz zurück, `F9` justiert ihn.** Die Präzisionszeile
  wirkt über denselben Faktor wie beim Verschieben (ein Zehntel), weil der Winkel aus dem aufsummierten
  Handwinkel neu gerechnet wird. `Enter` legt **eine** Stufe in den Undo-Stapel (`Rotate`), `Esc` stellt
  jeden Vertex bitgenau zurück. `F9` öffnet danach den Justier-Kasten auf dem angewandten Winkel, und
  der Kasten hat für eine Drehung **eine** Zeile `Angle` statt drei Achsen (siehe „Ein Kasten, drei
  Zahlen" weiter unten). Bis Schritt 62 schwieg `F9` hier - die Lücke ist geschlossen.

Mit Proportional Editing dreht sich die Umgebung anteilig mit: das Gewicht des Falloffs skaliert den
**Winkel**, nicht den Abstand. Ein Nachbar am Rand des Radius dreht sich um nichts, einer am Drehpunkt
um alles, und alle behalten ihren Abstand zur Mitte - ein Nachbar, der näher käme, wäre eine Skalierung
und keine Drehung. Der Bericht trägt den Winkel als `angle` in `input.drain`; `offset` bleibt bei einer
Drehung null, weil eine Drehung keine Verschiebung ist.

### `S` skaliert um die eigene Mitte

Die dritte Transformation ist die, für die die Achsenmaske geschrieben wurde: `S` → `transform.resize`
in `Object Mode`. Ihre Zahl ist ein **Verhältnis** — wie weit die Hand jetzt vom Drehpunkt entfernt ist,
geteilt durch die Entfernung, in der sie war, als die Taste runterging. Absolut wie der Offset und
nicht aufsummiert wie der Winkel: ein Verhältnis zweier Abstände hat keine Naht, an der etwas springen
könnte.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"s"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":560,"y":300}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":560,"y":420}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"leftshift"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"keyup","key":"leftshift"}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"enter"}' \
               '{"op":"input.drain"}' | sculper --headless
# … "operator":"transform.resize","keymap":"Object Mode","modal_name":"scale","factor":1.000
# … "operator":"transform.resize","keymap":"Object Mode","modal_name":"scale","factor":1.000
# … "operator":"transform.resize","keymap":"Object Mode","modal_name":"scale","factor":1.236
# … "operator":"sculper.precision","keymap":"Sculper Transform","factor":1.024,"precision":true
# … "operator":"sculper.precision","keymap":"Sculper Transform","factor":1.236,"precision":false
# … "operator":"sculper.gesture_confirm","keymap":"Sculper Transform","undo":1,"factor":1.000
```

Vier Entscheidungen:

* **Ein Verhältnis, kein Zuwachs.** Der Faktor ist `radius / start_radius`, beides in Pixeln des
  Bildes gemessen (dieselbe Projektion wie bei der Drehung). Ein Handgriff, der auf dem Drehpunkt
  beginnt, hätte nichts zu teilen — dann ist der Bezug ein Pixel des Bildes, die kleinste Distanz, die
  das Fenster ausdrücken kann, statt einer Division durch null.
* **Die Maske ist hier die ganze Antwort.** `X` skaliert eine Komponente, `Shift+X` die zwei der Ebene
  (`transform_axis_mask` liefert genau den Vektor, den `scaled_around` pro Komponente liest), und der
  Faktor bleibt — er hängt nicht davon ab, welche Komponenten ihm folgen dürfen. Das ist die Stelle, an
  der die Achsenzeilen der Modalkarte am wenigsten überraschen.
* **`Shift` teilt den Abstand zur Eins, nicht den Faktor.** Aus zweifacher Größe wird 1,1 — nicht 0,2.
  Die Auswahl kann damit nicht durch eine gehaltene Taste auf null schrumpfen oder sich umstülpen, und
  die Regel ist dieselbe wie beim Verschieben (ein Zehntel) und beim Drehen (ein Zehntel).
* **Eine Stufe, und `F9` justiert sie.** `Enter` legt eine Stufe `Scale` in den Undo-Stapel, `Esc`
  stellt jeden Vertex bitgenau zurück — und `F9` öffnet den Justier-Kasten auf dem angewandten Faktor,
  mit **einer** Zeile `Factor`. Der Kasten skaliert weiter um dieselbe Mitte, mit derselben Maske und
  demselben Falloff wie der Zug, weil er den Schritt durch dieselben Schreiber schickt (siehe „Ein
  Kasten, drei Zahlen").

Mit Proportional Editing skaliert das Falloff-Gewicht den **Faktor** pro Vertex: `1 + (f−1)·weight`.
Der Nachbar am Drehpunkt wächst mit, der am Rand bleibt, wie er ist, und die Richtung vom Drehpunkt
bleibt für jedes Vertex dieselbe — skaliert würde sonst der Abstandsvektor selbst, und ein Vertex im
Drehpunkt bewegte sich nie. Der Bericht trägt den Faktor als `factor` in `input.drain`; `offset` und
`angle` bleiben bei einer Skalierung null.

### Ein Kasten, drei Zahlen

`F9` war bis Schritt 62 ein Kasten für Moves: seine drei Zeilen hiessen `X`, `Y`, `Z`. Für eine Drehung
und eine Skalierung gab es deshalb nur eine ehrliche Antwort - „nichts zu justieren" (`last_operation`
leer, `adjustable:false`) -, denn ein Kasten, der einen Winkel über Kästchen namens `Y` justiert, ist ein
Kasten über die falsche Operation. Seit Schritt 63 **sagt der Schritt, was er ist**, und der Kasten
richtet sich danach:

* **`TransformKind` statt drei Zustände.** Die letzte Operation trägt neben ihren Objekten, ihrer Achse
  und ihrem Falloff ein `kind` - `kTranslate`, `kRotate` oder `kScale` - und einen Namen
  (`transform_kind_name`: `translate`, `rotate`, `resize`, genau die Namen der Referenzzeilen). Der
  Bericht liest weiter nur `last_operation`; *was* darin steht, entscheidet, welche Zahl der Kasten
  zeigt.
* **Eine Zeile für eine Zahl, drei für einen Vektor.** Der Kasten behält seine vier Zeilen (Titel plus
  drei), weil ein Kasten, dessen Höhe sich mit der Operation ändert, bei jedem `F9` das Bild darunter
  verschiebt. Was sich ändert, ist der Inhalt: bei einem Move drei Achsen, bei einer Drehung `Angle` in
  Grad, bei einer Skalierung `Factor`, und die beiden Zeilen, die keine Zahl tragen, sind leer statt
  erfunden. Ein Faktor von 1,236 in einem Kästchen `Y` wäre eine Zahl an der falschen Stelle.
* **Ein Zug, drei Ableitungen.** Der Zeiger rechnet nicht „den alten Wert plus etwas", sondern leitet
  den neuen Wert aus seinem Stand ab, und zwar je nach Art: ein Move nimmt die zurückgelegte Strecke
  (`offset_for`, mit `Shift` als Zehntel und der Achsenmaske), eine Drehung den Winkelunterschied
  zwischen dem Stand beim Öffnen und jetzt (die kurze Richtung, normiert auf ±π), eine Skalierung das
  Verhältnis der beiden Abstände zum Drehpunkt. Weil abgeleitet und nicht aufsummiert wird, landet `Esc`
  auf dem Wert, mit dem der Kasten geöffnet wurde, und nicht auf einem Rundungsrest.
* **Der Faktor skaliert das Verhältnis, nicht den Faktor.** Beim Skalieren ist der Schritt schon eine
  Skalierung, also teilt `Shift` im Kasten die *Änderung seit dem Öffnen*: `base · (1 + (r−1)/10)`,
  nicht `1 + (f−1)/10`. Der Unterschied ist sichtbar, sobald der Schritt nicht bei 1,0 beginnt - und die
  Regel ist dieselbe wie im Zug: die Hand wird zehnmal feiner, sie springt nicht auf einen anderen Wert.
* **Die Achse gehört zum Schritt, nicht zur Kamera.** `R` ohne Weltachse dreht um den Blick - und der
  Blick ist damit Teil des Schritts, also merkt er sich die Achse beim Bestätigen. Wer danach die
  Kamera dreht (`Numpad1`) und dann `F9` drückt, bekommt denselben Schritt und keine zweite Drehung um
  eine andere Achse: das Öffnen des Kastens bewegt keinen Vertex. `X`/`Y`/`Z` im Kasten wählen weiterhin
  eine Weltachse, weil eine Weltachse nicht davon abhängt, wo die Kamera steht.
* **Dieselben Schreiber, dieselbe Achse, derselbe Falloff.** Der Kasten ruft `apply_last_operation()`,
  und das ist derselbe Weg, den die Transformationen selbst nehmen (`apply_weighted`, `apply_rotation`,
  `apply_scale`) - mit der Achse, die der Schritt beim Bestätigen trug, und mit seinem Radius. `X` im
  Kasten wechselt die Achse einer Drehung und die Maske einer Skalierung (die Zahl bleibt, die Richtung
  ändert sich), `PageUp`/`PageDown` und das Rad ändern den Falloff des Schritts, und `Esc` nimmt beides
  mit zurück, weil beides zum Schritt gehört.
* **Der Bericht trägt die Zahl, um die es geht.** `edit.redo_last` meldet jetzt auch `angle` und
  `factor` (neben `offset`), sodass ein Skript den Kasten lesen kann, ohne ein Bild zu brauchen:

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"r"}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":560,"y":300}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":560,"y":420}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"enter"}' '{"op":"input.drain"}' \
               '{"op":"edit.redo_last"}' \
               '{"op":"input.event","kind":"move","x":480,"y":420}' '{"op":"input.drain"}' \
               '{"op":"edit.redo_last"}' | sculper --headless
# … "modal_name":"rotate","angle":51.040 …
# … "last_operation":"rotate","undo":1 …
# … "adjustable":true,"redo_panel":true,"operation":"rotate","angle":51.040 …
# … "redo_panel":true,"last_operation":"rotate","undo":1,"angle":80.467 …   (der Zeiger dreht weiter)
# … "redo_panel":false,"adjustable":true,"undo":1 …                          (der Kasten schliesst)
```

Die Stufe bleibt dabei **eine**: der Kasten schreibt dieselben Objekte aus ihren Originalen neu, also
ist `undo` während des Justierens weiter `1`, und `Ctrl+Z` nimmt die ganze Drehung zurück - nicht die
Justierung.

### `Ctrl` rastet ein

Die fünf letzten Zeilen der `Transform Modal Map`, die bis hierher gezählt wurden, sind das Snapping:
`SNAP_INV_ON` und `SNAP_INV_OFF` auf `LeftCtrl` und `RightCtrl` (je Druck und Loslassen) und
`SNAP_TOGGLE` auf `Shift+Tab`. Zwei Operatoren tragen sie — `sculper.snap` und `sculper.snap_toggle` —,
und das Wort, das die ganze Gestaltung bestimmt, steht in der Referenz selbst: **`INV`**, invertieren.

* **`Ctrl` schaltet nicht ein, es dreht um.** Snapping ist eine *Einstellung* (`snap_enabled`, per
  `Shift+Tab`) und ein *Tastenzustand* (`Ctrl`); in Kraft ist beides zusammen, per Exklusiv-Oder. Wer
  Snapping eingeschaltet hat, hält `Ctrl`, um frei zu ziehen — und wer es ausgeschaltet hat, hält
  `Ctrl`, um einzurasten. Der Bericht trägt beide Felder (`snap`, `snap_enabled`), weil „an" hier zwei
  verschiedene Dinge heißen kann.
* **Drei Raster, nicht eins.** Eine Verschiebung rastet auf ganze Welteinheiten (`kSnapStep`), eine
  Drehung auf fünf Grad (`kSnapAngleDegrees`), eine Skalierung auf Zehntel (`kSnapFactorStep`) — die
  Vorgaben der Referenz, und drei Zahlen, weil ein Weltmeter, fünf Grad und ein Zehntel Faktor keine
  Vielfachen voneinander sind. Der Faktor bleibt dabei **mindestens** ein Zehntel: eine gerastete
  Skalierung auf null würde die Auswahl zu einem Punkt machen, aus dem keine Hand sie zurückzieht.
* **Gerastet wird, wo die Zahl *entsteht*.** `snap_to` sitzt in der Ableitung aus dem Zeiger (und in den
  Gettern, die das Bild liest), nicht im Bericht: der Offset, den `input.drain` druckt, ist derselbe, den
  die Vertices tragen — ein Bericht, der rundet, was das Bild nicht rundet, wäre zwei Wahrheiten. Weil
  die Zahl aus dem Zeigerstand neu entsteht und nicht aufsummiert wird, bringt das Loslassen von `Ctrl`
  die freie Bewegung aus **derselben** Zeigerposition zurück.
* **Der Tastenzustand stirbt mit der Operation, die Einstellung nicht.** `Enter` und `Esc` setzen
  `snap_inverted` zurück (wie `Shift` es mit `precision` tut) — die Einstellung überlebt, weil sie eine
  Werkzeugeinstellung ist. `Shift+Tab` liegt allerdings **nur** in der Modalkarte der Transformation,
  also lässt sich die Einstellung auch nur während eines Zugs umschalten; das ist die Referenz, nicht
  eine Auslassung.
* **Der Justier-Kasten rastet mit.** `F9` benutzt dieselbe Ableitung, also gilt dieselbe Regel auch im
  Kasten: `Ctrl` während des Ziehens rastet den Winkel oder den Faktor des Schritts, und `Esc` findet
  den Wert beim Öffnen bitgenau wieder (`undo` bleibt `1`).

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"g"}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":520,"y":330}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"leftctrl"}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"keyup","key":"leftctrl"}' '{"op":"input.drain"}' | sculper --headless
# … "operator":"transform.translate","snap":false,"offset":{"x":0.520,"y":0.508,"z":-0.016}
# … "operator":"sculper.snap","snap":true,"offset":{"x":1.000,"y":1.000,"z":0.000}
# … "operator":"sculper.snap","snap":false,"offset":{"x":0.520,"y":0.508,"z":-0.016}
# … eine Drehung: "angle":20.892 → mit Ctrl "snap":true,"angle":20.000
```

### `G`, `R` und `S` wechseln mitten im Zug

Die drei Zeilen, die eine *Transformation* nennen statt einer Zahl, standen bis hierher als gezählt im
Bericht: `TRANSLATE`, `ROTATE` und `RESIZE`, also `G`, `R` und `S` **während** schon eine Transformation
läuft. Sie sind jetzt ein Operator — `sculper.transform_switch` mit einem `mode`-Argument, genau die Form,
die schon die sechs Achsenzeilen haben —, und die Regel, die er durchsetzt, ist in einem Satz sagbar:
**der Zug wechselt die Art, nicht den Ausgangspunkt.**

* **Das Bild, wie es steht, wird der neue Anfang.** Beim Wechsel werden die Vertices, wie sie gerade
  dastehen, zu den neuen Originalen; die Zahl der neuen Art startet bei ihrem Neutralwert (Offset null,
  Winkel null, Faktor eins). Deshalb *springt* der Wechsel nicht: `reapply_move` schreibt bei einem
  neutralen Wert die Originale wortwörtlich zurück, statt `pivot + (vertex − pivot)` zu rechnen — das ist
  nicht immer dieselbe Bitfolge, und ein Wechsel darf das Modell nicht um einen Rundungsschritt bewegen.
  Dieselbe Regel folgt schon ein zweites `G`: es liest die Originale ebenfalls neu.
* **Die Mitte zieht mit.** Ein Wechsel rechnet den Drehpunkt aus den neuen Originalen neu, also aus dem
  Bild, wie es steht — eine Verschiebung, die von einer Drehung gefolgt wird, dreht das *verschobene*
  Objekt um seine eigene Mitte und nicht um die, an der der Zug einmal begann.
* **Eine Stufe, ein `Esc`, ein `Ctrl+Z`.** Der Schnappschuss der Sitzung wird beim Wechsel *nicht*
  angefasst; `Enter` legt also eine Stufe an, deren Name die Art ist, in der der Zug endete
  (`"undo_label":"Scale"`), und `Ctrl+Z` nimmt Verschiebung, Drehung und Skalierung zusammen zurück.
  `Esc` stellt aus demselben Schnappschuss wieder her — nicht aus den Originalen, die der Wechsel
  inzwischen neu geschrieben hat; ein `Esc`, das nur die letzte Art zurücknähme, wäre ein halbes `Esc`.
* **Ein gewechselter Zug, der neutral endet, ist trotzdem eine Stufe.** Die Zahl der aktuellen Art sagt
  nur, was *sie* getan hat; ob die Hand überhaupt etwas getan hat, sagt ein Merkmal der Sitzung
  (`baked`). Ohne das wäre „`G`, ziehen, `R`, `Enter`" eine Bewegung ohne Undo-Stufe.
* **Die Achse bleibt, weil sie der Sitzung gehört.** `X` beschränkt den Move auf eine Achse und danach
  die Drehung auf dieselbe — eine andere Maske mit demselben Namen, und derselbe Zustand im Bericht
  (`constraint`).

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"g"}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":520,"y":330}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"r"}' '{"op":"input.drain"}' | sculper --headless
# … "modal_name":"translate","offset":{"x":0.520,"y":0.508,"z":-0.016}
# … "operator":"sculper.transform_switch","modal_name":"rotate","offset":{"x":0.000,"y":0.000,"z":0.000}
```

### `R` noch einmal: die Kugel

Die Referenz hat in ihrer `Transform Modal Map` **zwei** `R`-Zeilen: `ROTATE` und, direkt dahinter,
`TRACKBALL`. Eine Keymap hält einen Akkord einmal — die erste passende Zeile gewinnt, dieselbe Regel, die
schon die IK-Zeilen kostet —, also wird `TRACKBALL` gezählt und nicht gepusht. Sie ist trotzdem
erreichbar, weil die Antwort nicht in der Tabelle liegen muss: `R` **während** schon eine Drehung läuft
ist der zweite Druck, und der Operator, den die `ROTATE`-Zeile ruft, liest ihn. Aus der flachen Drehung
(„das Bild dreht sich in der Bildschirmebene") wird eine **Kugel**, die unter der Hand rollt.

* **Die Achse liegt in der Bildebene, nicht auf ihr.** Eine flache Drehung dreht um die Blickrichtung —
  deshalb bleibt das Bild dabei stehen und dreht sich nur. Die Kugel dreht um die Achse, die *quer* zum
  Zug liegt: nach rechts ziehen rollt um das Bild-Oben, nach unten ziehen kippt die Oberseite zum
  Betrachter. Dieselbe Achse in Weltkoordinaten, ein Test, der sie gegen `forward` prüft (Skalarprodukt
  null), und einer, der sie gegen das Bild-Oben prüft (Skalarprodukt eins).
* **Ein Radius, ein Viertel Umlauf.** Der Radius ist die halbe kürzere Viewport-Kante; ein Zug um einen
  Radius rollt die Kugel um 90°. Das ist die einzige Zahl, die die Kugel außer dem Zug braucht — und sie
  macht sie *absolut*: der Winkel ist der Abstand vom Punkt, an dem die Kugel gegriffen wurde. Ein Zug
  zurück an diesen Punkt ist wieder null und **dasselbe Bild, Bit für Bit**; kein Aufsummieren kann
  driften.
* **Snapping und `Shift` sind dieselben zwei Griffe.** Der Rollwinkel rastet auf die Fünf-Grad-Zeile und
  wird mit `Shift` gezehntelt, weil er ein Winkel ist wie jeder andere — die beiden Regeln aus den
  Schritten 63 und 64 gelten unverändert, ohne eine Zeile Sonderfall.
* **`X` schlägt die Kugel.** Eine Achsenbeschränkung ist eine Entscheidung über das Modell, die Kugel nur
  die Art, wie die Hand sie fährt: `X` während einer Kugel heißt weiter „um X", und der Test beweist es
  an den Vertices (der Arm-Anteil entlang X bleibt) statt am Feld.
* **Ein Wechsel bäckt, in beide Richtungen.** `R` ein drittes Mal gibt die Drehung an die flache Art
  zurück — mit dem gerollten Bild als neuem Anfang, nicht mit dem Bild von vorher. Dieselbe Funktion
  (`bake_picture`), die schon `G`/`R`/`S` mitten im Zug benutzt; eine Stufe, ein `Esc`, ein `Ctrl+Z`, und
  der `F9`-Kasten justiert den Schritt um die Achse, um die er wirklich gedreht hat.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"r"}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"r"}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":540,"y":300}' '{"op":"input.drain"}' | sculper --headless
# … "operator":"transform.rotate","modal_name":"rotate","trackball":false,"angle":0.000
# … "operator":"sculper.transform_switch","modal_name":"rotate","trackball":true,"angle":0.000
# … "operator":"sculper.transform_switch","modal_name":"rotate","trackball":true,"angle":66.471
```

### Die Achse, die der Hand folgt

`AUTOCONSTRAIN` und `AUTOCONSTRAINPLANE` stehen in der Referenz auf der **Mitteltaste**, mit und ohne
`Shift`, und `CONS_OFF` auf `C`. Die beiden Mitteltasten-Zeilen nennen die Achse gar nicht — sie *lesen*
sie aus dem Zug: die längste Komponente gewinnt, `Shift` nimmt die Ebene quer dazu. `C` nimmt die
Beschränkung zurück, egal woher sie kam.

* **Die Achse wird nie gespeichert.** Sie wird bei jedem Ereignis aus dem Zug gerechnet, der schon da ist
  (`offset_for`, dann die Maske). Deshalb folgt sie der Hand: ein Zug nach rechts und einer nach unten
  in derselben Sitzung geben zwei verschiedene Achsen, und der Test vergleicht beide.
* **Eine ausdrückliche Beschränkung schlägt die automatische.** `X` ist eine Entscheidung über das
  Modell, die Mitteltaste eine Gewohnheit; `X` plus Mitteltaste bleibt `X` — an den Vertices geprüft
  (x bewegt sich, y und z sind exakt null), nicht am Feld.
* **`C` ist eine Zeile für beide.** Der Benutzer, der „frei" sagt, meint nicht die eine oder die andere:
  `C` setzt `constraint` auf `none` *und* lässt die Mitteltaste los, und die Zahl wird aus dem Zeiger neu
  gerechnet — nicht aus der alten geschnitten.
* **Die Tasten sterben mit dem Zug**, wie `Shift` und `Ctrl`: eine bestätigte Stufe hinterlässt keine
  dauerhaft beschränkte Sitzung. `C` während einer Drehung nimmt auch *deren* Achse weg; dann dreht das
  Bild wieder um die Blickrichtung (der Test prüft, dass jeder Vertex seinen Abstand zu dieser Geraden
  behält).
* **Ein Knopf ist ein Ereignis, sein Loslassen auch.** Die Mitteltaste kommt als Zeigerereignis, nicht
  als Tastaturtaste — und ihr Loslassen wird jetzt auch während eines Zugs gehört. Vorher war jeder
  Knopf-Loslass im Zug „verstanden und folgenlos", was für einen gehaltenen Zustand eine Falle ist.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"g"}' '{"op":"input.event","kind":"move","x":520,"y":330}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"press","button":"middle","x":520,"y":330}' \
               '{"op":"input.drain"}' | sculper --headless
# … "operator":"transform.translate","constraint":"none","autoconstrain":false
# … "operator":"sculper.autoconstrain","constraint":"none","autoconstrain":true
```

### Eine Quelle ist ein Punkt, kein Schritt

Snapping hat in Blender zwei Hälften: ein **Raster** von Schritten und eine **Quelle**, die ein Punkt
ist. Die Rasterhälfte steht seit dem vierundsechzigsten Schritt; die Quellenhälfte sind vier weitere
Zeilen derselben Karte — `ADD_SNAP` auf `A` und `Ctrl+A`, `REMOVE_SNAP` auf `Alt+A`, und die beiden
`EDIT_SNAP_SOURCE_*`-Zeilen auf `B`.

* **`A` legt einen Punkt dorthin, wo der Zeiger steht** — auf die Ebene durch den Drehpunkt, die zur
  Kamera zeigt. Ein Bild hat pro Pixel genau eine Tiefe; eine zweite zu erfinden wäre eine Quelle an
  einem Ort, den niemand gewählt hat. Die Quellen sind **Weltpunkte**: eine, die mit der Kamera wandert,
  wäre beim nächsten Drehen ein anderer Punkt.
* **Eine Quelle schlägt das Raster.** Ein Punkt ist genauer als ein Schritt, und beides zusammen kann
  nicht die Antwort sein: mit eingeschaltetem Snapping landet der Drehpunkt der Auswahl *exakt* auf der
  Quelle (der Test vergleicht `pivot + offset` mit dem Punkt), ohne Snapping bleibt die Quelle ein
  Punkt, zu dem niemand rastet.
* **Welche Quelle, entscheidet die Hand, nicht der Anfang.** Die nächste Quelle zur *Zeigerposition*
  gewinnt, bei jedem Ereignis — nicht die nächste zum Startpunkt, und nicht die zum genäherten
  Zielpunkt: `offset_for` rechnet Pixel in Weltkoordinaten *an der Zielebene*, und diese Näherung würde
  bei jeder Perspektive gegen die Quellen driften.
* **`Alt+A` nimmt die nächste weg**, nicht die letzte: „nimm *die* weg" zeigt auf etwas. Sind alle weg,
  antwortet wieder das Raster.
* **`B` wechselt, *welcher* Punkt landet.** Standard ist der Drehpunkt (die Mitte); mit `B` ist es der
  Vertex der Auswahl, der dem Zeiger am nächsten liegt — festgelegt beim Druck, damit der Punkt nicht
  mit der Hand wandert. Der Test prüft beides: ein Vertex sitzt exakt auf der Quelle, die Mitte nicht.
* **Die Quellen gehören zum Zug.** `Esc` nimmt sie mit, `Enter` auch; eine Quelle, die ihre Transformation
  überlebt, wäre ein Punkt, den niemand mehr benennen kann.

```
$ … '{"op":"input.event","kind":"key","key":"a"}' '{"op":"input.drain"}'
# … "operator":"sculper.snap_source","snap_sources":1,"snap_source_edit":false,"snap":false
```

### `Alt` lässt die Navigation durch

Eine Transformation ist ein Zug, der die Hand bindet: solange sie läuft, gehört die Maus dem Modell. Das
ist richtig, bis man die Rückseite sehen will — und dann ist es falsch, den Zug abzubrechen, nur um zu
schauen. Genau dafür steht `PASSTHROUGH_NAVIGATE` in der Referenz, auf `Alt`, in derselben
`Transform Modal Map` wie `ROTATE` und `TRACKBALL`; seit diesem Schritt ist die Zeile übernommen:
`sculper.passthrough_navigate`.

* **Die Taste ist der Zustand, nicht ein Befehl.** Die Zeile ist `ANY`: der Druck schaltet ihn ein, das
  Loslassen aus. Er lebt so lange wie der Zug — wie `Shift` und `Ctrl`, und wie die stirbt er mit ihm.
* **`Alt` nimmt der Mitteltaste den Zug weg.** Solange er gehalten wird, gehen Mitteltaste und Rad an die
  **Navigation**: `MMB` orbitet, `Shift+MMB` panned, `Ctrl+MMB` zoomt — die Zeilen, die eine Hand ohne
  Modifikator träfe. Die `Alt`-Zeilen der 3D-Ansicht (`view3d.view_axis`, `view3d.view_center_pick`) sind
  bewusst **nicht** die Antwort: ein Sprung auf eine Achse ist keine Navigation, und ein Zug, der beim
  Drücken der Mitteltaste auf die Vorderansicht springt, wäre ein Fehler, den man nicht mehr wegdiskutiert.
* **Die linke und die rechte Taste passieren nie.** Sie gehören dem Werkzeug und dem Verb; ein
  Transform, der zur Auswahl wird, weil ein Finger auf `Alt` liegt, wäre kein Passthrough mehr.
* **Ohne `Alt` bleibt alles, wie es war**: `MMB` ist während eines Zugs `AUTOCONSTRAIN` (Schritt 67), und
  der Test prüft beide Antworten auf derselben Taste hintereinander.
* **Das Bild wird neu verankert.** Wenn die Navigation endet, wird der Zug gebacken: dieselbe
  `bake_picture`, die `G`/`R`/`S` mitten im Zug benutzt. Die Kamera hat sich bewegt, also bedeutet
  derselbe Bildschirm-Offset einen anderen Welt-Offset — ohne den Bake würde das Modell beim nächsten
  Zucken der Hand springen. Der Bake übernimmt auch die **Normalen** aus dem Bild (Schritt 69), sodass
  beide Schritte zusammenpassen: ein Zug, der gedreht, orbitet und weitergezogen wird, bleibt *eine*
  Stufe, ein `Esc`, ein `Ctrl+Z`.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"g"}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":520,"y":330}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"leftalt"}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"press","button":"middle","x":520,"y":330,"alt":true}' \
               '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":600,"y":330,"alt":true}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"release","button":"middle","x":600,"y":330,"alt":true}' \
               '{"op":"input.drain"}' | sculper --headless
# … "operator":"sculper.passthrough_navigate","modal_name":"translate","passthrough":true
# … "operator":"view3d.rotate","modal_name":"translate","passthrough":true,"nav":"orbit"
#     … und "offset":{"x":0.520,"y":0.508,"z":-0.016}: unverändert, die Taste war nicht die des Zugs
# … "modal_name":"translate","passthrough":true,"nav":"none","offset":{"x":0.000,"y":0.000,"z":0.000}
```

### `N` dreht die Normalen mit

Eine Drehung bewegt in Blender **zwei** Listen: die Vertices und die Normalen. Nur die erste zu schreiben
wäre ein Bild, dessen Flächen weiter in die alte Richtung zeigen — der Körper dreht sich, das Licht bleibt
auf der falschen Seite. Die Zeile `ROTATE_NORMALS` steht in der Referenz auf `N`, in derselben
`Transform Modal Map` wie `ROTATE` und `TRACKBALL`; sie ist ein **Schalter**, kein Befehl, und sie ist
seit diesem Schritt übernommen: `sculper.rotate_normals`.

* **`N` gibt es nur während einer Drehung.** Eine Drehung ist die einzige Transformation, in der „drehen
  sich die Normalen mit" eine Frage ist: ein Move verschiebt Richtungen nicht, eine Skalierung ist keine
  Drehung. Außerhalb antwortet der Operator `refused` **mit seinem Namen** statt still nichts zu tun — ein
  Schalter über eine Drehung, die es nicht gibt, wäre ein Versprechen ohne Gegenstand.
* **Eine Normale ist eine Richtung, kein Ort.** Sie wird um die Achse durch den **Ursprung** gedreht, nicht
  um den Drehpunkt der Auswahl: derselbe Winkel, dieselbe Achse, kein Versatz. Und **kein Falloff**: ein
  Gewicht beugt die Fläche, und eine Normale um einen Bruchteil des Winkels zu drehen wäre eine Lüge über
  die Richtung, in die die Fläche zeigt.
* **Jedes Ereignis rechnet aus den Originalen**, nicht auf das zuletzt Geschriebene. Deshalb ist `N` an,
  `N` aus, `N` an **bit-genau** dasselbe Bild wie vorher — der Test vergleicht die Vektoren, nicht den
  Hash allein —, und ein `N` mitten im Zug setzt die Normalen dorthin zurück, wo sie vor der Drehung
  standen, während die Vertices stehen bleiben, wo die Hand sie hingebracht hat.
* **Die Historie trägt beide Hälften.** Aus `std::vector<Vec3>` wurde `History::MeshState` aus Vertices
  *und* Normalen; ein Schritt, `Esc`, ein `Ctrl+Z` und ein `Ctrl+Shift+Z` stellen beide wieder her. Ein
  Mesh **ohne** Normalen bleibt ohne (die Größe muss exakt passen): eine leere Liste mit Nullen zu füllen
  wäre eine Fläche, die plötzlich anders beleuchtet wird, als sie gebaut wurde.
* **Der `F9`-Kasten kennt den Schalter.** Er justiert den Schritt mit dem `rotate_normals`, mit dem er
  bestätigt wurde — ein Kasten, der eine andere Hälfte schreibt als der Schritt, wäre ein zweiter Schritt.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' '{"op":"frame.render"}' \
               '{"op":"input.event","kind":"key","key":"r"}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":460,"y":300}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":540,"y":440}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"key","key":"n"}' '{"op":"input.drain"}' | sculper --headless
# … "operator":"transform.rotate","modal_name":"rotate","rotate_normals":true,"angle":104.866
# … "operator":"sculper.rotate_normals","modal_name":"rotate","rotate_normals":false,"angle":104.866
```

### Ein zweites `G` schiebt eine Ecke

Die Referenz hat zwei Zeilen auf `G`: `TRANSLATE` und `VERT_EDGE_SLIDE`. Eine Keymap hält nur eine, also
gehört die zweite dem Operator, den die erste ruft — dieselbe Regel, nach der ein zweites `R` die Kugel
startet. Bis zum vorigen Schritt hatte die Zeile nichts, worauf sie sich beziehen konnte: ohne Kanten gibt
es nichts, woran eine Ecke entlanglaufen kann. Jetzt gibt es sie, und die zweite `G`-Zeile ist keine
gezählte Zeile mehr, sondern eine Antwort.

* **Die Ecke nennt die Hand.** Dieses Programm hat keinen Edit-Modus, in dem man Vertices auswählt — also
  ist die Ecke die, auf die der Zeiger zeigt (die nächste im *Bild*, nicht im Raum: zwei Ecken in
  verschiedener Tiefe können auf demselben Pixel stehen, und gemeint ist die, die dort gezeichnet ist).
  Ohne Zeiger ist es die Ecke an der Mitte der Auswahl. Und verschoben wird die **verschmolzene** Ecke:
  der Würfel speichert jede dreimal, einmal pro Fläche — eine einzelne Kopie zu schieben risse die Naht
  auf, für die die Verdopplung überhaupt existiert.
* **Die Kante wählt der Weg.** Eine Ecke hat mehrere Kanten; welche gemeint ist, sagt die Richtung, in die
  die Hand zieht (die größte Projektion). Eine Kante, *auf* die der Weg zeigt, schlägt eine, gegen die er
  zeigt, auch bei gleichem Winkel — sonst gewänne an einer Würfelecke die Gegenrichtung den Gleichstand und
  die Ecke stünde still, während die Hand sich bewegt. Die Kante darf während des Zugs wechseln.
* **Eine Schiebung endet am Nachbarn.** Der Faktor ist die Projektion über die Länge der Kante, geklemmt
  auf 0…1: bei 1 steht die Ecke auf ihrem Nachbarn. Darüber hinaus wäre es kein Schieben mehr, sondern ein
  `G` mit einer Achse.
* **Der Kasten hat hier nichts zu drehen.** `F9` bietet nach einer Schiebung keine Einstellung an: der
  Kasten dreht *eine* Zahl und schreibt sie über ganze Objekte zurück, und die Zahl einer Schiebung liegt
  zwischen zwei Ecken — den Offset, den er zurückrechnen würde, ist null, und das würde die Schiebung
  stillschweigend rückgängig machen. „Nichts einzustellen" ist die ehrliche Antwort; die Stufe selbst
  bleibt im Undo stehen (`Move`, wie jeder Zug).

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"input.event","kind":"move","x":480,"y":260}' \
               '{"op":"input.event","kind":"key","key":"g"}' \
               '{"op":"input.event","kind":"key","key":"g"}' \
               '{"op":"input.drain"}' | sculper --headless
# … "modal_name":"translate","slide":true,"slide_factor":0.000,"slide_vertex":1,
#     "slide_edge":{"a":-1,"b":-1} …              (noch keine Kante: die Hand hat sich nicht bewegt)
$ … '{"op":"input.event","kind":"move","x":560,"y":260}' '{"op":"input.drain"}'
# … "slide_factor":0.264,"slide_edge":{"a":1,"b":2},"offset":{"x":0.000,"y":0.000,"z":0.000} …
```

Ein drittes `G` gibt den Zug wieder frei — die Ecke bleibt, wo die Hand sie gelassen hat, und der nächste
Zug ist wieder eine Verschiebung. `Shift` macht den Schritt feiner (ein Zehntel des Wegs, wie überall in
diesem Modal), `X`/`Y`/`Z` beschränken den Weg auf eine Achse, und die Normalen bleiben, wo sie zeigen: eine
Schiebung schreibt eine Ecke, und eine Fläche neu zu orientieren ist ein eigener Befehl — `Shift+N`, im
Abschnitt „Ein `Shift+N` rechnet die Normalen nach".

### Ein Mesh kennt seine Kanten

Ein Primitiv speichert seine Vertices absichtlich doppelt: der Würfel hat 24, vier pro Fläche, weil eine
geteilte Ecke eine gemittelte Normale trüge und die Kiste zur Kissenform rundete. Das ist eine
**Schattierungs**-Entscheidung. Eine topologische Frage — „was liegt neben was" — muss daran vorbeisehen,
sonst hat ein Würfel 36 Kanten, drei pro Dreieck, und keine Fläche kennt ihre Nachbarin. Seit diesem
Schritt gibt es die Antwort: `geometry::analyze_topology`, und `scene.info` meldet sie.

* **Gemessen wird die Form, nicht der Speicher.** Vertices, die auf demselben Punkt liegen, sind ein
  Vertex; was übrig bleibt, sind die Ecken, die Kanten und die Flächen. Der Würfel: 24 gespeicherte
  Vertices, **8** Ecken, **18** Kanten, **12** Dreiecke.
* **Die Toleranz ist ein Abstand, kein Raster.** Zwei Vertices näher als die Toleranz (ein
  Hunderttausendstel) sind einer. Exakte Gleichheit taugt nicht: ein Ring, der sich auf `cos(2π)` schließt,
  liegt ein paar ulps neben `cos(0)`, und eine Naht, die nur die Arithmetik vergessen hat, ist keine, die
  man sieht. Und gerundet wird **nicht** auf ein Gitter — zwei Punkte neun Zehntel der Toleranz auseinander
  und auf verschiedenen Seiten einer Zellgrenze müssen trotzdem verschmelzen, sonst hinge die Antwort
  davon ab, wo das Modell steht. Die Suche sieht die 27 Nachbarzellen an.
* **Kanten liegen auf den Dreiecken.** Ein Viereck ist hier zwei Dreiecke, und seine Diagonale ist eine
  Kante — das Mesh *ist* eine Dreiecksliste, und Vierecke zu behaupten hieße, Daten zu erfinden, die
  niemand gespeichert hat. Deshalb 18 und nicht 12.
* **Euler ist die Frage, die man stellen wollte.** `V − E + F` ist **2** für alles Geschlossene, **1** für
  eine Scheibe und etwas anderes, wo die Fläche ein Loch, einen Riss oder eine zweite Komponente hat. Ein
  Würfel ohne ein Dreieck liest 1, ohne zwei Dreiecke 0. Das ist die billigste Antwort auf „ist mein
  Modell wasserdicht?", und sie steht als `euler` in `scene.info` — pro Objekt, mit `edges` daneben.

```
$ printf '%s\n' '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"scene.info"}' | sculper --headless
# … "objects":[{"name":"cube 2","triangles":12,"vertices":24,"edges":18,"euler":2, …
# … "count":1,"triangles":12,"vertices":24,"edges":18,"bounds":{…
$ … '{"op":"scene.add","primitive":"plane","size":2}'
# … "edges":5,"euler":1            (eine Scheibe: vier Seiten und die Diagonale)
```

### Ein `Shift+N` rechnet die Normalen nach

Eine Schiebung schreibt einen Punkt, und die Flächen daneben zeigen weiter in die alte Richtung: das Mesh
speichert seine Normalen (sie sind Daten, nicht Schatten — deshalb hat die Rotation eine Zeile
`ROTATE_NORMALS`), und eine Schiebung rührt sie nicht an. Die Referenz antwortet mit `Shift+N`,
`mesh.normals_make_consistent` in der Keymap `Mesh`. Dieses Programm hat kein `Mesh` — es hat keinen
Edit-Modus — also sitzt die Zeile in der Shell-Keymap, mit derselben Taste und demselben Verb; der Operator
dahinter heißt `sculper.recalculate_normals`, weil er schmaler ist als sein Vorbild: er leitet die
Richtungen aus der Windung ab und dreht keine Flächen um.

* **Die Normale gehört dem gespeicherten Vertex, nicht der verschmolzenen Ecke.** Die Topologie des
  vorigen Abschnitts fasst die drei Kopien einer Würfelecke zusammen, und das ist für die *Form* richtig —
  aber die Verdopplung ist eine Schattierungsentscheidung, und über die Naht zu mitteln würde genau sie
  zurücknehmen: aus jedem Würfel würde eine Kugel, und jede Naht, die ein Generator absichtlich gezogen
  hat, ginge still zu. Ein Würfel bleibt nach `Shift+N` ein Würfel; eine Kugel bleibt glatt.
* **Gewichtet wird nach Fläche, nicht nach Winkel.** Die Summe der *unnormalisierten* Flächennormalen
  (`cross(b−a, c−a)`, also zweimal die Fläche mal Richtung) ist der Gradient der Oberfläche: ein großes
  Dreieck zählt so viel, wie es Fläche hat, und ein Splitter kann es nicht überstimmen. Ein Test mischt
  eine Fläche 2 gegen eine Fläche 0,02: der kleine Beitrag ist da, aber er ist ein Prozent, nicht die
  Hälfte.
* **Entartete Dreiecke wählen nicht mit.** Ein Dreieck ohne Fläche hat keine Richtung; seinen Nullvektor zu
  normalisieren ergäbe ein NaN, das jeden Nachbarn vergiftet.
* **Wo nichts zu messen ist, bleibt das Alte.** Eine Ecke, deren Dreiecke alle kollabiert sind, behält ihre
  Normale, und ein Mesh, das *gar keine* Normalen speichert (eine importierte OBJ ohne `vn`), nimmt auch
  keine: die Tür, die die Liste schreibt, wächst nicht, und ein Befehl, der hier eine Messung meldete,
  behauptete einen Schreibvorgang, den es nicht gibt — jede solche Ecke ist `kept`. Das ist ein gemeldetes
  Loch, keine erfundene Richtung. Auf diesem Weg findet der Zähler übrigens zwei Leichen in
  `build_sphere`: die Polreihen werden als volle Reihe geschrieben, und je ein Vertex davon wird von keinem
  Dreieck benannt. Das ist eine Zahl, die vorher niemand hatte, und sie wird nicht stillschweigend
  repariert (die Indizes zu ändern wäre ein anderer Schritt).
* **Nichts geändert, nichts zu widerrufen.** Der Befehl schreibt nur, was sich unterscheidet: auf einem
  Würfel, dessen Normalen schon stimmen, ist `changed` null und es entsteht **kein** Undo-Schritt — ein
  Schritt über ein unverändertes Mesh wäre einer, den man zweimal zurücknehmen muss. Ein zweiter Druck auf
  `Shift+N` ist deshalb immer folgenlos, und das ist der billigste Beweis, dass die Funktion von der
  Geometrie abhängt und nicht von ihrer eigenen Ausgabe.

Die Taste ist eine Stufe, kein Teil der Schiebung: `Ctrl+Z` nimmt zuerst die Schattierung zurück (die Ecke
bleibt, wo die Schiebung sie gelassen hat) und dann die Schiebung. Während ein Zug läuft, verweigert sie
sich mit ihrem Namen — ein zweiter Schreiber auf dem Mesh wäre eine Normalenliste über eine Form, die sich
gerade bewegt. Und weil `F9` die Operation *oben auf dem Stapel* justiert, nimmt eine geschriebene Stufe dem
Zug darunter den Kasten: `F9` antwortet weiter (die Taste gibt es), öffnet aber nichts — ein Kasten über
einem Zug, den eine andere Stufe verdeckt, würde Geometrie unter einem Schritt umschreiben, den er nie
gesehen hat. Ein Druck ohne etwas zu schreiben lässt den Stapel stehen, und der Kasten gehört weiter dem Zug.

```
$ printf '%s\n' '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"scene.normals"}' '{"op":"scene.normals"}' | sculper --headless
# … "objects":1,"triangles":12,"vertices":24,"changed":0,"kept":0
#   (ein Würfel sagt schon, was seine Dreiecke sagen: 24 Ecken gemessen, 0 zu ändern)
$ … '{"op":"scene.add","primitive":"sphere","size":1}' '{"op":"scene.normals"}'
# … "objects":2,"triangles":972,"vertices":583,"changed":559,"kept":2
#   (radiale Normalen sind nicht die Flächennormalen; die zwei `kept` sind die unbenutzten Polvertices)
```

### `H` versteckt, `Alt+H` holt zurück

Die `Object Mode`-Keymap der Referenz hat drei Zeilen, die dieses Programm bisher nur **gezählt** hat:

| Taste | Zeile | hier |
| --- | --- | --- |
| `H` | `object.hide_view_set` (`unselected=false`) | **übernommen** — versteckt die Auswahl |
| `Shift+H` | `object.hide_view_set` (`unselected=true`) | **übernommen** — dieselbe Zeile, die andere Frage |
| `Alt+H` | `object.hide_view_clear` | **übernommen** — holt alles zurück |

Der interessante Teil ist nicht die Taste, sondern der Ort der Flagge. „Versteckt" ist eine Eigenschaft des
**Dokuments**, nicht des Betrachters: sie sitzt am Objekt in der Szene, geht durch Export und Import, steht
in `scene.info` und wird von einem Undo-Schritt mit den Vertexdaten zusammen wiederhergestellt. Ein
Viewer-Flag („dieses Objekt nicht zeichnen") wäre billiger zu bauen und würde genau die Datei belügen, die
man weitergibt — ein Objekt, das im Bild fehlt und in der Sicherung auftaucht.

* **Versteckt ist nicht gelöscht.** Alle Zahlen bleiben: `scene.info` listet das Objekt weiter, `count`,
  `triangles` und `vertices` der Szene ändern sich nicht, und der Export schreibt es mit. Was sich ändert,
  ist der Blick darauf: `render` überspringt es (die zwölf Dreiecke des Würfels verlassen das Bild, die
  neunhundertsechzig der Kugel bleiben), `pick_ray` trifft es nicht, das Gummiband greift es nicht, und
  `bounds()` — also `Home` — rahmt es nicht. Alles vier fragen dieselbe Flagge, damit ein Klick nicht
  findet, was das Bild nicht zeigt.
* **Was man nicht sieht, ist nicht ausgewählt.** Beim Verstecken fällt das Versteckte aus der Auswahl;
  sonst würde ein `G` danach etwas bewegen, das niemand im Bild hat. Aus demselben Grund wählt `A` (und
  `Ctrl+I`) nur Sichtbares, und `select(index)` verweigert ein verstecktes Objekt mit einem Satz, der den
  Weg zurück nennt: „object 1 is hidden — `Alt+H` shows it again".
* **Eine Taste, zwei Fragen — und ein zweites Verb.** `unselected` steht in der Referenz selbst, also
  antwortet **ein** Operator auf beide Zeilen: `H` versteckt die Auswahl, `Shift+H` alles andere, was das
  Bild zeigt. `Alt+H` ist der andere Operator, weil die Referenz ihn so nennt. Nichts zu tun ist dabei
  keine stille Stufe, sondern ein `refused` mit dem Operatornamen — ein `H` über einer leeren Auswahl
  erzeugt keinen Schritt, den man zweimal zurücknehmen müsste.
* **Nur echte Änderungen sind eine Stufe.** Die Historie legt die Flagge neben die Vertices in denselben
  Schnappschuss (`History::MeshState`), also stellt ein `Ctrl+Z` beides zusammen wieder her — nie eine
  Form, die sich bewegt hat, mit einer Sichtbarkeit von vorher. Ein `Alt+H` ohne Verstecktes ist wieder
  `refused`; ein zweites `H` auf demselben Zustand ebenso. Während ein Zug läuft, verweigern sich beide
  Tasten mit ihrem Namen: der Zug besitzt die Vertices, und ein Objekt, das ihm unter den Händen
  verschwindet, hinterließe eine Stufe über ein halbes Dokument.

Der Bericht trägt die Zahl an drei Stellen: `scene.info` pro Objekt `hidden` und einmal für die Szene,
`input.drain` ein Feld `hidden`, und `edit.undo`/`edit.redo` dasselbe — ein Skript, das über ein
Verstecken zurückgeht, will die Zahl sehen, ohne ein zweites Mal zu fragen. Zwei neue Operatoren
(`object.hide_view_set`, `object.hide_view_clear`, damit siebenunddreißig), keine neue Zeile der
`Transform Modal Map`: die Tasten liegen in `Object Mode` und in der Shell-Keymap, wie `Esc` und `Shift+N`.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"scene.add","primitive":"sphere","size":1,"at_x":2}' \
               '{"op":"frame.select","index":1}' \
               '{"op":"input.event","kind":"key","key":"h","shift":true}' \
               '{"op":"input.drain"}' '{"op":"scene.info"}' | sculper --headless
# … "operator":"object.hide_view_set","undo":1,"hidden":1,"undo_label":"Hide"
#   (die Kugel war die Auswahl, also verschwindet der Würfel — 972 → 960 Dreiecke im Bild)
# … "name":"cube 2",…,"vertex_normals":true,"hidden":true … "count":2,"hidden":1,"triangles":972
#   (das Dokument hat weiter zwei Objekte: Verstecken ist keine Löschung)
```

Und der Rückweg ist derselbe Weg: `Alt+H` ist der zweite Schritt (`"undo_label":"Show Hidden"`), und der
nächste `frame.render` trägt **denselben** `viewport_hash` wie vor dem Verstecken — gleiche Geometrie,
gleiche Kamera, gleiche Auswahl, gleiches Bild.

### `X` löscht — der erste Schritt, der die Form ändert

Die vier Zeilen der `Object Mode`-Keymap, die `object.delete` heißen:

| Taste | Zeile | hier |
| --- | --- | --- |
| `X` | `object.delete` (`use_global=false`) | **übernommen** — löscht die Auswahl |
| `Shift+X` | `object.delete` (`use_global=true`) | **übernommen** — dieselbe Löschung |
| `Del` | `object.delete` (`confirm=false`, `use_global=false`) | **übernommen** |
| `Shift+Del` | `object.delete` (`confirm=false`, `use_global=true`) | **übernommen** |

Das Schwierige ist nicht die Taste, sondern das, was danach übrig bleibt. Bis hierher hielt ein
Undo-Schritt **Vertexlisten**: eine Bewegung schreibt Zahlen in eine Liste, und die Liste zurückzuschreiben
macht die Bewegung rückgängig. Eine Löschung schreibt keine Zahlen — sie nimmt ein ganzes Objekt aus dem
Dokument, und eine Liste mit einem Objekt zu wenig kann kein Objekt zurückbringen. Deshalb ist ein Schritt
jetzt die **Objektliste selbst**: je Objekt eine Kopie von Allem, was ein Objekt ausmacht — Vertices,
Normalen, Dreiecke, Name, Farbe und die Sichtbarkeit aus dem vorigen Abschnitt.

* **Kopieren schlägt Aufzählen.** Der erste Versuch dieses Schritts hielt die Vertices und die Normalen
  und baute beim Zurücknehmen ein Objekt daraus zusammen — ohne die Indizes, also ohne Dreiecke. Der
  Bericht war die Rechnung, die es aufdeckte: `scene.info` meldete nach dem Undo `triangles: 0` bei
  `vertices: 24`. Ein Punktwolken-Objekt ist genau das, was ein halb zurückgebautes Mesh ist. Eine Kopie
  des `SceneObject` kann kein Feld vergessen, das ein späterer Schritt hinzufügt.
* **Ein Schritt, der die Form ändert, sagt das.** Die Regel „ein Schritt gilt nur für ein Dokument
  derselben Form" bleibt für jede Bewegung, jeden `H`, jedes `Shift+N` — sie schützt davor, dass ein alter
  Schritt ein später hinzugefügtes Objekt wieder wegnimmt. Ein Lösch-Schritt trägt dagegen das Dokument
  selbst und braucht die Prüfung nicht: er *ist* die Form. Möglich ist das nur, weil jede Tür, die die
  Form ändert (`scene.add`, `scene.import`, `scene.reset`), die Historie vorher vergisst — ein Schritt,
  der zu einem anderen Dokument gehört, kann also gar nicht mehr auf dem Stapel liegen.
* **Ein Druck, ein Schritt.** Drei ausgewählte Objekte sind ein `X` und **eine** Stufe, nicht drei: sonst
  bräuchte man drei `Ctrl+Z` für das, was eine Taste weggenommen hat. Was übrig bleibt, bleibt ausgewählt —
  und wird neu numeriert (in der Reihenfolge des Klicks, weil das die „aktive" Auswahl im Bericht ist). Ein
  Schritt, der die *Zahl* der Objekte ändert, lässt die Auswahl dagegen fallen: sie neu zu raten hieße, den
  Nachbarn dessen zu markieren, was der Nutzer gewählt hatte, und ein Schritt, den niemand gesehen hat, ist
  kein Grund, eine Auswahl zu verschieben.
* **`use_global` ist hier dieselbe Löschung — und `confirm` gibt es nicht.** `Shift+X`/`Shift+Del` heißen
  in der Referenz „lösche auch die Daten"; hier besitzt jedes Objekt sein Mesh, es gibt keinen zweiten
  Nutzer, dem man etwas wegnähme, also antwortet die Zeile mit demselben Operator. `confirm` ist der
  Dialog der Referenz — dieses Programm hat keinen, also wird `confirm:true` **mit Namen abgelehnt**,
  statt still ohne Nachfrage zu löschen. Genau das darf eine Bestätigung nicht tun.
* **Verstecktes ist vor `X` geschützt.** `A` wählt nur Sichtbares (der vorige Abschnitt), also nimmt ein
  `X` nie ein Objekt mit, das im Bild nicht zu sehen war. Wird ein verstecktes Objekt trotzdem gelöscht
  (über einen Index), kommt es mit `Ctrl+Z` **versteckt** zurück: der Schritt ist das Dokument, nicht
  seine Sichtbarkeit.

Der Bericht trägt die Zahl dort, wo man sie liest: `input.drain` und `edit.undo`/`edit.redo` melden
`objects` (wie viele Objekte das Dokument hat), `scene.info` meldet `count`, und der Undo-Bericht nennt
die Stufe `"Delete"`. Die Headless-Sprache kennt dafür den Tastennamen `delete` (neben `x`). Ein neuer
Operator — achtunddreißig.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"scene.add","primitive":"sphere","size":1,"at_x":2}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"input.event","kind":"key","key":"x"}' '{"op":"input.drain"}' \
               '{"op":"scene.info"}' '{"op":"edit.undo"}' '{"op":"scene.info"}' | sculper --headless
# … "operator":"object.delete","undo":1,"objects":1,"undo_label":"Delete"
# … "count":1,"triangles":960        (der Würfel ist weg: das Dokument ist kürzer, nicht kaputt)
# … "undone":true,"objects":2
# … "name":"cube 2",…,"triangles":12,"edges":18,"euler":2,"count":2
#   (ein Undo bringt das Objekt *ganz* zurück — zwölf Dreiecke, achtzehn Kanten, keine Punktwolke)
```

### `Ctrl+1…5` unterteilt — die erste Operation, die Geometrie *erzeugt*

`Ctrl+1` bis `Ctrl+5` sind `object.subdivision_set`: Catmull-Clark, das Schema der Referenz, mit dem Level
aus der Tastenreihe. Vier Dinge sind daran Arbeit, und drei davon sind Geständnisse:

* **Das Schema ist das der Referenz**, weil es das richtige ist: Catmull-Clark ist für *beliebige* Vielecke
  definiert, also unterteilt es Dreiecke und Vierecke, und eine zweite Runde arbeitet auf den Vierecken der
  ersten. Der Beweis, an dem der Test hängt: ein Würfelkäfig aus sechs Vierecken ergibt nach einer Runde
  exakt das Volumen **5/12** — die geschlossene Form aus der Literatur, nicht „sieht rund aus".
* **Der Käfig wird vorher verschweißt.** Ein Würfel kommt mit 24 Ecken an (eine pro Flächenecke, weil eine
  flache Fläche ihre eigene Normale braucht). Eine Unterteilung, die diese Indizes ernst nähme, sähe sechs
  unverbundene Blätter und zöge sie zu sechs runden Scheiben auseinander. Verschweißt wird nach **exakter**
  Gleichheit: zwei Ecken, die aufs letzte Bit übereinstimmen, stehen an einem Ort; zwei, die nur ungefähr
  übereinstimmen, sind eine Naht, die jemand gebaut hat — und die zu verschweißen würde Geometrie bewegen.
* **Es gibt keinen Modifier-Stack.** Das Level wandert in die Eckpunkte und ist danach nicht mehr ablesbar.
  Das ist der Preis, und er wird bezahlt, wo er anfällt: `Ctrl+1` zweimal ist eine **zweite Runde**, nicht
  ein Level von eins, und `relative` („ein Level *über* dem vorhandenen") wird abgelehnt, weil es kein
  vorhandenes gibt. `Ctrl+0` — „keine Unterteilung" — ist aus demselben Grund eine Ablehnung: es gibt keine
  Einstellung, die man auf null setzen könnte; `Ctrl+Z` ist der Weg zurück. `ensure_modifier` dagegen ist
  beantwortet: dass das Level *danach wirkt*, ist genau, was die Zeile will.
* **Die Zahlen sind nachprüfbar.** Aus einem Würfel (8 verschweißte Ecken, 18 Kanten, 12 Dreiecke = 36
  Ecken) werden bei Level 1 38 Eckpunkte und 36 Vierecke — 72 Dreiecke im Render-Mesh —, bei Level 2 146
  Eckpunkte und 288 Dreiecke. Die Kastenmaße bleiben bei Level 1 **unverändert**: ein Flächenpunkt ist der
  Schwerpunkt seiner Fläche und liegt damit *auf* ihr; erst ab Level 2 zieht sich der Umriss nach innen.
* **Eine Stufe, alles oder nichts.** Ein Schritt `Subdivision` für die ganze Auswahl (`whole`, weil die
  Vertex-Zahl sich ändert), und das Budget wird gegen die *Summe* geprüft: Level 5 auf einer Kugel sind
  5.760 Dreiecke für ein Objekt, und eine halbe Unterteilung wären zwei verschiedene Formen in einem
  Dokument.

Nebenbei: `read_int_arg` ist der erste Leser für eine **Ganzzahl** aus einer Keymap-Zeile — `1.0`, `"1"`
und `one` sind Ablehnungen, kein Standardwert; und der Kanal kennt jetzt die Zahlennamen `zero`…`nine`, weil
sonst keine Zeile der Tastenreihe erreichbar wäre. Ein neuer Operator (zweiundvierzig).

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"input.event","kind":"key","key":"two","ctrl":true}' '{"op":"input.drain"}' | sculper --headless
# … "operator":"object.subdivision_set","undo":1,"undo_label":"Subdivision"
#   (aus 12 Dreiecken werden 288: 146 Eckpunkte, 144 Vierecke, zwei Runden Catmull-Clark)
```

### `Alt+G` holt ein Objekt an den Ursprung — und `Alt+R`/`Alt+S` bleiben gezählt

`Alt+G` ist `object.location_clear`: der Weg zurück von einem `G`, das zu weit ging. In Blender setzt es
`object.location` auf null. Hier hat ein Objekt **keinen Transform** — die Eckpunkte tragen die Form, und
eine Bewegung schreibt sie um. Also muss erst definiert werden, *wo* ein Objekt steht:

* **Der Ort eines Objekts ist der Mittelpunkt seines Kastens.** Das ist der Punkt, den `Home` rahmt und den
  der Bericht als Ort zeigt. Ihn zu löschen heißt, die Eckpunkte so zu verschieben, dass dieser Punkt im
  Weltursprung steht — die erste Operation, die Geometrie ohne Zeiger bewegt.
* **Eine Stufe für die ganze Auswahl**, mit dem Etikett `Clear Location`. `F9` hat nichts zu justieren: der
  Kasten gehört dem Zug darunter.
* **Ein Objekt, das schon dort steht, wird nicht angefasst** — byteweise nicht. Und wenn die ganze Auswahl
  schon zu Hause ist, ist die Taste *beantwortet* (`kDone`), aber es entsteht **keine** Stufe: eine Stufe,
  die nichts geändert hat, läge im Undo-Stapel und würde eine Änderung zurücknehmen, die niemand gemacht
  hat. Dieselbe Regel wie bei „Normale neu berechnen, es war schon richtig".
* **`clear_delta` ist die andere Hälfte der Referenz** — und dieses Build hat keinen Delta-Transform. Der
  Delta ist immer die Identität, also ist „Delta löschen" die Antwort „war schon leer": Erfolg, keine
  Stufe, keine Bewegung. Ein **zitierter** `true` (`[["clear_delta","true"]]`) ist dabei keine Auslegung,
  sondern eine Ablehnung: der Generator schreibt Booleans nackt, und jede andere Schreibweise ist nicht
  diese Form.
* **`Alt+R` und `Alt+S` sind keine Operatoren.** Dieses Build speichert keine Drehung und keine Größe —
  eine Zeile, die behauptet, sie zu löschen, wäre ein Versprechen über Zustand, den es nicht gibt. Sie
  bleiben gezählt und werden mit ihrem Namen abgelehnt (`object.rotation_clear`,
  `object.scale_clear`), genau wie `Alt+D`. Der Unterschied zu `use_global` an `X` ist der Grund: dort
  gibt es die zweite Bedeutung *wirklich nicht*, hier gibt es den Zustand nicht, den die Taste meint.

Der Bericht: `input.drain` nennt `operator:"object.location_clear"` und die Stufe
(`undo_label:"Clear Location"`, `undo:1`); `scene.info` zeigt das Objekt vorher mit `min.x:4.000`, nachher
mit `min.x:-1.000` — und weiterhin `triangles:12`. Ein neuer Operator (einundvierzig).

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2,"at_x":5}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"input.event","kind":"key","key":"g","alt":true}' '{"op":"input.drain"}' | sculper --headless
# … "operator":"object.location_clear","undo":1,"undo_label":"Clear Location"
#   (der Würfel von x=5 zurück auf den Ursprung: eine Stufe, keine Bewegung des Zeigers)
```

### `Ctrl+J` verschmilzt die Auswahl — der aktive Würfel frisst die anderen

`Ctrl+J` ist in Blenders `Object Mode` `object.join`, die zweite Operation, die das Dokument **kürzer**
macht, und die einzige, die behält, woraus die Objekte gemacht waren. `X` nimmt die Dreiecke weg,
`Ctrl+J` steckt sie in ein anderes Objekt.

* **Das aktive Objekt überlebt.** Das ist das zuletzt angeklickte, weshalb die Auswahl seit dem ersten
  Klick-Abschnitt ihre Klick-Reihenfolge behält: ohne sie gibt es keine Antwort auf „welcher der beiden
  Würfel behält den Namen". Der Sieger behält Name, Farbe und Platz, seine Nachbarn verschwinden in ihm.
* **Eine Stufe, und zwar die ältere** — dieselbe Regel wie bei `X`: ein Undo, das nur die Vertices des
  Siegers zurückschreibt, ließe die verschluckten Objekte gelöscht. Die Stufe ist das Dokument *vor* dem
  Verschmelzen (`whole`), und `F9` hat nichts zu justieren.
* **Nichts wird verschweißt.** Die Referenz verschmilzt beim Join auch keine Vertices; zwei Würfel, die
  sich berühren, teilen sich danach **keine** Fläche — das wäre ein anderer Operator mit einem anderen
  Namen („Remove Doubles"), und er würde die Oberfläche genau dort ändern, wo die beiden Würfel
  zusammenstoßen.
* **Die Reihenfolge ist die des Dokuments, nicht die des Klicks.** Die Teile werden in Szenen-Reihenfolge
  angehängt, damit dieselbe Menge Objekte zweimal verschmolzen dieselben Bytes ergibt; eine Reihenfolge,
  die von der Auswahl abhinge, ließe zwei Läufe desselben Skripts über die Bytes streiten.
* **Ein Join kann kein Budget sprengen.** Er *erhält* Dreiecke und Vertices — das Dokument zählt danach
  dieselben Ecken, nur in weniger Objekten. Die einzigen Grenzen, die er berührt, senkt er.
* **Alles oder nichts, mit Namen.** Ein einsames Objekt („ein Join braucht ein zweites Objekt"), ein Index,
  den es nicht gibt, ein Objekt zweimal in einer Liste, oder Teilnehmer, deren Normalen nicht
  zusammenpassen: pro Vertex schattiert und pro Dreieck schattiert lassen sich nicht zu *einem* Mesh
  machen, ohne die fehlende Hälfte zu erfinden.
* **Nebenbei fällt eine Namenslücke auf.** Zwei einzeln hinzugefügte Würfel heißen in diesem Build beide
  `cube 2` (numeriert wird nur die Kopie), also kann ein Join einen Namen zurücklassen, der nie eindeutig
  war. Das ist keine Eigenschaft des Joins, aber er ist die erste Operation, bei der man es sieht.

Der Bericht: `input.drain` nennt `operator:"object.join"`, `objects` (eins weniger je verschlucktem
Objekt), `undo_label:"Join"` und `selection_count:1` — der Sieger; `scene.info` zeigt ihn mit
`vertices:48` und `triangles:24`. Ein neuer Operator (vierzig).

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"scene.add","primitive":"cube","size":2,"at_x":4}' \
               '{"op":"frame.select","index":0}' '{"op":"frame.select","index":1,"add":true}' \
               '{"op":"input.event","kind":"key","key":"j","ctrl":true}' '{"op":"input.drain"}' | sculper --headless
# … "operator":"object.join","undo":1,"objects":1,"undo_label":"Join","selection_count":1
#   (zwei Würfel, ein Objekt mit 48 Ecken - und eine Stufe, die beide zurückbringt)
```

### `Shift+D` kopiert und schiebt — in einem Zug, in einem Schritt

`Shift+D` ist in Blenders `Object Mode` `object.duplicate_move`, und der Name sagt schon, dass es zwei
Dinge auf einmal sind: **kopieren** und **die Kopie verschieben**. Die Kopie existiert in dem Moment, in
dem die Taste heruntergeht, und der Zug, der danach läuft, ist die gewöhnliche Transformation aus den
vorigen Abschnitten — mit Modalkarte, Achsen, `Shift` als Feinkontrolle und `Esc`.

* **Ein Schritt, und zwar der ältere.** `Ctrl+Z` nach `Shift+D` muss die Kopie **und** ihre Position
  wegnehmen. Eine Stufe über den Zug allein würde die Kopie im Dokument lassen — ein zweiter Würfel, der
  genau auf dem ersten steht und den niemand mehr los wird. Die Stufe ist deshalb das Dokument *vor* den
  Kopien (der `whole`-Schritt aus dem `X`-Abschnitt), und der Schnappschuss des Zuges ist der Zustand
  *mit* den Kopien: `Esc` bricht den Zug ab, nicht das Kopieren.
* **`Esc` lässt die Kopien stehen.** Genau wie in der Referenz: die Taste hat Objekte gemacht, und ein
  abgebrochener Zug macht sie nicht ungeschehen. Sie stehen dann auf den Originalen — und bleiben eine
  Stufe, weil Objekte ohne Stufe Objekte wären, die niemand zurücknehmen kann.
* **Die Kopie ist die Auswahl.** Nach `Shift+D` hält die Hand die Kopie, nicht das Original: das nächste
  `G` bewegt das, was die Taste gerade gemacht hat, und der Bericht nennt die Kopie als Auswahl.
* **Jede Kopie bekommt einen eigenen Namen** — `cube 2` → `cube 2.001`, die Konvention der Referenz. Eine
  Zahlenfolge nach dem letzten Punkt ist ein Zähler: die Kopie einer Kopie heißt `cube 2.002` und nicht
  `cube 2.001.001`, und die **niedrigste freie** Zahl gewinnt, damit eine gelöschte `.001` wieder vergeben
  wird, statt dass die Nummern ins Nichts wachsen.
* **Kopiert wird tief, nicht geteilt.** Jedes Objekt besitzt hier seine Dreiecke; eine Kopie, die sie
  *teilte*, wäre der verlinkte Duplikat-Fall. Deshalb bleibt `Alt+D` (`object.duplicate_move_linked`) eine
  **gezählte** Zeile und wird mit ihrem Namen abgelehnt: „verlinkt" ist ein Versprechen über geteilte
  Daten, und eine Taste, die „verlinkt" sagt und ein unabhängiges Objekt erzeugt, ist die stille Art von
  Lüge. Anders als bei `use_global` an `X`, wo es wirklich keinen Unterschied gibt.
* **`F9` hat hier nichts zu justieren.** Der Justier-Kasten schreibt die Vertices zurück, die eine Stufe
  kennt — und diese Objekte gab es nicht, als die Stufe entstand. Der Bericht sagt das (`last_operation`
  bleibt leer), statt einen Kasten über Objekte zu öffnen, die er nicht kennt.

Der Bericht: `input.drain` meldet die Taste (`object.duplicate_move`), den laufenden Zug
(`modal_name:"translate"`), `undo:0` solange die Hand führt, und nach dem Bestätigen **eine** Stufe
`"Duplicate"` mit `objects` — zwei Objekte, obwohl `Ctrl+Z` nur eins zurücklässt. Ein neuer Operator
(neununddreißig).

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.select","index":0}' \
               '{"op":"input.event","kind":"key","key":"d","shift":true}' '{"op":"input.drain"}' \
               '{"op":"input.event","kind":"move","x":540,"y":300}' \
               '{"op":"input.event","kind":"key","key":"enter"}' '{"op":"input.drain"}' | sculper --headless
# … "operator":"object.duplicate_move","modal_name":"translate","undo":0,"objects":2,"selection":1
#   (die Kopie existiert schon, der Zug läuft noch: noch keine Stufe)
# … "undo":1,"objects":2,"undo_label":"Duplicate"
#   (ein Schritt für beides — die Kopie und die Stelle, an die sie geschoben wurde)
```

### Der Zylinder hat zwei Oberflächen

Drei Primitives gab es seit dem Anfang: Würfel, Kugel, Ebene. Der Zylinder ist der vierte — und der erste
mit einem Regler. `scene.add` kennt dafür ein Feld `segments`; die Form selbst hat zwei Oberflächen, die
verschieden sind, und das ist die ganze Entscheidung.

* **Radius und Höhe.** `size` ist der Radius, die Höhe das Doppelte — die Proportionen von Blenders eigenem
  Standard-Zylinder (Radius 1, Tiefe 2). Ein zweiter Regler für die Höhe wäre eine zweite Zahl, die niemand
  gesetzt hat; wer eine andere Höhe will, skaliert sie hinterher.
* **Zwei Oberflächen, zwei Normalen.** Die Seite ist gekrümmt, also trägt sie radiale Normalen (glatt); die
  Deckel sind flach, also tragen sie eine einzige Richtung (±Z). Der Rand existiert deshalb **zweimal** —
  dieselbe Trennung, die der Würfel an seinen Ecken macht, nur andersherum entschieden: dort ist alles
  flach, hier ist eine Hälfte rund.
* **4n + 2 Vertices, 4n Dreiecke.** Zwei Ringe für die Seite, zwei für die Ränder der Deckel und zwei
  Mittelpunkte; dazu 2n Quads auf der Seite und je ein n-Eck-Fächer pro Deckel. Die Deckel sind **Fächer**
  und keine n-Gons, weil ein Mesh hier Dreiecke kennt und ein Fünfeck keine Fläche ist, die der Rasterizer
  füllt. Bei 32 Seiten sind das 130 Vertices und 128 Dreiecke.
* **Der Regler wird geprüft, nicht geschluckt.** `segments` gilt von 3 bis 256: zwei Seiten sind eine
  Karte, die auf der Kante steht, und dreihundert kaufen Dreiecke, die niemand sieht. Beides wird **mit der
  Zahl** abgelehnt, und ein `segments` an einem Würfel ist kein stiller Zusatz, sondern ein Satz: „a cube
  has no sides". Die Regel ist dieselbe wie beim Dreiecksbudget der Szene — nichts wird gekürzt und nichts
  ignoriert.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cylinder","size":2}' \
               '{"op":"scene.add","primitive":"cylinder","size":1,"segments":8,"at_x":3}' \
               '{"op":"frame.render"}' | sculper --headless
# … "object":"cylinder 2","object_triangles":128,"scene_vertices":130
# … "object":"cylinder 1","object_triangles":32,"scene_vertices":164,"scene_triangles":160
# … "viewport_triangles":160,"viewport_pixels":137994,"viewport_hash":"44a86435bfe05401"
$ … '{"op":"scene.add","primitive":"cube","segments":8}'
# … "ok":false,"error":"\"segments\" only means something for a cylinder - a cube has no sides"
```

### Was man verschiebt, kann man auch wegschreiben

Ein Dokument, das den Prozess nicht verlassen kann, ist ein Bildschirmfoto. Der **Leser** war da
(`scene.import`, OBJ), der **Schreiber** fehlte — und damit war „der Move ist gespeichert" ein Satz ohne
Substanz. `scene.export` schreibt die Szene als Wavefront OBJ, und der Test, der zählt, ist ein
Round-Trip: exportieren, die Szene leeren, zurücklesen, rendern — **derselbe Hash**.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"sphere","size":2}' \
               '{"op":"frame.render"}' \
               '{"op":"scene.export","path":"sphere.obj"}' \
               '{"op":"scene.reset"}' \
               '{"op":"scene.import","path":"sphere.obj"}' \
               '{"op":"frame.render"}' | sculper --headless
# … "viewport_triangles":960,"viewport_hash":"60542f9a1550cd01"
# … "path":"sphere.obj","bytes":70422,"objects":1,"vertices":561,"normals":561,"faces":960,"triangles":960
# … "objects":0 … "triangles":960
# … "viewport_triangles":960,"viewport_hash":"60542f9a1550cd01"     <- derselbe Hash, vorher und nachher
```

Vier Entscheidungen:

* **Neun signifikante Stellen.** Eine `float`-Zahl überlebt sechs Dezimalstellen nicht: `%f` bewegt
  jedes Vertex um bis zu ein Tausendstel seiner Größe, und ein Test, der Bounding-Boxen vergleicht,
  sieht davon nichts, während das Bild langsam wandert. `%.9g` ist die kürzeste Form, die `strtof`
  exakt zurückliest — und der Test vergleicht deshalb **Zahlen**, nicht Bilder (und dann auch Bilder).
* **Normalen werden geschrieben, und das kostet den Index-Puffer.** Eine Fläche, die eine Normale
  nennt, speichert der Leser **pro Ecke** — ein Vertex mit zwei Normalen ist zwei Vertices. Aus 561
  Vertices werden 2880 (960 Dreiecke × 3), und das ist die Regel des Formats, kein Rundungsfehler. Was
  es kauft, ist die **Schattierung**: ohne `vn` käme die Kugel facettiert zurück. Der Bericht nennt
  beide Zahlen, damit niemand die falsche vergleicht.
* **Eine Datei, eine Vertexliste, ein `o` pro Objekt.** OBJ nummeriert Vertices über die ganze Datei;
  ein Exporteur, der bei jedem Objekt neu bei 1 anfängt, schreibt eine Datei, deren zweites Objekt eine
  Kopie des ersten ist. Und `o` ist die Grenze, die der Leser seit dem nächsten Abschnitt auch liest —
  ohne sie wäre die Datei ein Mesh mit zwei Hälften und das Dokument ein Objekt mit beiden.
* **Keine Farbe, kein erfundenes Schlüsselwort.** OBJ trägt Farbe über `mtllib`/`usemtl` und eine
  zweite Datei; der Importeur nimmt seine Basisfarbe wie bisher vom Aufrufer. Der Round-Trip ist damit
  „Geometrie und Schattierung", und die Doku sagt das, statt `# colour` zu schreiben und zu hoffen, dass
  ein anderes Programm es versteht.

### Zwei Objekte bleiben zwei

Der Schreiber war die halbe Antwort: eine Datei mit einem `o` pro Objekt, die der eigene Leser als
**ein** Mesh zurückbrachte. Damit war „das Dokument ist gespeichert" wahr und „das Dokument ist
*wiederhergestellt*" falsch — die Geometrie kam zurück, die Aufteilung nicht. Der Leser versteht `o`
jetzt, und der Test ist derselbe wie beim Schreiber: exportieren, leeren, zurücklesen, rendern.

```
$ printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2,"at_x":-3}' \
               '{"op":"scene.add","primitive":"sphere","size":2,"at_x":3}' \
               '{"op":"frame.render"}' \
               '{"op":"scene.export","path":"zwei.obj"}' \
               '{"op":"scene.reset"}' \
               '{"op":"scene.import","path":"zwei.obj"}' \
               '{"op":"frame.render"}' | sculper --headless
# … "viewport_hash":"82d49cdf96012a4b"
# … "path":"zwei.obj","bytes":69449,"objects":2,"vertices":585,"normals":585,"faces":972,"triangles":972
# … "objects":0 …
# … "object":"zwei.obj","parts":2,"part_names":["cube 2","sphere 2"],"objects":2,"scene_triangles":972
# … "viewport_hash":"82d49cdf96012a4b"          <- derselbe Hash, und diesmal mit beiden Teilen
```

Drei Entscheidungen:

* **`o` trennt, `g` nicht.** `o` ist ein Objekt, `g` eine Gruppe — und eine Gruppe kann mehrere Objekte
  enthalten. Wer `g` als Objektgrenze liest, verschmilzt, was die Datei auseinanderhält; wer es
  ignoriert, verliert nur eine Gliederung, die niemand sieht. Deshalb steht `g` weiter in der Liste der
  bekannten und folgenlosen Zeilen, `o` nicht mehr.
* **Jedes Objekt bekommt seine eigene, kompakte Vertexliste.** In der Datei ist ein Vertex global
  nummeriert; im Dokument gehört er einem Objekt. Ein geteilter Vertex wird also **zweimal** abgelegt —
  sonst würde ein Move an einem Teil den anderen mitziehen, und der Fehler wäre erst bei der zweiten
  Bewegung sichtbar. Was es kostet, steht im Bericht: derselbe Vertex doppelt, ein paar Bytes.
* **Ein Dokument kommt ganz oder gar nicht.** Die Limits (Objekte, Dreiecke, Vertices) werden gegen die
  **Summe** geprüft, bevor das erste Objekt dazukommt. Eine halb importierte Datei ist ein Dokument, über
  das der Nutzer raten müsste, und der Bericht sagt nicht, welche Hälfte fehlt.

`scene.import` nennt in seinem Bericht `parts` und `part_names` — wie viele Objekte angekommen sind und
wie sie heißen —, damit ein Aufrufer nicht `scene.info` nachschlagen muss, um zu wissen, was er gerade
importiert hat. Die alte, **verschmolzene** Tür (`add_obj_text`) bleibt: sie ist für Aufrufer, die
Geometrie und kein Dokument wollen, und sie liest denselben Parser. Zwei Parser würden irgendwann
verschieden urteilen; ein Parser für zwei Formen kann das nicht.

### Ein Bild, das ein Agent lesen kann

Ein PNG auf einem CI-Runner ist für eine Sandbox, die dort keine Shell hat, unerreichbar: das Artefakt
ist ein ZIP hinter einem Token mit Ablaufdatum, und ein `<img>` rendert die Job-Summary nicht. Ein Bild
ist das eine Ergebnis, das durch jeden Kanal außer Text fällt — deshalb gibt es den Textkanal:
`frame.inspect` liest den fertigen Frame und `view.inspect` den letzten Render.

```bash
printf '%s\n' '{"op":"window","width":900,"height":600}' \
               '{"op":"scene.add","primitive":"cube","size":2}' \
               '{"op":"frame.render"}' \
               '{"op":"frame.inspect","region":"viewport","columns":40}' | sculper --headless
```

Unter zwei Kilobyte statt 1,6 Megabyte: ein Raster aus Blockmittelwerten in zehn Stufen, die Palette mit
Anteilen, `dhash`/`ahash` als Fingerprints und der Hash der gelesenen Fläche — der dieselbe Zahl ist wie
die des Renders, solange man die ganze Fläche liest. Wer rechnen kann, rendert ohnehin selbst: derselbe
Befehl, dieselben Bytes. Wer nur Text bekommt, liest den Text. Welche Kanäle es sonst gibt, was sie
kosten und warum der PNG-Weg auf echte Kompression wartet, steht in
[13 — Ein Bild, das ein Agent lesen kann](docs/13-agent-bilder.md).

## Schrift auf dem Bildschirm

Ein Label ist keine Grafik, sondern eine Liste von Glyphen: jede ein Rechteck auf einer Atlas-Seite,
und die Seite ist **ein Byte pro Pixel** — Deckung, nicht Farbe. Die Farbe kommt aus dem Label, die
Form aus dem Byte. Das ist der Grund, warum Text und Flächen denselben Pfad nehmen und trotzdem
verschieden aussehen.

Die Schrift ist die vendorte Inter, und sie wird nicht zur Laufzeit entpackt: `woff2` ist Brotli plus
umgestellte Tabellen, das parst kein TrueType-Parser. `tools/branding/woff2_to_ttf.py` macht daraus
**einmal** ein `.ttf` (66.800 Bytes), das im Repository liegt, mit seinem SHA-256 in
[`FONT.json`](branding/wordmark/fonts/FONT.json) gepinnt; `--check` schlägt fehl, wenn die Bytes nicht
mehr zu Pin und Quelle passen. Geliefert wird damit eine Datei, die jeder Parser liest, ohne dass ein
Brotli-Decoder mitgeliefert werden muss. Lizenz: SIL Open Font License 1.1 — die Datei bleibt, was sie
ist; die Wortmarke ist ein Derivat, keine Umbenennung.

`TrueTypeFont` öffnet sie beim Start mit 13 px (26 px bei 200 % Skalierung), rasterisiert jeden Glyph
beim ersten Zugriff und nie wieder und schreibt in **eine** Deckungsseite von 512 × 512 (256 KiB).
`Surface::blend_coverage` sampelt sie in 255 Stufen, `PaintSink` entscheidet an der Quellregion, ob ein
Quad ein Glyph ist. Fehlt die Datei, zeichnet die Shell weiter — ohne Labels; `FrameReport::glyphs` und
`paint.atlas_quads` sagen dann, dass null Text im Bild war, statt es zu verschweigen.

Die Umgebung selbst ist flüchtig, das Rezept ist es nicht: `tools/toolchain/requirements.txt`
ist exakt gepinnt, `bootstrap.sh` baut daraus in Sekunden eine lauffähige Umgebung — auch
`cmake` und `ninja`, die vorher als „fehlt in der Sandbox" galten.

Wenn eine Sitzung bei null anfängt (kein `.toolchain/`, Interpreter und `bpy`-Wheel weg), ist
`python3 tools/toolchain/restore.py` der eine Befehl: venv, CPython 3.13 mit zlib, `bpy`-Wheel
samt Abhängigkeiten — und danach zwei echte Import-Prüfungen statt eines „Verzeichnis existiert".
Das Rezept dafür steht in [`tools/toolchain/README.md`](tools/toolchain/README.md), inklusive
dem Fall, dass ein Checkout auf seinen Basis-Commit zurückgefallen ist.

## Die vier Leitentscheidungen

1. **Fork statt Nachbau.** Basis: Blender **5.2 LTS** (Release 14.07.2026, Support bis 07/2028),
   GPL-3.0-or-later. Upstream-Sync bleibt dauerhaft möglich; unsere Patches bleiben klein und
   liegen hinter Adaptern.
2. **Der Kompatibilitätskern ist unantastbar.** DNA/RNA/`bpy`, Node-Systeme, Modifier, Operatoren
   und Exporter werden nicht „nachgebaut", sondern geerbt und durch CI gegen ein Referenz-Blender
   geprüft. Parität ist eine **build-brechende Invariante**, kein Ziel.
3. **Performance wird dort gebaut, wo sie entsteht.** Ein eigener RHI mit explizitem
   GPU-Speicher-Management, ein Frame-Budget-Regler und Cluster-LOD ersetzen genau die Schichten,
   die auf iGPUs heute versagen (VRAM-Überlauf, Shader-Kompilier-Ruckler, Draw-Call-Overhead).
4. **Der Name ist eine Variable, kein Literal.** Produktname, EXE, Python-Namespace, Pfade und
   Domains stehen in [`brand/brand.json`](brand/brand.json); ein Werkzeug wendet sie an und ein
   CI-Gate beweist, dass kein Altname überlebt (Dokument 11).

## Marke: Sculper

„Sculper" = der Meißel. Das Logo zeigt einen Block, aus dem drei Flächen geschlagen sind; der
gelbe Punkt ist der Kontaktpunkt des Meißels. Dunkle Flächen, **grün** für „hier arbeite ich",
**gelb** für „darauf achten". Details: [Branding](branding/README.md),
[Logo-Spezifikation](branding/logo-spezifikation.md), [Design-System](docs/05-ui-design-system.md).

```bash
python tools/rebrand/rebrand.py --check --strict-binary   # CI-Gate: kein Altname, auch nicht in Binaries
python tools/theme/gen_theme.py --check                   # Theme-Artefakte == Tokens?
python tools/build/bootstrap.py --check-env               # Buildumgebung vollständig?
python tools/branding/render_logo.py --check              # Logo-Artefakte == Generator?
python tools/legal/check_licenses.py                      # Lizenztexte byte-exakt, SPDX-Header?
```

## Referenzhardware (Zielkorridor)

| Tier | Beispiel | RAM | Ziel |
| --- | --- | --- | --- |
| **T0** | Intel UHD 620 / Iris Xe, 4 Kerne | 8 GB | 60 fps @1080p mit 1 Mio. Dreiecken, < 700 MB VRAM |
| **T1** | GTX 1650 / MX550, 6 Kerne | 16 GB | 60 fps @1440p mit 5 Mio. Dreiecken |
| **T2** | RTX 3060+ | 32 GB | 60 fps @4K mit 20 Mio. Dreiecken |

## Lizenz

Sculper folgt dem Lizenzmodell von Blender: **GPL-3.0-or-later**. Das ist keine Wahl, sondern
eine Folge der Architekturentscheidung (Fork). Details, Pflichten und das Geschäftsmodell, das
damit vereinbar ist: [docs/07-recht-lizenz-marke.md](docs/07-recht-lizenz-marke.md).

> **Hinweis:** Dieses Dokument enthält Rechtsanalyse, keine Rechtsberatung. Vor M1 ist eine
> anwaltliche Prüfung eingeplant (Gate G1 im Roadmap-Dokument).
