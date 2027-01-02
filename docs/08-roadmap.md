# 08 — Roadmap, Team, Budget

Systematische Umsetzung in neun Meilensteinen. Jeder Meilenstein hat **Exit-Kriterien**; ohne
deren Erfüllung wird nicht weitergebaut. Zeitangaben sind Kalenderwochen ab Projektstart.

---

## 1. Übersicht

| ID | Meilenstein | Dauer | Team | Ergebnis (nutzbar) |
| --- | --- | --- | --- | --- |
| **M0** | Research & Architektur | 3 Wo | 2 | dieses Dokument-Set, Entscheidungen, Budgets |
| **G1** | Rechtliche Prüfung | 2 Wo | extern | Freigabe Fork/Marke/Logo |
| **M1** | Fork-Bootstrap & Rebrand | 6 Wo | 3 | Sculper 0.1: baut, heißt Sculper, eigenes Theme, Parität intakt |
| **M2** | Kompatibilitäts- & Perf-Harness | 8 Wo | 4 | CI, das Parität und Performance misst |
| **M3** | Sculper RHI + Residency | 16 Wo | 5 | Sculper 0.2: −25 % Framezeit, −40 % VRAM, −80 % Shader-Ruckler auf T0 |
| **M4** | Sculper Graph + Quality-Governor | 12 Wo | 5 | stabile p95-Framezeiten unter Budget, keine UI-Blockaden |
| **M5** | Sculper Geometry + Shading v1 | 20 Wo | 7 | 5 Mio. Tri @30 fps auf T0, FSR, Cluster-LOD |
| **M6** | Sculper Shell (UI-Draw) | 20 Wo | 6 | Idle-CPU ≈ 0, 120 Hz, Theme vollständig |
| **M7** | Plugin-Host, Installer, Signierung | 14 Wo | 5 | Sculper 0.9: verteilbar, Out-of-Process-Plugins |
| **M8** | Parity-Hardening & 1.0 LTS | 12 Wo | 8 | Sculper 1.0 LTS, 3 Tiers, 2 Upstream-Syncs absolviert |

Kritischer Pfad: **M1 → M2 → M3 → M5 → M8**. M4 und M6 können teilweise parallel laufen, weil sie
verschiedene Codepfade berühren (Graph vs. Draw-Layer) — aber nur mit getrennten Teams und
gemeinsamer CI-Disziplin.

### 1.1 Stand: wie viel der Anwendung existiert (2026-11-30)

Eine Prozentzahl ist nur so viel wert wie ihre Herleitung. Deshalb ist sie ein Werkzeug:
[`tools/docs/progress.py`](../tools/docs/progress.py) rechnet sie aus zwei Größen, die beide
nachprüfbar sind — **Gewicht** = Wochen × Team aus der Tabelle oben, **Fertigstellung** = die
genannten Dateien existieren. Kein Selbsteinschätzen, kein „fast fertig".

| ID | Meilenstein | Gewicht (Personenwochen) | davon belegt | Anteil |
| --- | --- | --- | --- | --- |
| M0 | Research & Architektur | 6 | 6,0 | **100,0 %** |
| M1 | Fork-Bootstrap & Rebrand | 18 | 7,0 | **38,9 %** |
| M2 | Kompatibilitäts- & Perf-Harness | 32 | 32,0 | **100,0 %** |
| M3 | Sculper RHI + Residency | 80 | 34,0 | **42,5 %** |
| M4 | Sculper Graph + Quality-Governor | 60 | 60,0 | **100,0 %** |
| M5 | Sculper Geometry + Shading v1 | 140 | 94,0 | **67,1 %** |
| M6 | Sculper Shell (UI-Draw) | 120 | 120,0 | **100,0 %** |
| M7 | Plugin-Host, Installer, Signierung | 70 | 67,5 | **96,4 %** |
| M8 | Parity-Hardening & 1.0 LTS | 96 | 0,0 | **0,0 %** |
| | **gesamt** | **622** | **420,5** | **67,6 %** |

Aktualisieren: `python3 tools/docs/progress.py --write` schreibt die Tabelle oben aus dem Plan neu,
`--json` gibt dieselben Zahlen maschinenlesbar aus. `--check` schlägt in zwei Fällen fehl: wenn die
Gewichte eines Meilensteins nicht mehr zu Wochen × Team passen (dann ist entweder die Roadmap oder
die Schätzung falsch, und beides muss entschieden werden), und wenn eine Zeile der Tabelle oben
nicht das sagt, was ein frischer Lauf misst. Der zweite Fall war lange der Normalfall — die Tabelle
hinkte der Messung hinterher, weil sie von Hand gepflegt wurde. Seit dem Editor-Layout schreibt
`--write` sie, und `--check` vergleicht sie Ziffer für Ziffer mit demselben Lauf, der die Summe
bildet: eine Zahl, die niemand ausrechnet, fault.

**Was die Zahl bedeutet:** der genannte Anteil des Aufwands ist durch Artefakte belegt — keine
Schätzung, sondern die Summe der Zeilen darüber. M0, M2 und M4 sind vollständig (Dokumente,
Werkzeuge, Paritätstore, Add-on-Korpus, Exporter-Golden-Files, Blenders gepinnte Python-Tests,
Szenen-Korpus; Graph, Governor, Overlay). Die Shell hat Zeichenkern, Textumbruch, Skalierung,
Eingabe samt Standard-Keymaps, das Neu-Layout der Editoren — und **alle fünf Editor-Codes**
(Outliner, Properties, Viewport, Nodes, Timeline) samt **TrueType-Leser**: Tabellen, Outlines,
Flattening und eine Rasterung, die gegen nachrechenbare Flächen geprüft ist. Der komplette
Textstapel steht: Dekodierung, Packer, Umbruch, Rasteriser, Glyph-Cache und Distanzfeld. **Was
fehlt, sind die echten Backends** (Vulkan, D3D12, GL), der Fork-Build und Geometrie/Shading.
Auffällig ist dabei, wie die 40 Wochen der Editor-Codes gefallen sind: sie liegen fast alle bei
denen, deren Geometrie ohne GPU prüfbar ist — 10 Outliner, 10 Properties, 8 Viewport, 7 Nodes,
5 Timeline, jeder einzeln belegt statt als Anzahl fertiger Dateien.
**Was sie nicht bedeutet:** nichts über Codequalität, nichts über die Rechtsprüfung G1, nichts über
die Richtigkeit des Plans. Ein Projekt in dieser Phase ist gut zu einem Drittel gebaut und zu
100 % spezifiziert; das ist der ehrliche Satz.

Die drei größten offenen Blöcke sind auch die drei größten Risiken: der **Fork-Build** (M1, 13
Personenwochen unbelegt), die **RHI mit zwei Backends** (M3, 46 Personenwochen) und die
**Geometrie/Shading-Pipeline** (M5, 140 Personenwochen — der größte Einzelposten der Roadmap).

## 2. Meilensteine im Detail

### M0 — Research & Architektur (3 Wochen, 2 Personen)
**Deliverables:** Dokumente 00–10, `bench/budgets.yaml`, Logo-Konzept, ADRs.
**Exit:** Entscheidung ADR-001…012 dokumentiert; Budgets von der Technikleitung abgenommen;
Risikoregister vollständig; Kostenrahmen freigegeben.

### G1 — Rechtliche Prüfung (2 Wochen, extern)
**Deliverables:** Rechtsgutachten (Fork/GPL/Marke), Markenrecherche, Logo-Bewertung.
**Exit:** schriftliche Freigabe oder Namenswechsel; Punkte aus Dokument 07 §7 abgearbeitet.
**Harte Regel:** M1 startet erst nach G1. Ein Rebranding nach Markenkonflikt kostet mehr als die
Prüfung.

### M1 — Fork-Bootstrap & Rebrand (6 Wochen, 3 Personen)

**Bereits vorhanden (Phase 0, lauffähig und getestet):**

| Werkzeug | Status | Was in M1 noch fehlt |
| --- | --- | --- |
| `brand/brand.json` + `tools/rebrand/rebrand.py` | fertig, 18 Tests | auf `vendor/blender` anwenden, `--check --strict-binary` als Gate |
| `tools/theme/gen_theme.py` → `theme_tokens.h` | fertig, 20 Tests | Icon-Atlas |
| `tools/theme/extract_btheme.py` → `sdna/btheme-5.2.json` | **fertig:** 19 Strukturen, 3.564 Felder aus gepinnter DNA | XML-Namen des Loaders am Referenz-Build prüfen |
| `tools/theme/map_btheme.py` → `btheme_assignments.h` | **fertig:** 194 Felder, 31 `required`, Abdeckungsbericht | Rest-Abdeckung nach Design-Entscheidungen |
| `tools/build/bootstrap.py` + `CMakePresets.json` | fertig, 31 Tests | Windows-Build durchführen |
| `tools/build/upstream.lock.json` | **aufgelöst:** Blender `v5.2.5` = `5f2fd03c…` | Subtree-Import, Upstream-Sync-Prozess |
| `tools/build/deps.lock.json` + `pin_deps.py` | **fertig:** 7/7 Pakete mit `sha256` gepinnt, `--verify` grün | Windows-Binär-Deps (SVN-`lib/`) ergänzen |
| `sculper/core/quality_governor` | **fertig:** 99 Checks + Simulation | Anbindung an echte Frame-Statistik (M4) |
| `tools/compat/sdna_hash.py` | **fertig:** 27 Tests, Referenz von Blender 5.2.5 selbst geschrieben (`sdna/ref-5.2.blend`), beide Container und zstd gelesen | Gate gegen Sculper-Dateien, sobald die Anwendung speichert |
| `.github/workflows/quality.yml` | fertig | Windows-Build-Job, sccache, Artefakte |

**Geprüft am 30.11.2026 — was diese Umgebung für M1 leisten kann:** `bootstrap.py --check-env`
meldet `cmake` und `ninja` als **fehlend** (Exit 1); `/usr/include` hat 139 Einträge, ohne
X11-, GL- oder OpenImageIO-Header, `pkg-config` fehlt ebenfalls. Ein Konfigurieren des
Blender-Baums ist damit nicht möglich — nicht „noch nicht versucht", sondern gemessen. Der
Fork-Build (9 PW) und der erste Start (4 PW) bleiben deshalb offen und brauchen die Maschine mit
Toolchain (Windows-Runner/VM, `docs/10-qa-ci.md`); alles, was ohne Build entscheidbar ist, ist
erledigt. Der M2-Track ist davon unabhängig abgeschlossen.

**Arbeit:**
1. ~~Upstream pinnen~~ **erledigt:** `upstream.lock.json` zeigt auf `v5.2.5`
   (`5f2fd03c4701bff02694e06c861d9a4658155710`, LTS bis 2028-07), alle 7 Dependencies sind in
   `deps.lock.json` mit `sha256` gepinnt (`--verify-deps` grün, `--strict` verlangt zusätzlich
   `release-asset`-Herkunft). Offen: `vendor/blender` als Subtree, Windows-Binär-Deps.
2. Rebranding anwenden (Dokument 11): `sculper.exe`, Splash, About, Pfade (`%APPDATA%\Sculper`),
   Fenstertitel, Datei-Assoziation; `.blend`-Endung bleibt unverändert.
3. Theme „Sculper Dark" über `bTheme`-Mapping (Dokument 05 §9) — Feldnamen aus einem Export des
   Referenz-Builds extrahieren, nicht raten (`tools/theme/README.md`).
4. ~~GPL-Volltext vendoren und hashen~~ **erledigt:** `licenses/GPL-3.0.txt` und
   `licenses/Apache-2.0.txt` sind byte-identisch zur kanonischen Veröffentlichung und in
   `licenses/licenses.lock.json` mit Herkunft + Hash manifestiert; `tools/legal/check_licenses.py`
   ist CI-Gate (prüft auch, dass `LICENSE` die Compliance nicht mehr aufschiebt). Offen:
   Quellcode-Paket pro Build erzeugen und dessen Hash dokumentieren.
5. Build-Zeit: PCH, `sccache`, split DWARF, inkrementelle Link-Grenzen.

**Der Start, soweit er ohne Fenster entscheidbar ist:** `sculper/app/main.cc` ist das erste
*Programm* in diesem Baum — gebaut als `sculper`, mit `--version`, `--help` und `--self-check`, und
Rückgabecodes, die ein CI-Job lesen kann (0 bestanden, 1 Befund, 2 „kein Fenster in diesem Build").
Die Selbstprüfung lädt das Theme, mit dem die Anwendung starten würde, über `ThemeView`
(`include/sculper/btheme_reader.h` — das Gegenstück zum Writer), prüft Größe, Namen, alle 194
Zuordnungen und — die Zeile, die sich bezahlt macht — ob die ausgelieferten Bytes **genau** die sind,
die dieser Build schreibt: eine Tokens-Änderung, die nicht nach `btheme.bin` regeneriert wurde,
scheitert hier statt als ein Panel in der falschen Farbe einen Monat später. Der Leser lehnt ab statt
zu raten: zu kurzes Bild verweigert (nicht aufgefüllt), Name ohne Terminator ist ein Befund, Offset
außerhalb des Bildes wird gezählt, ein **Verzeichnis** ist ein Fehler mit Satz statt einer Ausnahme
(libstdc++ wirft aus `underflow`). 48 Checks. 2 der 4 Wochen; der Rest ist die Parität beim Start, die den bpy-Referenzlauf braucht und
deshalb offen bleibt.

**Exit-Kriterien:**
- `sculper.exe` startet mit Sculper-Branding, Theme und identischer Funktionalität.
- `rebrand.py --check --strict-binary` grün **auf dem vollständigen Baum inkl. `sculper.exe`**.
- `sdna_hash.py --expect sdna/ref-5.2.json` grün (Layout unverändert).
- Alle Paritäts-Smoke-Tests (manuell): Datei öffnen, rendern, exportieren, Add-on installieren.
- Quellcode-Paket automatisch erzeugt, mit Hash dokumentiert, `licenses/` unverändert enthalten;
  `tools/legal/check_licenses.py` grün.
- Build auf einer frischen Windows-VM in < 90 min reproduzierbar.

### M2 — Kompatibilitäts- & Perf-Harness (8 Wochen, 4 Personen)
**Arbeit:**
1. SDNA-Konformanzprüfer (Repo: `tools/compat/sdna_hash.py`) + CI-Job gegen den Referenzdump.
   *Vorhanden:* die Referenz selbst (`sdna/ref-5.2{,-compressed}.blend`, `ref-5.2.json`), erzeugt
   von Blender 5.2.5 aus dem `bpy`-Wheel — siehe `tools/compat/headless/`.
2. `bpy`-API-Diff, Blender-Python-Testsuite, Add-on-Korpus (40 Add-ons), RenderEngine-Dummy.
   *Vorhanden:* der API-Dump (`sdna/bpy-api-5.2.json` + `tools/compat/bpy_surface.py --check`),
   der Add-on-Korpus (`tests/addons/`, 40 Add-ons in vier Klassen, 27 Dritt-Add-ons auf Commit und
   Tarball-sha256 gepinnt, ein Prozess pro Add-on) und die gepinnte Teilmenge von Blenders eigener
   Testsuite (`tests/python/`, 18 Dateien auf Git-Blob-Hashes, fünf davon deklariert statt
   stillschweigend übergangen). Der Rest der Suite braucht den Blender-Baum aus M1.
3. Exporter-Golden-Files mit Normalisierung (§6 in Dokument 06).
   *Vorhanden:* `tests/exporters/` — neun Szenen (eine pro Format-Eigenschaft), Kanonisierung je
   Format mit dokumentierter Notizliste, Hashes für OBJ/STL/PLY lokal und für glTF/GLB im CI
   (der glTF-Exporter braucht `ctypes`, das der selbstgebaute Interpreter nicht hat).
4. Hardware-Lab (T0-a, T0-b, T1, T2) + `sculper --bench` + Tracy-Integration.
5. Szenen-Korpus (8 Szenen) inkl. Referenzwerte von Blender 5.2 LTS.
   *Vorhanden:* `bench/scenes/` — die acht Szenen aus `bench/budgets.yaml` als Code
   (`scenes.py` baut sie aus `bpy.data`-Aufrufen, keine Bytes im Git), mit eingecheckten
   Soll-Werten aus Blender 5.2.5 (`reference.json`: Dreiecke, Objekte, Materialien, Lichter,
   Knochen, Keyframes, Bilddaten, Dateigröße) und einem Gate, das jede Szene in eigenem Prozess
   baut, dreimal misst (Bau, Speichern, erneutes Laden) und gegen Plan und Soll vergleicht. Zwei
   Szenen (3,2 GB Texturen, 100-MB-Datei) sind mit Begründung bei 1 % aufgenommen, weil dieser
   Container 3 GB RAM hat; das T0-Lab nimmt sie mit `--scale 1` auf. Was noch fehlt, ist die
   Frame-Zeit-Baseline — sie braucht die Anwendung aus M1, nicht den Korpus.

**Exit:** Jede Zeile des Kompatibilitätskontrakts hat einen grünen oder bewusst roten Test
(mit dokumentierter Ausnahme). Nachtlauf liefert Vergleichsreport Sculper vs. Blender auf T0.

### M3 — Sculper RHI + Residency (16 Wochen, 5 Personen)
**Arbeit:** RHI-Schnittstelle, Vulkan- und D3D12-Backend, GL-Fallback, Residency-Manager,
PSO-Cache mit Vorwärmen, Safe-Mode-Renderer, GPU-Timing/Instrumentierung, Feature-Detection.

**Exit (auf T0 gemessen, gegen M2-Baseline):**
- Framezeit Orbit 1 Mio. Tri: **−25 %**
- VRAM Standardszene: **−40 %**
- Shader-Erstkompilierung: **≤ 250 ms** (aus 800–3000 ms)
- Kein OOM bei 3,2 GB Textur-Korpus (Residency greift, Qualität sinkt sichtbar, kein Crash)
- Treiber-Matrix: Intel/AMD/NVIDIA je ein Gerät, 8 h Soak ohne Leck (> 2 % RSS-Wachstum = fail)

### M4 — Sculper Graph + Quality-Governor (12 Wochen, 5 Personen)
**Exit:** p95-Framezeit bleibt in allen Interaktionsszenen unter Budget; UI-Thread blockiert nie
> 8 ms (gemessen über 30-min-Session); Determinismus-Test grün (gleiche Szene → gleicher
Evaluierungs-Hash); Governor oszilliert nicht — belegt durch `sculper/tests/governor_sim.cc`:
max. 4 Stufenwechsel pro 10 s, 500 ms Cooldown beim Senken, 2500 ms beim Heben, kein Pumpen in
der adversarischen Pendel-Szene.

### M5 — Sculper Geometry + Shading v1 (20 Wochen, 7 Personen)
**Exit:** 5 Mio. Tri @ 30 fps auf T0; Cluster-LOD ohne sichtbares Popping (visueller Test + SSIM);
Forward+ mit 40 Lichtern @ 1080p im Budget; FSR aktiv, Bildqualität ≥ definierter Referenz;
Golden-Images gegen Referenz-Blender mit dokumentierter Toleranz.

**Arbeit:**
1. Geometrie-Pipeline: Topologie, Triangulierung, Render-Mesh, Clusterizer, Streaming.
   *Vorhanden:* `sculper/geometry/mesh.{h,cc}` + `vec3.h` — 1 von 3 Stücken (8 der 40 Wochen). Der
   bearbeitbare Mesh in **Blenders Layout**: Positionen, n-Ecke als Schleifenläufe, Loops als Ecken.
   Kanten gibt es in der Datei nicht, sie werden hier **einmal** abgeleitet (offene Adressierung über
   das Paar `(min, max)`), und zwar so, dass zwei Polygone, die eine Kante teilen, *dieselbe* Kante
   bekommen — sonst meldet jede Grenzflächenzählung jede Innenkante und der Mesh sieht unverschweißt
   aus. Der Test prüft genau das an einem Würfel (12 Kanten, nicht 24) und an einem 40×40-Gitter
   (3.280 Kanten, 160 Grenzkanten, Euler-Charakteristik 1). Schlechte Eingabe wird **gezählt statt
   geglaubt**: ein Eckindex hinter dem Ende, ein Polygon mit zwei Ecken, eine Face-Tabelle, die der
   Eckenliste widerspricht, ein Vertex, der keine Zahl ist — jedes hat seinen eigenen Zähler in
   `MeshReport`, und das Polygon existiert im Ergebnis nicht. Non-manifold ist **erlaubt und
   gemeldet** (Blender lässt es zu; ein Refusal würde die halbe Künstlerschaft aussperren).
   Normalen sind **Newell**, nicht das Kreuzprodukt zweier Ecken: bei den nicht-planaren n-Ecken, die
   Booleans und Subdivide erzeugen, ist das Kreuzprodukt zweier beliebiger Ecken eine Richtung,
   Newells Normale die Ausgleichsebene. Vertex-Normalen sind flächengewichtet (die Regel, mit der
   Subdivide-Würfel-Ecken diagonal zeigen), und ein geschlossener Würfel hat Volumen 1, invertiert
   −1. 378 Checks.
   *Vorhanden (neu):* `sculper/geometry/pipeline.{h,cc}` — 2 von 3 Stücken (22 der 40 Wochen).
   **Ear-Clipping statt Fächer**: ein Fächer von Ecke 0 ist genau bei konvexen Polygonen richtig und
   erzeugt bei konkaven Dreiecke **außerhalb** der Fläche; der Test an einem L-Sechseck und an einem
   Zehn-Zack-Stern prüft, dass kein Dreieck eine negative Orientierung gegenüber seiner Fläche hat,
   dass die Dreiecksfläche exakt die Flächenfläche ist und dass kein Schwerpunkt in der Kerbe liegt.
   Projiziert wird auf die **eigene Ebene** (die Achse, die die Newell-Normale am stärksten zeigt) —
   eine Projektion auf XY würde eine stehende Fläche zu einer Linie machen, und dann sieht jede Ecke
   kollinear aus. Die Windung überlebt: projiziert das Polygon im Uhrzeigersinn, läuft die Suche auf
   dem umgekehrten Ring und jedes Dreieck wird zurückgedreht, sodass Dreiecks- und Flächennormale
   immer übereinstimmen (sonst kann weder Backface-Culling noch eine Shadow-Map funktionieren).
   Eine Ecke **auf** einer Diagonale blockiert das Ohr (T-Junction = Riss, den kein späterer Pass
   repariert); kollineare Ecken fallen als gezählte Nullfläche heraus; ein selbstschneidendes Polygon
   hat kein Ohr und wird **verweigert statt geraten**; über 512 Ecken wird ebenfalls verweigert, damit
   aus einer kaputten Importdatei keine frame-lange Schleife wird. Der Render-Mesh hat **zwei
   Shading-Modi und ein Buffer-Layout**: smooth (ein Vertex pro Mesh-Vertex, flächengewichtete
   Normale, Würfel 8/12) und flat (ein Vertex pro Polygonecke, Flächennormale, Würfel 24/12); Indizes
   zeigen nie aus dem Puffer, kein Dreieck nennt einen Vertex zweimal, und `bytes()` ist die Zahl, die
   ein Budget vergleicht. 542 Checks.
   *Vorhanden (neu):* `sculper/geometry/cluster.{h,cc}` + `streaming.h` — 3 von 3 Stücken, 40 der 40
   Wochen der Geometrie-Pipeline, die damit vollständig ist. Der **Clusterizer** schneidet den Mesh
   in Stücke, die die GPU einzeln verwerfen kann, und zwar nach **gemeinsamen Kanten** statt nach
   Nähe: zwei Dreiecke, die
   sich nur in einer Ecke berühren, können an einer gefalteten Fläche Meter auseinanderliegen, und
   ein Cluster, der sie umfasst, bekommt eine Kugel über das halbe Objekt — er wird nie gecullt und
   die Culling-Stufe kostet mehr, als sie spart. Ein Cluster **besitzt seine Vertices**: seine
   Indizes sind lokal (0 … `vertex_count−1`, wie ein Meshlet), damit er allein resident, gezeichnet
   oder verworfen werden kann; ein Vertex auf einer Cluster-Grenze kostet dafür einmal pro Cluster,
   und `report().vertices` zählt diese Vervielfachung ehrlich neben `distinct_vertices` — „wie viele
   Vertices kostet der Mesh" und „wie viele gibt es" sind zwei Zahlen, und ein Budget fragt immer
   die erste. 64 Vertices/128 Dreiecke sind die Vorgabe (Grenzen 3…256 und 1…1024; ein Wert
   außerhalb wird **verweigert** statt geklemmt, weil ein Aufrufer, der 1000 verlangt, mit 256 nicht
   glücklich wird und es hier erfahren soll). Die Kugel ist konservativ (Zentrum = Schwerpunkt,
   Radius = fernster Vertex — eine „passende" Kugel cullt sichtbare Geometrie weg), der Normalkegel
   ist flächengewichtet und ehrlich: erreicht der Winkel 90°, ist `cone_cutoff <= 0` und jeder
   Aufrufer, der das liest, zeichnet den Cluster. Die Reihenfolge ist eine Funktion des Meshes (ein
   Dreieck, das nicht passte, wird späterer Seed) — ein Rebuild liefert dieselben Bytes. **Streaming**:
   der Cut ist die **Frontier einer Fehlerschwelle** (eine Seite wird gewählt, wenn ihr Pixel-Fehler
   unter der Schwelle liegt *und* der Fehler ihres Elternteils nicht — eine Regel, die jeden Fall
   abdeckt und per Konstruktion keine Überlappung erzeugen kann), mit **Hysterese** (eine residente
   Seite bleibt bis 125 % der Schwelle; ohne dieses Band tauscht eine Kamera auf der LOD-Grenze jedes
   Bild zwei Stufen und flackert), einem **Budget**, das die Seiten mit den wenigsten Pixeln zuerst
   fallen lässt (ein Loch ist sichtbar, aber begrenzt; ein wartendes Bild ist ein Stall), und der
   Regel, dass die **feinste** Seite immer gezeichnet wird, auch wenn sie zu grob ist (`coarse`
   zählt es) — sonst wäre das Ergebnis bei einer Kamera in der Geometrie *nichts*. Die Slot-Tabelle
   ist ein LRU fester Größe und evictet nur, was der Cut nicht will; eine Seite ohne Slot wird
   `pending` und gezählt. Beides **allokiert nichts im Frame-Pfad**: `choose_cut` schreibt in drei
   Puffer des Aufrufers, `SlotTable` allokiert einmal beim Bau. 5.307 Checks — unter anderem: ein
   Würfel wird ein Cluster (8/12), mit `max_vertices = 3` zwölf Cluster aus je einem Dreieck mit
   exaktem Kegel, zwei getrennte Würfel nie ein gemeinsamer Cluster, jeder Index lokal, jede Kugel
   enthält ihre Vertices, die Fläche aller Cluster ist die Fläche des Meshes (auch flat), jede
   Vertex-Grenze von 3 bis 256 deckt alle 200 Dreiecke des Gitters, der Cut fällt bei 100/1.000/
   20.000 Einheiten auf Blätter/Kinder/Wurzel, nie liegt eine Seite mit ihrem Vorfahren im Cut, und
   die Hysterese hält eine residente Stufe, die ohne sie eine Stufe feiner ginge.
   *Vorhanden (neu):* `sculper/geometry/cluster_lod.{h,cc}` — die 25 Wochen Cluster-**LOD**, also die
   Stufen, für die der Cut überhaupt geschrieben wurde. Geschnitten wird per **Vertex-Clustering**
   (Rossignac-Borrel): jede Ecke wird in ihre Gitterzelle geschnappt, eine Stellvertreter-Ecke pro
   Zelle behalten (der Mittelpunkt in double, nicht „die erste Ecke der Datei"), zusammengefallene
   Flächen und doppelte Flächen fallen gezählt heraus, und Ecken, die kein Dreieck mehr zeichnet,
   werden kompaktiert — ein Vertex, den niemand drawt, kostet Bytes. Das ist O(n) ohne
   Prioritätswarteschlange und ohne Quadrik, die falsch sein kann, und es kann keine Fläche
   umdrehen, während es versucht, klug zu sein; der Preis ist sichtbar (Clustering kann eine Ecke
   nicht *entlang* der Fläche bewegen, die Silhouette wird früher kantig) und bei einer Seite, die
   40 Pixel bedeckt, die richtige Wahl. Jede Stufe wird **aus dem Original** gebaut, nicht aus der
   vorigen: Fehler bleiben absolut, Drift kann sich nicht aufsummieren. Die eine Regel, die mehr
   zählt als der Simplifier: **der Fehler wird gemessen, nicht behauptet.** Er startet als
   geometrische Schranke des Schnitts (`√3 · Zelle`) und wird auf die größte tatsächlich gemessene
   Abweichung zwischen Original und Stufe *angehoben*; `bound_raised` zählt die Stufen, in denen die
   Geometrie der Arithmetik widersprach — das ist die Zahl, die sagt, ob der Analyse zu trauen ist.
   Eine Stufe, die nichts entfernt, wird **nicht** ausgegeben (eine Gitterzelle unter dem
   Kantenabstand schnappt nichts; eine identische Kopie kostet den ganzen Mesh für null Pixel), und
   die Kette stoppt, bevor sie den Mesh zerstört (`min_triangles`). Die Seiten sind **coarse-first**
   verkettet, sodass `streaming.h` ohne eine Zeile Änderung darauf läuft — der Test beweist es: eine
   Kamera bei 30/300/3.000/30.000 Einheiten wählt Stufe 0/1/2/…, keine Seite liegt mit ihrem
   Vorfahren im Cut, und ein Budget, das genau eine Seite fasst, behält genau eine. 1.966 Checks.
   Die Fehlermessung geht seit dem **Dreiecksindex** (`sculper/geometry/tri_index.{h,cc}`) durch einen
   BVH statt durch jede Dreieckschleife: über 250.632 Dreiecke kostet eine Probe **68 statt 250.632**
   Dreiecksabstände (0,027 %, 3.675× weniger), und der Index liefert **dieselbe** Distanz — der Test
   vergleicht 1.500 Proben gegen die Brute-Force-Schleife und fordert Gleichheit bit für bit, nicht
   eine Toleranz. Ein Index, der „nah genug" an der Referenz liegt, wäre ein zweiter Algorithmus unter
   dem Namen des ersten. Was das für den Bau bedeutet: die Stufenfehler sind **unverändert**, nur die
   Rechnung dahinter ist bezahlbar geworden — 7.200 Dreiecke brauchen 0,66 % der Arbeit, und der
   `LodReport` zählt `deviation_triangle_tests` gegen `deviation_brute_force`, damit die Ersparnis
   eine Zahl im Bericht ist und kein Satz im Kommentar.
2. Shading v1 (35 Wochen) — der **CPU-Teil** steht, der Shader nicht.
   *Vorhanden (neu):* `sculper/shading/material.{h,cc}` — Materialmodell, Uniform-Block und BRDF, alles
   ohne GPU prüfbar, weil eine falsche Normierung in der Gleichung falsch ist und nicht im Treiber.
   **Metallic-Roughness statt des ganzen Principled-Baums**: Grundfarbe, Metallic, Rauhigkeit, IOR,
   Specular, Emission — was sich *korrekt* darstellen lässt; Clearcoat, Sheen, Subsurface und
   Transmission sind eigene Schichten mit eigenen Kompromissen, und bis sie existieren zählt der
   Import sie (`unknown_input`), statt sie still zu verschlucken oder die Datei abzulehnen.
   **Linear überall, sRGB nur an der Grenze** — mit der echten stückweisen Transferfunktion, nicht
   mit einer 2,2er-Potenz: die beiden unterscheiden sich in den Schatten um bis zu 3 %, und ein
   Renderer, dessen Schatten 3 % zu hell sind, ist einer, dem die Künstler nicht mehr trauen. Der
   Test prüft 0,5 sRGB → 0,2140 linear und den Rundweg über 101 Stützstellen. **Rauhigkeit ist
   perzeptiv, Alpha ist die Steigung** (α = roughness², mit Untergrenze `kMinAlpha`): Rauhigkeit
   direkt in GGX zu geben macht ein 0,5-Material zu Chrom und lässt die Keule gegen null divergieren
   — der häufigste selbstgebaute-PBR-Fehler, deshalb hat er hier einen Namen und einen Test.
   **F0 kommt aus dem IOR** (((n−1)/(n+1))²: 0,04 bei Glas, 0,02 bei Wasser), und Blenders
   „Specular" ist `0,08 · specular` im F0-Raum, sodass 0,5 auf Glas landet — ausgeschrieben in
   `specular_to_ior` statt als Folklore. Der **Uniform-Block ist 64 Byte** in vier `float4`
   (Grundfarbe+Alpha, F0+Metallic, Emission+Vorschub, Texturmaske+Flags), mit `static_assert` auf
   jedem Offset: ein Feld an der falschen Stelle kompiliert nicht, statt drei Monate später einen
   Shader zu korrumpieren. Die Texturmaske liegt bit-genau in einer Float-Lane (`bit_cast`), und
   `bind_texture` unterscheidet „Slot doppelt belegt" von „Slot existiert nicht".
   Die **BRDF ist auf der CPU**, weil Eigenschaften hier beweisbar sind: die GGX-Verteilung
   integriert über den Kosinus zu **1,000** (20000 Stützstellen, für fünf Rauhigkeiten), der
   Sichtbarkeitsterm ist symmetrisch und bei senkrechtem Blick exakt ¼, Fresnel erreicht bei
   Streiflicht 1, und `f(v,l) == f(l,v)` gilt auf 1e-6 über 25 Richtungspaare — kein Screenshot
   beweist Reziprozität. Energie wird **gemessen statt behauptet**: `specular_albedo` tastet die
   Keule per Importance-Sampling ab (Hammersley) und liefert 1,000 für ein glattes Metall, 0,916 bei
   Rauhigkeit 0,5 und 0,307 bei 1,0 — der bekannte Einfachstreu-Verlust von GGX, hier als Zahl und
   nicht als Überraschung; die Gleichgewichtsprobe („Furnace") integriert die ganze BRDF und
   stimmt mit dem Importance-Sampler auf 3 % überein. Die diffuse Näherung ist mit (1 − F0)
   gewichtet und damit reziprok; bei Streiflicht steigt Fresnel über F0, während die diffuse Seite
   ihre F0-Kompensation behält, also gibt das Modell dort **bis zu 3 % mehr Licht zurück, als
   einfällt** — begrenzt, gemessen und im Header als offene Entscheidung benannt (eine
   blickwinkelabhängige diffuse Gewichtung wäre nicht reziprok und gehört zur GPU-Stufe, wo man den
   Unterschied sehen kann). 6.913 Checks.
   *Nicht vorhanden:* der Shader, der diese Zahlen spiegelt, und die Golden-Images gegen
   Referenz-Blender — beides braucht Hardware.
3. FSR (15 Wochen): die **CPU-Referenz** steht.
   *Vorhanden:* `sculper/render/fsr.{h,cc}` und `image.{h,cc}` — ein bilineares Fundament und ein
   kantenadaptiver Pfad (Catmull-Rom, anisotrop: über die Kante schmaler, entlang der Kante breiter)
   plus ein RCAS-artiges Schärfen, das auf die 3×3-Range geklemmt ist. Drei Eigenschaften sind
   eingebaut und geprüft, nicht behauptet: eine konstante Fläche bleibt bit-genau konstant (kein
   Drift), über eine harte 2×-Kante bleibt der größte Nachbar-Sprung bei **1,000** gegenüber 0,500
   bei bilinear (die Kante bleibt eine Kante statt einer Rampe), und Ringing ist **unmöglich**, weil
   der Kernel auf die 4-Nachbar-Range geklemmt ist — der erste Versuch mit Lanczos-2 schoß ohne
   Clamp bis 0,25 unter den dunklen Wert, also ein dunkler Hof genau dort, wo es schärfer werden
   sollte; der Clamp ist Teil der Konstruktion. Der Kern ist **gemessen statt geschätzt**: gegen eine
   analytische Wahrheit (256×192, box-gefiltert auf 128×96, wieder hoch) liegt der mittlere absolute
   Fehler bei 0,00903 (bilinear) zu 0,00811 (kantenadaptiv), also 1,11× besser; der RMS desselben
   Laufs (0,04036 / 0,04716) steht als Note daneben, weil er Kantenfehler quadriert und damit den
   Filter belohnt, der am meisten weichzeichnet. Dazu 1,5× (1280×720 → 1920×1080), Determinismus und
   Fehlermetriken, die einen Größen-Mismatch verweigern. 38 Checks. 9 der 15 Wochen.
   *Nicht vorhanden:* der GPU-Pfad (HLSL/SPIR-V) und die Golden-Images gegen Referenz-Blender —
   beides braucht die Hardware, die dem Shader oben schon fehlt.
4. Zielmarke 5 Mio. Tri @30 fps (25 Wochen): nicht begonnen — sie braucht eine GPU mit Namen.

### M6 — Sculper Shell (20 Wochen, 6 Personen)

**Arbeit:**
1. Draw-Layer: Befehlsliste, Batching, Damage-Rects.
   *Vorhanden:* `sculper/shell/renderer.{h,cc}` — eine zurückgehaltene Display-Liste mit
   stabilen Ids (eine entfernte Id bleibt tot, auch wenn ihr Slot wiederverwendet wird), eine
   **disjunkte** Damage-Region (Rechtecke werden voneinander subtrahiert, die Fläche ist exakt;
   oberhalb von 8 Stücken kollabiert sie zur Bounding-Box und zählt das), ein stabiler
   Layer-Auftrag und Batches über Farbe/Radius/Layer mit Scissor. 186 Checks, keine Allokation im
   Frame-Pfad: Speicher für Items, Quads und Batches kommt vom Aufrufer, ein voller Plan
   *verweigert* und zählt (`refused`), statt still ein Rechteck zu verlieren.
2. Draw-Layer: die Editor-Codes (Outliner, Properties, 3D-Viewport-Overlays, Node-Editoren,
   Timeline) auf dieser Liste — braucht die Editor-Semantik des Compat Cores.
   *Vorhanden:* `sculper/shell/editors/outliner_draw.{h,cc}` — 1 von 5 Editoren, und der einzige,
   dessen Zeilenmodell ohne GPU prüfbar ist: ein flaches Modell (Name geliehen, Tiefe als Zahl), das
   sichtbare Fenster aus zwei Divisionen, Zeilen mit gemeinsamen Kanten, ein Treffertest aus
   derselben Arithmetik wie der Zeichenlauf, ein Scrollbalken mit proportionalem Griff (Mindestgröße,
   beide Enden am Anschlag, `scroll_from_thumb` als Umkehrung der Griffgeometrie) und Beschriftungen
   über den Textstapel — ohne Font zeichnet der Pass nur das Gerüst, was der Layout-Test braucht.
   2.773 Checks; 10 000 Zeilen kosten einen Pass über 20.
   *Vorhanden (neu):* `sculper/shell/editors/properties_draw.{h,cc}` — 2 von 5 Editoren. Ein
   Eigenschafts-Blatt ist ein Stapel von Panels, und die Geometrie ist **eine** Funktion
   (`layout_properties`), die Zeichenlauf *und* Treffertest aufrufen: ein Klick landet auf der Zeile,
   die gezeichnet wurde, weil beide dieselben Zahlen lesen. Zeilen teilen ihre Kanten, Panels nicht
   (die Lücke ist Absicht und keine Rundung); zwei Spalten sind ein Fluss ganzer Panels — ein Panel
   wird nie geteilt, weil ein geteiltes Panel keinen Header mehr hat, den man findet, und beim
   Verengen wandert jedes Panel zurück in eine Spalte, ohne dass eines verloren geht. Jeder
   Widget-Typ hat seine Form an genau einer Stelle (`part_rect`): Checkbox für Bool, Pfeil für Enum,
   Farbfeld für Color, Balken hinter der Zahl — und der Test prüft, dass **jedes** Teil in seiner
   Zeile liegt, sonst frisst ein Widget die Klicks seines Nachbarn. Zahlwerte sind rechtsbündig
   (eine Spalte Zahlen, die nicht auf dem Komma steht, ist eine Spalte, die niemand scannt). 4.050
   Checks über sieben Skalen, ein und zwei Spalten.
   *Vorhanden (neu):* `sculper/shell/editors/viewport_draw.{h,cc}` — 3 von 5 Editoren, und der
   erste, dessen Inhalt **über** einem Bild liegt statt es zu ersetzen. Der Viewport ist eine
   Region, die sich in eine Kopfzeile und das Bild teilt: zu flach ⇒ gar keine Kopfzeile, und das
   Bild behält seine Höhe (eine 4-px-Kopfzeile ist keine Information, sondern ein Verlust). Das
   Achsen-Gizmo sitzt auf einer festen Orbit (13 px, Bälle auf 0°/120°/240°), damit es bei jeder
   Größe gleich aussieht und nicht bei jedem Bild neu „gefunden" wird; es erscheint nur, wenn das
   Bild `2·(Orbit + Ball)` hergibt, sonst gar nicht — ein Gizmo, das die halbe Fläche frisst, wäre
   schlimmer als keines. Der Auswahl-Cursor wird geklemmt und schrumpft nie unter 2 px (bei 50 %
   Skalierung bleibt er sichtbar), Handles entscheiden über ihr **Zentrum** (eine Box, deren Mitte
   außerhalb liegt, ist weg — nicht halb da), und verborgene Objekte sind weder gezeichnet noch
   klickbar. Die Trefferreihenfolge ist die Zeichenreihenfolge rückwärts, Gizmo zuerst: was oben
   liegt, gewinnt. 680 Checks über sieben Skalen.
   *Vorhanden (neu):* `sculper/shell/editors/nodes_draw.{h,cc}` — 4 von 5 Editoren, und der erste
   mit einer **Kamera**. Jeder Pixel ist die Projektion einer Canvas-Koordinate; `canvas_to_screen`
   ist die einzige Stelle, die Pan, Zoom und Monitor-Skalierung kennt, und `screen_to_canvas` ist
   ihre Umkehrung. Der Test prüft den Rundweg (in Pixeln, nicht in Canvas-Einheiten: bei 10 % Zoom
   ist ein Pixel zwanzig Canvas-Einheiten), nicht ein Bild — „was ich ziehe, bleibt, wo ich es
   hinlege" ist genau diese eine Eigenschaft. Ein Knoten ist Kopfzeile plus Zeilen, und der Körper
   ist `2·Padding + Zeilen·row_height`: deshalb sitzen Sockets auf den Kanten (Eingänge links,
   Ausgänge rechts, auf der Kante, nicht daneben) und ein zugeklappter Knoten hat **keine** Sockets,
   weil er keine Zeilen hat. Der Punkt eines Sockets hat dieselbe Untergrenze wie ein Handle im
   Viewport (2 px), weil ein Socket, der bei 10 % wegrundet, nicht gefunden und nicht gezogen werden
   kann. Verbindungen sind kubische Bezier-Kurven mit waagerechten Tangenten — die Richtung ohne
   Pfeil —, die dieser Renderer nur als Rechtecke zeichnen kann: `link_segments` überlappende Quads.
   Die Bounds kommen aus dem Kontrollpolygon, nicht aus den Samples, damit sie auch für die
   Tessellation des nächsten Frames gelten. Ein Raster, das unter 6 px Abstand oder über 4.096
   Punkte liegt, wird **gar nicht** gezeichnet statt teuer und unleserlich. 4.936 Checks.
   *Vorhanden (neu):* `sculper/shell/editors/timeline_draw.{h,cc}` — 5 von 5 Editoren, und die
   zweite Kamera der Shell, aber eine andere: die des Node-Editors ist eine freie Fläche, die der
   Timeline ist **eine Dimension Zeit**, und Zeit darf nicht lügen. `frame_to_x` und `x_to_frame`
   sind eine Projektion und ihre Umkehrung; `frame_at` rundet auf **ganze** Frames (12,4 ist 12,
   12,6 ist 13) und nie unter 0, weil eine Szene kein Frame −3 hat. Die Ticks kommen aus einer
   Leiter (1, 2, 5, 10, 25, 50, 100, …), nicht aus einer Division: die erste Stufe, deren Abstand
   mindestens 56 px beträgt — runde Zahlen bei jedem Zoom statt 37er bei einem. Zeilen teilen ihre
   Kanten, die Namensspalte endet, wo die Spur beginnt (ein Name liegt nie auf einem Key), und das
   **Zentrum** eines Keys ist sein Frame: der Test fragt „liegt dieser Key auf Frame 24" und bekommt
   bei 2, 8 und 32 px pro Frame dieselbe Antwort. Der Playhead liegt zuletzt oben, ist in die Spur
   geklemmt und gewinnt den Treffertest gegen Key, Zeile und Lineal — ein Klick zwei Pixel neben
   einem Key ist ein Klick auf den Playhead. 2.740 Checks.
   **40 von 40 Wochen belegt** — die fünf Editor-Codes sind vollständig; was M6 noch fehlt, ist
   nichts mehr, was fehlt, sind die Backends (M1/M3).
3. Text/Fonts: SDF-Glyph-Atlas; Glyph-Runs erben den Batch-Schlüssel (`Batch::atlas` reserviert).
   **12 von 12 Wochen belegt** — der Posten ist vollständig, was als Nächstes fehlt, ist der Shader,
   der den Sampler liest (M3).
   *Vorhanden:* `sculper/shell/text/font.{h,cc}` — UTF-8-Dekodierung, die bei kaputtem Input
   genau ein Byte verbraucht und U+FFFD liefert (nie ein Lesezugriff über das Ende hinaus), ein
   Shelf-Packer, der die Seite wechselt und dann **verweigert** statt zu evicten, und der
   Umbruch: `\n` bricht hart, Space ist der bevorzugte Bruch, ein zu langes Wort wird zwischen
   Glyphen gebrochen und ist deshalb *kein* Overflow — Overflow heißt „abgeschnitten".
   `emit()` schreibt Glyphen als Sprites in die Display-Liste, ein Text ist ein Batch.
   *Vorhanden (neu):* `sculper/shell/text/raster.{h,cc}` — der Weg von der Datei zu Pixeln in vier
   Schritten: Tabellenverzeichnis samt `cmap` (Format 4 und 12), Outline-Dekodierung inklusive
   Kompositen, Flattening mit Flächentoleranz und eine Scanline-Rasterung, deren horizontale
   Deckung exakt ist. Geprüft wird gegen nachrechenbare Flächen (Quadrat, Dreieck, Parabel,
   Loch), die Fläche eines Polygons ist bei **jeder** Sub-Sample-Zahl exakt, und eine echte
   Schrift (DejaVuSans, 6.253 Glyphen, lokal) rendert 'A', 'O', 'Ä' wie erwartet — Hinting wird
   übersprungen statt vorgetäuscht. 915 Checks.
   *Vorhanden (neu):* `sculper/shell/text/ttf_font.{h,cc}` — die Naht zwischen beiden: eine
   Schriftdatei als `Font`, also **eine** Pixelgröße, **eine** Atlas-Seite und ein Glyph-Cache. Ein
   Glyph wird beim ersten Zugriff rasterisiert und nie wieder — der Layout-Lauf fragt Metriken
   *und* Regionen für jeden Glyph jedes Labels, ohne Cache wären das zwei bis drei Rasterungen pro
   Bild. Ein Glyph, der nicht passt, behält seinen Vorschub: die Zeile hat dann ein Loch in der
   richtigen Breite statt zu verrutschen, und `refused()` samt `last_refusal()` sagt, welcher der
   vier Gründe es war (`kTooLarge`, `kAtlasFull`, `kCacheFull`, `kOutline`). 248 Checks;
   10 der 12 Wochen.
   *Vorhanden (neu):* `sculper/shell/text/sdf.{h,cc}` — der SDF-Atlas. `spread` Pixel vom Rand
   sättigen, 128 heißt „Kante", 0 und 255 heißen „weiter als ein Spread draußen/drinnen"; die
   Quantisierung ist `spread/127` Pixel, bei Spread 4 also 0,031 px. Die Distanz entsteht aus der
   Coverage (zwei Distanzgitter, zwei Durchläufe, Danielsson-8SSEDT) und nicht direkt aus der
   Outline: die Coverage ist gegen analytische Flächen geprüft, also steht das Feld auf einer
   geprüften Grundlage. Gerade Kanten sind **exakt** (die Pixelmitte daneben ist genau eine halbe
   Pixelbreite entfernt), an Ecken ist der Fehler auf eine halbe Pixelbreite begrenzt — beides prüft
   der Test als Zahl, nicht als Bild. Der Rand des Feldes wird *mitgeschrieben*, sonst läse ein
   bilinearer Sampler neben dem Glyph eine Null aus der nicht beschriebenen Seite. 1.365 Checks;
   12 der 12 Wochen.
   *Vorhanden (neu):* **Text auf dem Bildschirm** — die Naht zwischen Glyph und Pixel, die bisher
   fehlte. `Surface::blend_coverage` malt eine 1-Byte-Deckungsseite mit derselben Ganzzahl-Arithmetik
   wie der Rest der Fläche, aber in **255** Stufen statt 16: eine Ecke ist eine Form, eine
   Glyphenkante ist eine Form *und* ihr Antialiasing, und 16 Stufen sind das, was kleine Schrift
   „gemeißelt" aussehen lässt. Der Sampler liest nur innerhalb der Quellregion — ein an der Kante
   beschnittenes Label liest nicht den Nachbarglyphen im Atlas — und zählt Tinte statt Kasten, sonst
   sagt `paint.pixels` etwas über das Layout statt über das Bild. `PaintSink` unterscheidet Text an
   der **Quellregion**, nicht an der Atlas-Id: die Ein-Seiten-Schrift meldet Seite 0, und 0 ist auch
   das, was ein Vollflächen-Quad trägt — über die Id wäre jedes Label als Kasten gemalt und keines als
   Text gezählt worden. `Application` öffnet die committete `.ttf` bei 13 px (26 px bei 200 %) mit
   vorab dimensionierten Puffern (Seite, Glyphtabelle, Cache, Zeilen-Scratch), reicht den `Font` an
   die Editor-Pässe und meldet `FrameReport::glyphs`; ein Bild hat damit 227 statt 59 Quads, und
   `frame.render` in der Headless-Antwort trägt das Feld. Die woff2→ttf-Dekompression ist ein
   committetes Derivat (`tools/branding/woff2_to_ttf.py`, 66.800 Bytes, SHA-256 in `FONT.json`
   gepinnt), damit zur Laufzeit kein Brotli nötig ist; `check_licenses.py` prüft jetzt auch
   `derived`-Einträge, weil ein Pin, den der Gate nicht liest, kein Pin ist. 137 + 89 + 139 + 269
   Checks in vier Suiten — und der Rauchtest gegen die echte Datei (518 Glyphen, UPM 2048, „A" hat
   Vorschub und Box, zweimal fragen rasterisiert nicht zweimal).
5. **Sculper-Zusatz, nicht im Blender-Plan: ein Bild von einem Modell ohne GPU.** Der Draw-Layer
   sagt, *was* gezeichnet wird; bis hierher gab es niemanden, der daraus ein Modell macht. Ein Agent
   mit einem Skript und ohne Grafikkarte konnte eine Szene bauen, batchen, zählen — und sie nie
   ansehen. Genau das ist der Punkt, an dem „headless für KI-Agenten" aufhört, eine Schnittstelle zu
   sein, und ein Werkzeug wird.
   *Vorhanden (neu):* `sculper/render/cpu_raster.{h,cc}` — der Referenz-Rasterizer. Perspektivisch
   korrekt (Tiefe als `1/z`, Normale mit denselben perspektivischen Gewichten), Tiefenpuffer,
   Rückseiten-Culling aus der **Bildschirmwindung** statt aus Normale-mal-Blickrichtung (ein Modell mit
   falschen Normalen muss trotzdem seine Vorderseiten zeigen — die Schattierung ist dann falsch, und das
   ist ein Modellierfehler, der als solcher sichtbar wird), Near-Plane **geclippt statt geklemmt** (ein
   Vertex hinter der Kamera hat ein negatives `1/z`; projiziert man ihn trotzdem, springt das Dreieck
   durchs Bild — der klassische Wand-Sprung beim Hineinlaufen), und **kein Top-Left-Fill-Rule**, weil
   jede Kante doppelt gehören darf: `>=` auf allen Kantenfunktionen heißt keine Risse, und die strikte
   Tiefenprüfung schreibt den zweiten Anspruch nicht. Beleuchtung ist eine Richtung plus Ambient, die
   Zahlen sind prüfbar: eine Fläche, die genau zur Lichtquelle zeigt, ist **exakt** die Basisfarbe,
   eine abgewandte **exakt** der Ambient-Anteil. 122 Checks - seit dem zweiundvierzigsten Schritt
   mit einem **Id-Puffer**: der Tiefentest entscheidet ohnehin, wer einen Pixel besitzt, also kostet
   der Besitzer einen Store mehr (und `clear` setzt ihn zurück, sonst markiert ein alter Id ein Bild,
   das es nicht mehr gibt).
   *Vorhanden (neu):* `sculper/render/scene.{h,cc}` — die Szene über dem Rasterizer: Würfel, Kugel,
   Ebene, Kamera (Orbit oder Auge+Ziel), Licht, Hintergrund, 1×/2×/4×-Supersampling mit Box-Filter.
   Ein Würfel hat **24** Vertices, nicht 8: geteilte Ecken würden die Normalen mitteln und aus der Kiste
   ein Kissen machen; eine Kugel hat geteilte Vertices, deren Normale die Richtung ist, in die sie
   zeigt. Beides ist ohne Pixel prüfbar — der Test nimmt für **jedes** Dreieck das Kreuzprodukt und
   verlangt, dass es mit der gespeicherten Normale und mit „nach außen" übereinstimmt. 157 Checks.
   *Vorhanden (neu):* `sculper/geometry/obj.{h,cc}` — OBJ hinein, weil es das Format ist, das jedes
   Werkzeug schreibt und ein Skript in drei Zeilen drucken kann. Indizes sind 1-basiert, und beide
   Fehler werden **gezählt statt repariert**: `f 0 1 2` und ein Index hinter dem letzten Vertex lassen
   das Dreieck verschwinden und `bad_faces` steigen (still in den gültigen Bereich zu wickeln würde ein
   Dreieck zwischen zwei nie benachbarten Vertices zeichnen); ein negativer Index wird **an der Zeile**
   aufgelöst, an der er steht (gegen die Endzahl aufgelöst verschwindet die halbe Datei); ein
   NaN-Vertex behält seinen Platz, sonst verschiebt er jeden folgenden Index um eins. 76 Checks.
   *Vorhanden (neu):* die Befehlssprache: `scene.reset`, `scene.camera`, `scene.light`,
   `scene.background`, `scene.add`, `scene.import`, `scene.info`, `view.render`, `view.write` — neun
   Befehle, die ohne Fenster funktionieren (ein Modell ist keine Oberfläche). Ein Bild von 480×320 mit
   Würfel, Kugel und Boden kostet 974 Dreiecke, 446 gezeichnete, 592.761 Pixel und liefert dasselbe PNG
   bei jedem Lauf. `view.write` meldet `file_bytes` **und** `surface_bytes` — das sind zwei verschiedene
   Zahlen, und die erste ist die, die jemand weiterreicht.
   *Vorhanden (neu):* der **Viewport zeigt die Szene**, die das Skript gebaut hat. Das Fenster wird in
   zwei Pässen gezeichnet — Panel, Leisten und die anderen Editoren, dann das Bild des Rasterizers
   (ein Blitt, kein Rechteck: das eine, was eine Display-List nicht tragen kann), dann das Overlay des
   Viewports, sodass Gizmo, Cursor und Beschriftung **über** dem Modell liegen. Ein Fenster von 900×600
   zeigt den Würfel mit 12 Dreiecken, 74.078 Bildpixeln und 138.000 geblitteten Pixeln; dasselbe
   Fenster ohne Szene hat einen anderen Frame-Hash. Neu gerastert wird nur, wenn sich das Bild ändern
   kann: ein Schlüssel über Rect, Kamera, Licht, Hintergrund und Szeneninhalt entscheidet, und ein
   stehendes Fenster kostet deshalb nichts mehr für 3D (1600×900: 20,9 ms im ersten Frame, 18,4 ms in
   jedem folgenden — das Modell ist billiger als der Hash des Fensters).
   *Was fehlt, und das ist benannt:* Schatten und Texturen gibt es nicht, die Beleuchtung ist eine
   einzige Richtung, und das Bild ist bei 640 px Breite gedeckelt (ein 1600-px-Render pro Frame wäre
   der langsamste Teil der Anwendung). Ein Bild pro Sekunde statt sechzig ist hier Absicht: der
   Rasterizer ist die Referenz, an der ein GPU-Backend gemessen wird, nicht der Ersatz dafür.
   *Vorhanden (neu):* ein Bild, das ein **Agent** lesen kann. Ein PNG auf einem Runner liegt für eine
   Sandbox ohne Shell dort unerreichbar (Artefakt-ZIP hinter Token und 90-Tage-Ablauf, `<img>` rendert
   die Job-Summary nicht), also liest der Runner das Bild selbst: `frame.inspect` und `view.inspect`
   machen aus einer Fläche ein Zeichenraster aus Blockmittelwerten (zehn Stufen), die Palette mit
   Anteilen und zwei Fingerprints (`dhash` über Nachbarn, `ahash` über das Mittel — eine
   Helligkeitsverschiebung lässt beide stehen, ein Spiegelbild kippt alle 64 Bits). Zwei Kilobyte statt
   1,6 Megabyte; eine Lektüre der ganzen Fläche trägt den Hash der Fläche, also die Zahl, die der
   Render gemeldet hat. Die CI liest das Fenster mit und ohne Modell, prüft „kein helles Zeichen ohne
   Szene, hunderte mit" und legt die Lektüre in die Job-Summary. Die systematische Abwägung der Kanäle
   (mit Messungen, Lizenzen und dem, was jeder Kanal kostet) steht in
   [13 — Ein Bild, das ein Agent lesen kann](13-agent-bilder.md).
   *Vorhanden (neu):* **das PNG ist komprimiert.** Der erste Writer schrieb stored Deflate-Blöcke,
   weil der Build keinen Kompressor hatte: 1.620.788 Bytes für ein 900×600-Fenster. Jetzt liegt
   miniz 3.1.2 (MIT, `vendor/miniz/`, acht Dateien mit Hash in `vendor/miniz/MANIFEST.json`,
   Lizenztext in `licenses/MIT-miniz.txt`) im Baum und der Writer schreibt echtes Deflate: dasselbe
   Fenster **27.137 Bytes** (Faktor 60), ein 320×240-Render 2.205 (Faktor 105), 1600×900 13.075.
   Fremder Code wird mit `-w` übersetzt und als System-Header eingebunden — unser `-Werror` gilt für
   Code, den wir schreiben. Geprüft wird die Kompression von beiden Seiten: `test_deflate` dreht die
   Richtung mit demselben Bibliotheks-Dekompressor um (Adler-32 und CMF/FLG rechnet der Test selbst
   nach), und `tools/image/png_verify.py` dekodiert dieselbe Datei mit Pythons `zlib` — einer
   Implementierung, die miniz nie gesehen hat — und vergleicht die Pixel mit dem PPM. Erst damit sind
   Golden Frames im Baum und Base64 im Text Kanäle und keine Absichten ([13](13-agent-bilder.md)).
   *Vorhanden (neu):* **Objekte sind anwählbar.** Ein Bild beantwortet „wie sieht es aus", nicht „was
   ist das da" — und Farbe kann die zweite Frage nicht beantworten: zwei Objekte können dieselbe
   tragen, und das Viewportbild ist aus einer 2×-Fläche gefiltert, also ein Gemisch. `scene.pick`
   schickt deshalb einen Strahl durch das Pixelzentrum und rechnet gegen die Dreiecke
   (Möller–Trumbore; `det <= 1e-9` heißt Rückseite und zählt nicht — sonst „pickt" man die
   Bodenfläche von unten durch das Modell hindurch). Dass Bild und Klick dasselbe meinen, ist keine
   Zusicherung, sondern **eine** Funktion: `project_point` und `camera_ray` bauen ihre Basis aus
   demselben `make_basis()`, das `draw_mesh` benutzt, und der Test schreibt den Rundweg fest — der
   Strahl durch das Pixel eines Objektmittelpunkts trifft genau dieses Objekt. Die nächste Fläche
   gewinnt (strikt kleinerer Abstand; Gleichstand bleibt beim früheren Objekt, also deterministisch),
   und `frame.pick` ist derselbe Klick im Fenster: Fensterpixel über das geblittete Rechteck zurück
   in Bildpixel, Auswahl merken, im nächsten Frame `selection`, `selection_name` und
   `viewport_handles_selected` melden. Ein Klick auf die Leiste wählt ab, `scene.reset` nimmt die
   Auswahl mit — ein Index in eine Liste, die es nicht mehr gibt, ist keine Auswahl. 157 Checks in
   `test_scene`, 448 in `test_headless`.
   *Vorhanden (neu):* **die Auswahl ist sichtbar.** Eine Auswahl, die niemand sieht, ist ein Zustand
   ohne Anzeige; also malt der Rasterizer die **Silhouette** des gewählten Objekts ins Bild — und zwar
   außen, einen Pixel breit, 4-fach zusammenhängend (ein Diagonalnachbar ist kein Nachbar, deshalb hat
   der Ring keine Ecken). Innen wäre falsch: eine Innenlinie frisst genau den Rand, an dem man das
   Objekt erkennt. Gezeichnet wird sie auf dem **fertigen** Bild und nicht auf dem 2×-Ziel: ein Ring,
   der bei 2× einen halben Pixel breit ist, wird vom Box-Filter zu einem Dunst, und aus einer Kontur
   wird ein Nebel; deshalb wird der Id-Puffer vorher per **Mehrheit** heruntergerechnet (Gleichstand
   ⇒ kleinerer Id, also gewinnt die Hintergrundfarbe nur eine echte Mehrheit). Die Marke ist
   nachweisbar billig und folgenlos: `RasterStats::outline` zählt die Ringpixel (552 für einen Würfel
   im 276×500-Viewport, 858 für zwei), die Objektpixel sind dieselben wie ohne Auswahl, und dieselbe
   Szene ohne Auswahl ist **byte-gleich** — der Frame-Hash geht beim Wählen weg und beim Abwählen
   exakt wieder auf den alten Wert zurück, was beweist, dass die Marke der einzige Unterschied war.
   Die Auswahl selbst ist jetzt eine **Liste**: Klick ersetzt, Shift-Klick toggelt (ein Klick auf
   nichts ist mit Shift ein Fehlschlag, kein Abwählen), `frame.select` wählt per Index ohne Pixel,
   und der Report nennt `selection_count` und `selection_names` — die Zahl für Maschinen, die Namen
   für Menschen. 167 Checks in `test_application`, 448 in `test_headless`.
   *Vorhanden (neu):* **ein Rahmen, der durchsieht.** Ein Klick beantwortet „was ist an diesem Pixel"
   und bekommt die nächste Fläche; ein aufgezogener Rahmen beantwortet „was ist in diesem Bereich" —
   eine **räumliche** Frage, keine Sichtbarkeitsfrage. `Scene::objects_in_rect` projiziert die acht
   Ecken der Objektbox, nimmt deren Hülle und prüft den Überlapp, Kanten inklusive; ein Bein hinter
   einem Tisch liegt also im Bereich, und ein Rahmen, der es stillschweigend überspringt, wäre einer,
   dem man nicht traut. Zwei Fälle sind Absicht: eine Ecke **hinter der Kamera** heißt, die Projektion
   ist nicht durch die Ecken begrenzt, also zählt das Objekt als überlappend (eins zu viel wählen kann
   man rückgängig machen, eins zu wenig nicht); und ein Rahmen, der die Bildfläche nie erreicht, ist ein
   Klick auf die Leiste — er wählt ab, statt eine leere Auswahl zu behaupten. Gezogene Ecken werden
   sortiert, nicht geglaubt (von unten links nach oben rechts ist derselbe Rahmen), das Rechteck wird
   auf das Bild geklemmt, und die beiden Gesten können sich nicht widersprechen: der Test legt einen
   Ein-Pixel-Rahmen auf das Pixel, das ein Klick trifft, und verlangt dasselbe Objekt. 189 Checks in
   `test_scene`, 187 in `test_application`, 494 in `test_headless` — mit `scene.box` (Kamera, Bildgröße,
   Rechteck) und `frame.box` (zwei Fensterpixel) ist das auch ohne Maus prüfbar.
   *Vorhanden (neu):* **drei Verben, zwei Formen.** Das Verb ist die Taste: ohne Taste ersetzt der
   Rahmen die Auswahl, `add` (Shift) fügt hinzu, `subtract` (Alt) nimmt weg — und Wegnehmen ist nicht
   Leeren: ein Alt-Rahmen über nichts lässt die Auswahl stehen, ein Alt-Rahmen über alles leert sie.
   Die Form ist die Frage: `enclose` nimmt nur, was **ganz** im Rechteck liegt, und kehrt damit die
   Regel von oben um — was sich nicht begrenzen lässt (eine Ecke hinter der Kamera), kann nicht innen
   liegen und wird nicht umschlossen. Beide Regeln sind dieselbe Idee von zwei Seiten: sei auf der
   Seite falsch, die du rückgängig machen kannst. Der Test prüft die Invariante, die sie verbindet —
   **umschlossen ist immer auch berührt** —, und den Unterschied an dem einen Fall, an dem er sichtbar
   wird: ein Band, das durch ein Objekt schneidet, findet es in `touch` und nicht in `enclose`.
   `add` und `subtract` zusammen sind ein Satz und kein Münzwurf, weil ein Skript, das beides sagt,
   nicht weiß, was es will. 210 Checks in `test_scene`, 207 in `test_application`, 526 in
   `test_headless`.
   *Vorhanden (neu):* **die Geste.** Verb und Form waren bis hierher Funktionen, die ein Skript
   aufruft — `pick(x, y)`, `box_pick(x0, y0, x1, y1)` — und die eine Hand so nicht erzeugt. Jetzt gibt
   es `pointer_press/move/release/cancel` und dazwischen einen Zustandsautomaten (`app/gesture.h`,
   `box_op_name`, `Marquee`), der die drei Entscheidungen trifft, die in den Übergängen stecken: eine
   Presse, die weniger als **drei Gerätepixel** wandert, ist ein **Klick** (ein Band fragt „was ist in
   dieser Fläche", ein Klick „was liegt oben auf diesem Pixel" — bei verdeckten Objekten zwei
   Antworten); das **Verb wird bei der Presse** gelesen, nicht beim Lösen, damit ein Zug nicht mitten
   drin die Bedeutung wechselt; und **Alt gewinnt gegen Shift**, weil zwei Finger kein Widerspruch sind
   wie zwei Flags in `frame.box` — das falsche Objekt wegzunehmen ist rückgängig zu machen, das
   gemeinte nicht wegzunehmen fällt niemandem auf. Der Klick benutzt dieselben drei Verben: ersetzen,
   umschalten (Shift), wegnehmen (Alt, und auf einem nicht gewählten Objekt nimmt er nichts weg). Das
   Band wird gezeichnet, sobald es eines ist: **als Rahmen, nicht als Wäsche**, weil ein voll bedecktes
   Pixel in dieser Fläche ersetzt statt gemischt wird und eine halbtransparente Fläche deshalb ein Loch
   ins Bild schlüge; vier Items, kein 3D-Render, und ein Abbruch kehrt den Frame byte-gleich zurück
   (265 Items / `b0db76e3b3c9d7f5` → 269 / `d863aa168386502d` → 265 / `b0db76e3b3c9d7f5`). Vier Befehle
   sind dazugekommen (`pointer.down`, `pointer.move`, `pointer.up`, `pointer.cancel`), die Headless-Sprache
   hatte damit 30 (heute 32, siehe den nächsten Absatz). Was damals fehlte und benannt war: das
   Plattformfenster hatte **keine Eingabeschlange** — es pumpte Nachrichten, um zu schließen und zu
   skalieren, und reichte weder Maus noch Tastatur weiter; die Geste endete deshalb an der Anwendung.
   Damals 289 Checks in `test_application`, 726 in `test_viewport`, 588 in `test_headless`.

4. Eingabe + Keymaps, DPI-Skalierung 100–250 %.
   *Vorhanden:* `sculper/shell/input/keymap.{h,cc}` — Ereignisse, Bindings, Keymap-Tabelle und
   ein Prioritäts-Stack, in dem **die vordere Keymap gewinnt, auch wenn ihr Treffer deaktiviert
   ist** (so blockiert ein Modal eine globale Tastenkombination, ohne fremde Keymaps zu löschen).
   Modifikatoren werden exakt verglichen, Auto-Repeat ist eine eigene Ereignisart, Text geht nie
   durch eine Keymap, und `CLICK`/`DOUBLE_CLICK`/`CLICK_DRAG` sind Werte, die der Dispatcher aus
   seiner Geste stempelt — der Matcher bleibt eine reine Funktion eines Ereignisses und ist damit
   testbar. Das Vokabular ist nicht geraten: `sdna/keymap-5.2.json` hält Blenders Factory-Keymaps
   fest (280 Keymaps, 3.095 Bindings, 137 Tastennamen, 1.160 Operatoren), und
   `tools/compat/keymap_dump.py --coverage` schlägt fehl, wenn ein Name dort keine Entsprechung im
   Enum hat. Genau das ist beim ersten Lauf passiert: 41 Namen fehlten (N-DOF, Media, Action-Zones,
   Trackpad) und vier Auslösewerte; beides ist ergänzt.
   Dazu `sculper/shell/input/dispatch.{h,cc}`: die Gesten-Erkennung, ohne die jene drei Werte
   nicht vergebbar wären. Der Press geht **sofort** hinaus (kein Warten auf die Entscheidung, das
   wäre auf jedem Klick spürbar), ein Überschreiten der 4-px-Schwelle fügt ein zweites Press mit
   `Gesture::Drag` hinzu — genau das „Klick wählt, Ziehen bewegt"-Verhalten —, das Loslassen ohne
   Drag wird `CLICK`, und nur der genau zweite Klick einer Sequenz wird `DOUBLE_CLICK` (der dritte
   nicht). 93 Checks, inklusive der Fälle, die man sonst erst als Fehlerbericht sieht: Release ohne
   Press, Drag bricht die Klick-Sequenz, Uhr läuft rückwärts.
   Dazu `sculper/shell/input/platform_events.{h,cc}`: die Naht zum Betriebssystem. Sie enthält
   bewusst kein `windows.h` und kein `X11/Xlib.h`, sondern je einen Struct mit den Feldern, die die
   Plattform liefert, und eine reine Funktion darauf — sonst wäre keine der Regeln testbar, die hier
   zählen: **Win32-Tasten sind Positionen, X11-Keysyms sind Beschriftungen** (der Scan-Code benennt
   die physische Taste, damit eine Keymap über Layouts hinweg gilt); der Zehnerblock wird vom
   virtuellen Key entschieden, weil NumLock aus „8" zu „Pfeil hoch" macht; **AltGr ist nicht
   Strg+Alt** (sonst feuert jedes `@` auf einer deutschen Tastatur die Strg+Alt+E-Belegung); Text
   besteht aus **Codepunkten, nicht Code-Einheiten** (ein Emoji kommt als zwei `WM_CHAR`-Nachrichten,
   ein einsames Surrogat wird verworfen statt geraten); die Uhr ist 32 Bit und läuft nach 49,7 Tagen
   über (der Doppelklick darf daran nicht zerbrechen); das Rad zählt **Raststufen, nicht
   Nachrichten** (`WHEEL_DELTA` 120, ein Präzisionsrad schickt 30 — vier Nachrichten sind eine
   Stufe, nicht vier); und Zeigerkoordinaten kommen in physischen Client-Pixeln und gehen durch
   denselben `Scaler`, der gezeichnet hat. 441 Checks, inklusive Zeigerkoordinaten bei 100/150/200/250 %
   und negativ („-101 px / 1,5 = -67").
   *Vorhanden (neu):* **die Schlange und die Geste dahinter.** `sculper/shell/input/event_queue.{h,cc}`
   ist das Stück zwischen Plattform und Ereignisschleife, und es trifft drei Entscheidungen, die sonst
   implizit wären: **Bewegung ist Zustand, nicht Geschichte** (eine Bewegung, die auf eine Bewegung
   trifft, ersetzt sie — was ein Zug braucht, ist die letzte Position, nicht der Weg; `merged()` zählt
   das), **eine volle Schlange verwirft den Neuling und zählt ihn** (den ältesten zu verwerfen macht aus
   einer Presse ein Lösen ohne Presse), und **Fokusverlust ist ein Abbruch, kein Ereignis**
   (`cancel_pending()` entwertet die Schlange und sagt, wie viel — der Aufrufer bricht seine Geste ab,
   statt auf ein Lösen zu warten, das an ein anderes Fenster ging). Dazu `Application::handle` /
   `drain` / `focus_lost` / `escape`: Ereignisse werden zur selben Geste, die ein Skript über
   `pointer.*` erzeugt — ein Klick ist ein Klick, eine Strecke von drei Pixeln ein Band, Shift und Alt
   kommen aus der Modifikatormaske **des Ereignisses** (deshalb gilt der Zustand bei der Presse), und
   alles, was diese Schicht nicht besitzt (Tasten außer Escape, das Rad, die rechte Taste), wird
   **gezählt statt geschluckt** (`unhandled`), weil „die Taste tat nichts" sonst unfalsifizierbar wäre.
   Und die Plattformnaht liefert jetzt wirklich: `PlatformWindow::take_input` sammelt die
   Eingabenachrichten in einem Ring von 64 (eine Fensterprozedur darf nicht allokieren und nicht
   blockieren), entpackt die `lparam`-Bitfelder (Rad-Nachrichten tragen **Bildschirm**koordinaten,
   alle anderen Client-Pixel — `ScreenToClient`), holt die Modifikatoren aus `GetKeyState` und meldet
   per `has_focus()`, ob noch jemand zuhört. `main.cc` schließt den Kreis: Nachricht → `translate` →
   Schlange → `drain` → Frame. Die Geste ist damit nicht mehr nur beweisbar, sondern bedienbar — auf
   der einen Plattform, die ein Fenster hat.
   *Vorhanden (neu):* **die Tasten sind Daten, und was fehlt, ist eine Zahl.** `sculper/app/operators.{h,cc}`
   ist die Tabelle der Operatoren, die dieser Build wirklich hat — `object.select_all`,
   `view3d.select_box` und unser eigenes `sculper.gesture_cancel` —, und sie ist bewusst kurz: die
   Referenz nennt 1.160 Operatornamen, der Rest wird **gezählt statt geschluckt**. `Application` baut
   beim `open` einen Keymap-Stapel (`Sculper` → `3D View` → `Object Mode` → `Object Non-modal` →
   `Window`, das spezifischere zuerst, Blenders globale Keymap zuletzt) und schickt jede Taste
   hindurch; das Ergebnis ist ein Name, und `run_operator` sagt, ob es ihn gibt. `A` ist deshalb keine
   Zeile in unserem Code, sondern die Zeile `A → object.select_all` aus Blenders `Object Mode`-Keymap
   mit `action="SELECT"` — die Argumente werden gelesen (`[["action","DESELECT"]]`, ein Scanner für
   genau diese Form, kein JSON-Parser im Eingabepfad) und nicht aus der Taste geraten, sonst wären
   `A` und `Alt+A` derselbe Operator mit derselben Wirkung. Was die Referenz kennt und dieser Build
   nicht, steht als `refused` samt Namen im Bericht (`view3d.select_circle`, `wm.call_menu`) — „nichts
   passiert" und „das Gebundene ist nicht gebaut" sind zwei verschiedene Tatsachen. Unsere eine eigene
   Zeile heißt `sculper.gesture_cancel` und nicht `wm.cancel`, weil Blender gar keine globale
   Escape-Bindung hat (Escape ist die `CANCEL`-Zeile der obersten *modalen* Keymap) — ein Name, der
   in einem Dump-Vergleich als Zugabe erscheint statt als Abweichung. Eine deaktivierte Bindung ist
   ein absichtlicher Block und meldet `swallowed`, exakt verglichene Modifikatoren machen `Shift+A`
   zu `wm.call_menu` statt zu `A`, und `B` bewaffnet ein **Modal, das man sieht**: ein Zug von
   überall — auch aus dem Outliner — zeichnet ein auf das Bild beschnittenes Rechteck, der Release
   beendet es, und `tool` sagt im Bericht, ob es noch steht. 465 Checks in `test_keymap`, 93 in
   `test_dispatch`, 395 in `test_application`, 693 in `test_headless`.
   *Vorhanden (neu):* **der Viewport lässt sich drehen.** Orbit, Pan und Zoom sind Blenders eigene
   Zeilen (`MMB -> view3d.rotate`, `Shift+MMB -> view3d.move`, `Ctrl+MMB -> view3d.zoom`, dazu
   `WheelLeft/Right -> view3d.view_pan`) — keine neue Bindung, nur der Operator dahinter
   (`sculper/app/view_nav.{h,cc}`). Drei Entscheidungen: der Zug wird **von der Kamera aus gerechnet,
   mit der er begann** (nicht von der des letzten Ereignisses — sonst driften viele kleine Bewegungen
   woandershin als eine große, und `Escape` wäre nicht mehr gratis), **die Szene behält ihre Kamera**
   (der Viewport rendert mit einer Kopie in der Anwendung; ein Blick nach hinten darf nicht die
   Einstellung einer Datei ändern), und **Pan rechnet in Weltunits pro Pixel** aus Blickfeld und
   Bildhöhe, weil eine Rate, die den Zoomstand ignoriert, nah nutzlos und weit brachial ist. Das
   vertikale Rad zoomt **nicht**: die Factory-Keymaps binden im 3D-Fenster nur das horizontale, und
   eine Zoom-Zeile zu erfinden wäre die eine Bindung neben vier, die wir nicht erfunden haben. Die
   zweite eigene Zeile der Shell ist `Home -> sculper.view_reset` (zurück auf die Kamera der Szene:
   ein Blick, aus dem man nicht zurückkommt, ist eine Falle). Der Operator-Vorrat wächst damit von
   drei auf acht Namen, und der Bericht nennt die Winkel: `view_yaw`, `view_pitch`, `view_distance`,
   `nav`, `view_moved`. 453 Checks in `test_application`, 734 in `test_headless`.
   *Vorhanden (neu):* **die Standardansichten**, ebenfalls ohne eine einzige neue Bindung:
   `Numpad1/3/7` (und Strg für die Gegenseite) sind `view3d.view_axis` mit `type=FRONT/BACK/RIGHT/
   LEFT/TOP/BOTTOM`, `Home` ist `view3d.view_all`, `Numpad .` ist `view3d.view_selected`, `Numpad 0`
   ist `view3d.view_camera`, und `Numpad 5` (`view3d.view_persportho`) wird **abgelehnt** — dieser
   Rasteriser ist perspektivisch, und ein Schalter, der nichts tut, ist schlimmer als ein „kann ich
   nicht" mit Namen. Drei Entscheidungen: die **Polansichten gehen nicht durch `orbit`** (bei 90° sind
   Blickrichtung und Hochachse parallel; `view_axis(TOP)` setzt die Hochachse auf +Y und den Pitch
   exakt auf 90, statt bei 89,9° zu klemmen, was sichtbar keine Draufsicht ist); **`view_all` rahmt
   eine Kugel** statt einer Kiste (drehinvariant, also aus jeder Richtung gleich, und die Blickrichtung
   bleibt erhalten — Rahmen ist Zoom plus Zielpunkt, kein Sprung auf eine Achse); und die eigene
   `sculper.view_reset`-Zeile aus dem Schritt davor ist **wieder weg**, weil `Numpad 0` der bessere Weg
   zurück ist — eine eigene Bindung, die die Referenz ausdrücken kann, ist eine zu viel. Der
   Operator-Vorrat: elf Namen (acht aus der Referenz, drei eigene), und die Shell-Keymap hat wieder
   genau eine Zeile. 518 Checks in `test_application`, 760 in `test_headless`.
   *Vorhanden (neu):* **der Werkzeug-Stapel** — und damit ist die linke Maustaste keine Sonderregel
   mehr. Ein Werkzeug ist eine Keymap (`3D View Tool: Select Box`, `… Tweak`), die vor der des Editors
   liegt; `tools.h` kennt beide, und `tool_operator()` liest den Operator aus der Zeile der Fabrik-Tabelle
   zurück, statt ihn ein zweites Mal zu buchstabieren. Das Verb eines Bandes kommt jetzt aus den
   **Argumenten** der Zeile (`mode="ADD"/"SUB"`, `toggle`, `deselect_all`) statt aus einer eigenen
   Rechnung über `Shift`/`Alt`: `Ctrl+Ziehen` nimmt weg, weil die Zeile das sagt, und `Alt+Klick` tut
   nichts mehr, weil die Referenz es nie gebunden hat. Eine Presse, die kein `PRESS` will, wird als
   `CLICK_DRAG` noch einmal gefragt — beide Werkzeug-Keymaps binden die linke Taste so, und erst die
   Freigabe weiß, ob es ein Klick war. `view3d.select` ist damit da (zwölf Operatoren), also wählt auch
   die **rechte** Taste, wie `3D View` es sagt. Was fehlt, wird abgelehnt statt umgedeutet:
   `mode="AND"` (Schnittmenge) und, unter Tweak, `Ctrl+LMB -> view3d.select_lasso`. `B` bewaffnet
   weiterhin genau ein Band (`box_armed`) und wechselt das Werkzeug nicht; das tut `set_tool`, und der
   Schritt danach ist das Werkzeug-Popup, das es aufruft. 595 Checks in `test_application`,
   805 in `test_headless`.
   *Vorhanden (neu):* **das Werkzeug-Popup** — `Space` (`Window`) ist `wm.toolbar`, das Popup zeigt die
   Keymap `Toolbar Popup`, und deren fünf Zeilen sind `wm.tool_set_by_id` mit einem Werkzeug-Namen
   (`builtin.select_lasso`, `builtin.measure`, `builtin.cursor`, `builtin.transform`, `builtin.select`).
   Vier davon hat dieser Bau nicht: sie stehen gedimmt mit ihrer Referenz-Kennung in der Liste, und die
   Taste ist ein `refused` mit Namen. `W` schaltet auf Tweak (`set_tool`), und danach ist die linke
   Taste `view3d.select` — der Wechsel ist im Textkanal nachweisbar. Gezeichnet wird ein Kasten über der
   Bildecke, eine Zeile pro Werkzeug, der aktive Eintrag mit Balken; Escape, eine Wahl oder Fokusverlust
   schließen ihn, weil ein Popup, das offen bleibt, ein Modus ist. Vierzehn Operatoren, 654 Checks in
   `test_application`, 844 in `test_headless`.
   *Vorhanden (neu):* **die Modalkarte der Geste** — solange ein Band oder Klick offen ist, liegt die
   aus der Referenz gelesene Keymap `Standard Modal Map` ganz vorn (acht Zeilen; übernommen werden
   `Esc → CANCEL`, `Enter`/`NumpadEnter → APPLY`, die anderen fünf werden gezählt: Snapping und der
   `LMB(ANY)`-Apply, den hier das Loslassen schon tut). `sculper.gesture_confirm` ist damit der
   fünfzehnte Operator, und `Escape` hat zwei Antworten, die sich benennen lassen: `"keymap":"Sculper"`
   ohne offene Geste, `"keymap":"Sculper Modal"` mit. Fünfzehn Operatoren, 710 Checks in
   `test_application`, 877 in `test_headless`.
   *Vorhanden (neu):* **der erste modale Operator im engeren Sinn** — `G` (`transform.translate` in
   `Object Mode`) öffnet einen Move, der Zeiger führt ihn, `LMB`/`Enter`/`NumpadEnter`/`Space`
   bestätigen, `Esc`/`RMB` verwerfen. Die Karte dafür ist `Sculper Transform`: sechs der 56 Zeilen aus
   der Referenz' `Transform Modal Map` (2× `CANCEL`, 4× `CONFIRM`), die anderen fünfzig — Snapping,
   Proportional Editing, Achsen-Constraints, der Wechsel `G`/`R`/`S` mitten im Zug — werden gezählt
   statt nachgebaut, weil eine Zeile ohne Operator jeden `Strg`-Druck zu einem `refused` machen würde
   (die sechs Achsenzeilen sind inzwischen übernommen, weil es ihren Operator gibt; s. u.).
   Drei Entscheidungen: **die Szene selbst** (der Move schreibt die Vertices des Dokuments, das die
   Sitzung geliehen hat — ein Edit in einer privaten Kopie ist einer, den niemand speichern kann);
   **absolute Offsets** (jedes Vertex aus `Original + Offset`,
   damit zwanzig Züge plus `Esc` exakt beim Start landen); und **`Scene::revision()` im Bildschlüssel**
   (vorher veraltete nur die Kamera den Viewport-Cache, ein Move hätte das alte Bild stehen lassen).
   `move_offset()` ist null, sobald der Move vorbei ist — ein bestätigter Move wird aus der Szene
   gelesen, nicht aus dem nächsten Bericht. Sechzehn Operatoren, 761 Checks in `test_application`,
   921 in `test_headless`.
   *Vorhanden (neu):* **der Undo-Stapel** — `Ctrl+Z`/`Ctrl+Shift+Z` sind `ed.undo`/`ed.redo` aus der
   Referenz-Keymap `Screen`, die als gefilterte Kopie `Sculper Screen` hinter `Window` liegt (damals 2
   von 26 Zeilen übernommen, 24 gezählt — die Referenz bindet `Ctrl+Z` zweimal, einmal für das
   Asset-System; seit dem Justier-Kasten sind es 3).
   `History` hält **Schnappschüsse der Vertices** statt Befehlsketten: das Rückwärts eines Moves müsste
   sonst genau dort richtig sein, wo das Vorwärts richtig ist — eine zweite Implementierung jedes
   Operators. Eine Stufe gilt nur für ein Dokument **gleicher Form**: hat die Szene seit der Stufe ein
   Objekt dazubekommen, wird sie abgelehnt und der Stapel fällt, weil das Zurücksetzen der Vertices das
   neue Objekt löschen würde; `scene.add`, `scene.import` und `scene.reset` sagen es dem Stapel sofort
   (`forget_history`), und die Prüfung sitzt zusätzlich im Stapel selbst. Die Tiefe ist auf 32 Stufen begrenzt und steht im Bericht (`"undo"`, `"redo"`,
   `"undo_label"`); ein Schnappschuss wird beim Beginn des Moves genommen und erst beim Bestätigen zur
   Stufe, ein abgebrochener oder ein leerer Move hinterlässt keine. `Ctrl+Z` während eines offenen
   Moves verwirft zuerst den Move; `set_scene` ist ein neues Dokument und löscht die Historie. Zwei
   neue Operatoren (`ed.undo`, `ed.redo`) und zwei neue Befehle im Textkanal (`edit.undo`,
   `edit.redo`) — achtzehn Operatoren, 1011 Checks in `test_application`, 978 in `test_headless`.
   *Vorhanden (neu):* **der Justier-Kasten** — `F9` ist die Referenzzeile `screen.redo_last` aus
   `Screen` (Zeile 9 von 26; die Ebene antwortet damit auf drei ihrer Zeilen), und was sie öffnet, ist
   die letzte Operation mit ihren Zahlen. Drei Entscheidungen: **ein Schritt bleibt ein Schritt** (der
   Undo-Stapel hält die Vertices von vor dem Move, eine Justierung schreibt dieselben Objekte aus
   denselben Originalen neu — `undo` bleibt 1, und `Ctrl+Z` nimmt das Ganze zurück statt der halben
   Justierung); **`Esc` schließt den Kasten und nicht den Move** (der Wert, zu dem es zurückkehrt, ist
   der Offset beim Öffnen, nicht null — ein Justier-Kasten, der beim Zumachen den Move wegwirft, wäre
   ein zweiter Undo-Knopf); und **der Kasten steht unten links, der Werkzeug-Popup oben links** (zwei
   Fragen, zwei Ecken — und zwei Kästen in einer Ecke sind zwei Kästen übereinander, sobald ein Move
   bei offenem `Space` bestätigt wird). Das Bild darunter bleibt dasselbe: `viewport_hash` unverändert,
   Frame-`hash` anders. Ein neuer Operator, ein neuer Befehl (`edit.redo_last`, damit ein Skript `F9`
   ohne Tastatur sagen kann), ein neuer Tastname (`f9`) — neunzehn Operatoren, 36 Befehle, 1099 Checks
   in `test_application`, 1071 in `test_headless`, 741 im Viewport-Pass. Und zwei Reihenfolgen, die
   sonst einen halb offenen Modus hinterlassen: `F9` **während** eines Moves öffnet nichts (der Move
   schreibt gerade die Stufe, die der Kasten anfassen würde), und ein neues `G` bei offenem Kasten
   schließt ihn an Ort und Stelle — mit seinen Zahlen, nicht gegen sie.
   *Vorhanden (neu):* **die Achsen-Constraints** — `X`, `Y`, `Z` und ihre `Shift`-Zwillinge, sechs
   Zeilen der `Transform Modal Map`, jetzt **übernommen** statt gezählt: `sculper.transform_axis` liest
   `[["axis","X"]]` und optional `[["plane",true]]`, und der Bericht jedes Moves trägt den Zustand in
   einem Feld `constraint` (`none`, `x`, `plane_x`, …). Vier Entscheidungen: **eine Maske, kein Zweig**
   (`transform_axis_mask` übersetzt den Zustand in einen Vektor, den Move, Justier-Kasten und Bericht
   gemeinsam mit dem Offset multiplizieren — eine Antwort auf „welche Komponenten zählen?" statt drei
   Stellen, die sich einig sein müssen); **dieselbe Taste lässt wieder los** (Blenders Regel, und der
   Offset wird dafür neu aus dem Zeiger gerechnet, damit ein diagonaler Zug beim Zurücknehmen wieder
   diagonal ist statt zwei geerbte Nullen); **die Einschränkung gehört zum Schritt** (sie wird beim
   Bestätigen in die letzte Operation übernommen, `F9` justiert in derselben Ebene, ein neuer Move
   startet frei); und **die Null ist eine Null** (eine maskierte Komponente wird auf `+0.0` gesetzt
   statt `-0.016 * 0 = -0.0` als `-0.000` in den Bericht zu schreiben, wo es wie ein Rechenfehler
   aussieht). Ausserhalb eines Moves blieb `X` die Taste der Referenz (`object.delete` in
   `Object Mode`) und wurde als `refused` mit Namen beantwortet — bis der sechsundsiebzigste Schritt sie
   beantwortete. Ein neuer Operator (zwanzig),
   1232 Checks in `test_application`, 1123 in `test_headless`, 47.106 insgesamt.
   *Vorhanden (neu):* **Proportional Editing** — `O` in `Object Mode` ist die Referenzzeile
   `wm.context_toggle` mit `tool_settings.use_proportional_edit_objects` (bis hierher der Grund, warum
   `O` als `refused` im Bericht stand), und acht Zeilen der `Transform Modal Map` stellen den Radius
   ein: `PageUp`/`PageDown` und das Rad, jede mit und ohne `Shift`, als ein Operator `sculper.falloff`
   mit einem `step`-Argument. Vier Entscheidungen: **das Gewicht gehört zum Vertex, nicht zum Objekt**
   (der Nachbar wird nicht starr mitgeschoben — seine nahe Seite kommt weiter mit als seine ferne, und
   der Test misst `|Offset| · weight(Abstand)` für jedes Vertex, monoton fallend); **`O` ist ein
   Werkzeugzustand, kein Modus des Moves** (der Move kopiert ihn beim Start und behält ihn, wie die
   Referenz ihren Transform-Zustand beim Invoke liest); **eine Stufe, auch mit Falloff** (der
   Undo-Schnappschuss ist die ganze Szene, also nimmt `Ctrl+Z` die Nachbarn mit, geprüft über den
   Bild-Hash; `F9` öffnet mit demselben Radius, und `Esc` nimmt eine im Kasten gedrehte Weite mit dem
   Offset zurück); und **das Rad läuft rückwärts** (`WHEELDOWNMOUSE` → `PROPORTIONAL_SIZE_UP`, wie die
   Referenz es bindet; der Schritt ist ×1,1 und auf 0,01…100 geklemmt). Die Referenz legt auf jede
   `PageUp`-Taste *zwei* Zeilen (IK-Kette und Falloff); gepusht wird die Falloff-Zeile, die IK-Zeile
   gezählt — zwei Zeilen auf einem Akkord hiessen, dass eine davon nie antwortet. Zwanzig der 56 Zeilen
   sind damit übernommen, 36 gezählt. Zwei neue Operatoren (zweiundzwanzig), ein neuer Befehl
   (`tool.proportional`, 37 Befehle) und zwei neue Tastnamen (`pageup`, `pagedown`); 1482 Checks in
   `test_application`, 1236 in `test_headless`, 47.469 insgesamt.
   *Vorhanden (neu):* **Präzision mit `Shift`** — die zwei `PRECISION`-Zeilen der `Transform Modal Map`
   (`LEFT_SHIFT` und `RIGHT_SHIFT`, beide `any`) sind jetzt übernommen statt gezählt: ein Operator
   `sculper.precision`, der kein Argument liest, sondern das Ereignis. Vier Entscheidungen: **der
   Zustand, nicht der Druck** (Druck und Auto-Repeat heissen «an», Loslassen «aus»; ein Aufruf ohne
   Ereignis wird abgelehnt, weil ein geratenes «an» den nächsten Zug zehnmal langsamer macht, ohne dass
   jemand sieht warum); **der Offset wird neu gerechnet, nicht skaliert** (der Faktor sitzt in
   `offset_for`, also springt das Objekt im Moment des Druck auf ein Zehntel und beim Loslassen zurück,
   ohne die Maus loszulassen — dieselbe Stelle, die schon die Achsenmaske und den Falloff trägt);
   **der Zustand stirbt mit der Operation** (`Enter`, `Esc` und das Schliessen des Kastens setzen ihn
   zurück, und ein `G` bei gehaltenem `Shift` beginnt frei, weil die Karte den Druck eines Modifiers
   sieht und nicht seinen Zustand); und **der Kanal kann jetzt loslassen** (`input.event` kennt `keyup`
   und die Namen `leftshift`/`rightshift`, `input.drain` und `edit.redo_last` tragen `precision` — ein
   Test dieser Zeilen hätte sonst die Taste für immer unten). Zweiundzwanzig der 56 Zeilen sind damit
   übernommen, 34 gezählt. Ein neuer Operator (dreiundzwanzig) und zwei neue Tastnamen; 1553 Checks in
   `test_application`, 1283 in `test_headless`, 47.587 insgesamt.
   *Vorhanden (neu):* **`R` dreht um die eigene Mitte** — `transform.rotate` ist die Referenzzeile aus
   `Object Mode` (Zeile 45), die bis hierher als `refused` im Bericht stand, und sie ist die **zweite
   Transformation auf derselben Modalkarte**: `Esc`, `Enter`, `X`/`Y`/`Z`, `Shift` und das Rad bedeuten
   dasselbe, nur was der Zeiger schreibt, ist ein Winkel statt eines Offsets. Vier Entscheidungen: **die
   Mitte ist die Auswahl** (Mittelwert der gewählten Vertices — derselbe Punkt wie beim Falloff —, mit
   derselben Kamera auf die Bildebene projiziert, mit der der Viewport zeichnet; ohne diese Projektion
   wäre „der Winkel der Hand" eine Behauptung, und der Test legt den Zeiger mit `render::project_point`
   ein Viertel Umdrehung entfernt hin); **der Winkel wird in Schritten gezählt** (die Differenz zweier
   Ereignisse ist die kurze Richtung, aufsummiert zur Umdrehung — deshalb darf eine Hand zweimal im
   Kreis gehen und nichts springt an der Naht); **erst der Blick, dann `X`/`Y`/`Z`** (ohne Taste dreht
   `R` um die Blickachse, `X`/`Y`/`Z` nennen eine Weltachse, die `Shift`-Zwillinge für eine Drehung
   dieselbe Achse — eine Drehung *in* einer Ebene ist eine um ihre Normale; die Achse steht im Bericht
   als `constraint`); und **`Shift` teilt den Winkel** (ein Zehntel wie beim Verschieben, weil der
   Winkel aus dem aufsummierten Handwinkel neu gerechnet wird; `Enter` legt **eine** Stufe (`Rotate`) in
   den Undo-Stapel, `Esc` stellt bitgenau zurück). Damals schwieg `F9` noch — die drei Zahlen des
   Kastens waren eine Verschiebung, und eine Drehung wurde als *nächste* Lücke benannt statt falsch
   justiert; **seit Schritt 63** öffnet sich der Kasten auch hier, mit einer Zeile `Angle`. Mit Proportional Editing skaliert das Falloff-Gewicht den **Winkel**, nicht den
   Abstand: jeder Nachbar behält seinen Abstand zur Mitte, sonst wäre es eine Skalierung. Ein neuer
   Operator (vierundzwanzig), ein neues Berichtsfeld (`angle` in `input.drain`), 1760 Checks in
   `test_application`, 1336 in `test_headless`, 47.847 insgesamt.
   *Vorhanden (neu):* **`S` skaliert um die eigene Mitte** — `transform.resize` (`Object Mode`, Zeile 50)
   ist die dritte Transformation auf derselben Modalkarte, und sie ist die, für die die Achsenmaske
   geschrieben wurde. Vier Entscheidungen: **ein Verhältnis, kein Zuwachs** (der Faktor ist
   `radius / start_radius`, beides in Pixeln des Bildes über dieselbe Projektion wie bei der Drehung;
   ein Griff, der auf dem Drehpunkt beginnt, hat nichts zu teilen — dann ist der Bezug ein Pixel, die
   kleinste Distanz, die das Fenster ausdrücken kann, statt einer Division durch null); **die Maske ist
   die ganze Antwort** (`X` skaliert eine Komponente, `Shift+X` die zwei der Ebene — `transform_axis_mask`
   liefert genau den Vektor, den der Schreiber pro Komponente liest —, und der Faktor bleibt, weil er
   nicht davon abhängt, welche Komponenten ihm folgen dürfen); **`Shift` teilt den Abstand zur Eins**
   (aus zweifacher Größe wird 1,1, nicht 0,2: die Auswahl kann nicht durch eine gehaltene Taste auf null
   schrumpfen oder sich umstülpen, und die Regel ist dieselbe wie beim Verschieben und Drehen); und
   **eine Stufe** (`Enter` legt `Scale` in den Undo-Stapel, `Esc` stellt bitgenau zurück; der Kasten
   blieb hier zunächst zu, weil seine drei Zahlen eine Verschiebung sind — Skalierung und Drehung
   teilten sich diese Lücke, sichtbar als leere `last_operation`, und **seit Schritt 63** ist sie
   geschlossen). Mit Proportional Editing skaliert das
   Falloff-Gewicht den **Faktor** pro Vertex (`1 + (f−1)·weight`), sodass die Richtung vom Drehpunkt für
   jedes Vertex dieselbe bleibt — sonst würde der Abstandsvektor selbst skaliert und ein Vertex im
   Drehpunkt bewegte sich nie. Ein neuer Operator (fünfundzwanzig), ein neues Berichtsfeld (`factor` in
   `input.drain`), 2063 Checks in `test_application`, 1387 in `test_headless`, 48.201 insgesamt.
   *Vorhanden (neu):* **ein Kasten für alle drei Transformationen** (`F9` nach `G`, `R` und `S`) — die
   Lücke, die die beiden vorigen Schritte benannt hatten. Der Schritt, nicht der Kasten, weiss was er
   ist: `LastOperation` trägt ein `TransformKind` (`kTranslate`/`kRotate`/`kScale`, benannt von
   `transform_kind_name` als `translate`/`rotate`/`resize` — die Namen der Referenzzeilen), und
   `apply_last_offset()` ist `apply_last_operation()` geworden, mit drei Schreibern statt einem. Vier
   Entscheidungen: **eine Zeile für eine Zahl** (der Kasten behält Titel plus drei Zeilen, weil eine
   Höhe, die mit der Operation wechselt, bei jedem `F9` das Bild darunter verschiebt — aber eine Drehung
   zeigt `Angle` in Grad und eine Skalierung `Factor`, und die beiden Zeilen ohne Zahl sind leer statt
   erfunden: ein Faktor 1,236 in einem Kästchen `Y` wäre eine Zahl an der falschen Stelle); **ein Zug,
   drei Ableitungen** (`adjust_last_operation()` rechnet je Art aus dem Zeigerstand neu — Strecke für
   den Move, Winkelunterschied für die Drehung, Abstandsverhältnis für die Skalierung —, absolut statt
   aufsummiert, damit `Esc` bitgenau auf den Wert beim Öffnen zurückfindet); **der Faktor skaliert das
   Verhältnis** (`Shift` teilt im Kasten die Änderung seit dem Öffnen: `base · (1 + (r−1)/10)`, nicht
   `1 + (f−1)/10` — der Schritt ist schon eine Skalierung, und die Hand wird feiner statt auf einen
   anderen Wert zu springen); **die Achse gehört zum Schritt** (der Schritt merkt sich die Blickachse
   vom Bestätigen, sonst würde `F9` nach einem Kameraschwenk die Drehung um eine andere Achse wiederholen
   — der Test orbitet nach der Drehung mit `Numpad1` und prüft, dass das Öffnen des Kastens keinen
   Vertex bewegt); und **dieselben Schreiber, dieselbe Achse, derselbe Falloff** (`X` wechselt
   im Kasten die Achse einer Drehung und die Maske einer Skalierung, `PageUp`/`PageDown` und das Rad
   ändern den Radius, `Esc` nimmt beides mit zurück, und `undo` bleibt während des Justierens `1`, weil
   derselbe Schritt neu geschrieben wird). `edit.redo_last` meldet dafür zusätzlich `angle` und `factor`;
   die Kartenzeilen `X`/`Y`/`Z` der Modalkarte gelten jetzt in allen drei Transformationen (22 von 56,
   unverändert), und die Fehler, die die Tests fanden, waren zwei Testfehler und keiner im Code: eine
   Hand, die sich nur vom Drehpunkt weg bewegt, ändert ihren Winkel nicht, und ein Zeiger, der beim
   Öffnen des Kastens schon still steht, hat den Faktor eins. 2309 Checks in `test_application`, 1407 in
   `test_headless`, 48.467 insgesamt.
   *Vorhanden (neu):* **das Snapping** — die fünf restlichen Zeilen der `Transform Modal Map`, die seit
   dem ersten Modal-Schritt gezählt wurden: `SNAP_INV_ON`/`SNAP_INV_OFF` auf `LeftCtrl` und `RightCtrl`
   (Druck und Loslassen) und `SNAP_TOGGLE` auf `Shift+Tab`, als zwei Operatoren (`sculper.snap`,
   `sculper.snap_toggle`). Fünf Entscheidungen: **`Ctrl` invertiert** (das `INV` der Referenz ist die
   Gestaltung: Snapping ist eine Einstellung `snap_enabled` plus ein Tastenzustand, in Kraft per
   Exklusiv-Oder — wer es eingeschaltet hat, hält `Ctrl`, um frei zu ziehen, und der Bericht trägt beide
   Felder, weil „an" hier zwei Dinge heißen kann); **drei Raster statt einem** (ganze Welteinheiten,
   fünf Grad, Zehntel Faktor — `kSnapStep`, `kSnapAngleDegrees`, `kSnapFactorStep`, und der Faktor bleibt
   mindestens ein Zehntel, weil eine gerastete Skalierung auf null einen Punkt hinterlässt, aus dem keine
   Hand ihn zurückzieht); **gerastet wird, wo die Zahl entsteht** (`snap_to` sitzt in der Ableitung aus dem
   Zeiger und in den Gettern, die das Bild liest, nicht im Bericht: der Offset, den `input.drain` druckt,
   ist derselbe, den die Vertices tragen); **der Tastenzustand stirbt mit der Operation, die Einstellung
   nicht** (`Enter` und `Esc` setzen `snap_inverted` zurück wie `Shift` es mit `precision` tut, und
   `Shift+Tab` liegt nur in der Modalkarte der Transformation — die Einstellung lässt sich also auch nur
   während eines Zugs umlegen, was die Referenz ist und keine Auslassung); und **der Justier-Kasten rastet
   mit** (dieselbe Ableitung, also gilt `Ctrl` im `F9`-Kasten genauso, `Esc` findet den Wert beim Öffnen
   bitgenau wieder, `undo` bleibt `1`). Nebenbei zwei Kleinigkeiten, die nur ein Test findet: eine
   gerastete Null wird auf `+0.0` normalisiert (`round` behält das Vorzeichen, und `-0.000` in einem
   Bericht sind zwei Nullen), und `snap_to` mit einer Schrittweite ≤ 0 gibt den Wert unverändert zurück
   statt durch null zu teilen. Siebenundzwanzig der 56 Zeilen sind damit übernommen, 29 gezählt; zwei neue
   Operatoren (siebenundzwanzig), zwei neue Berichtsfelder (`snap`, `snap_enabled`) und zwei neue
   Tastnamen (`leftctrl`, `rightctrl`). 2411 Checks in `test_application`, 1452 in `test_headless`,
   48.614 insgesamt.
   *Vorhanden (neu):* **`G`, `R` und `S` wechseln mitten im Zug** — die drei Zeilen, die eine
   Transformation *nennen* statt einer Zahl (`TRANSLATE`, `ROTATE`, `RESIZE`), als ein Operator
   `sculper.transform_switch` mit einem `mode`-Argument (dieselbe Form wie die sechs Achsenzeilen). Die
   Regel in einem Satz: **der Zug wechselt die Art, nicht den Ausgangspunkt.** Fünf Entscheidungen: **das
   Bild, wie es steht, wird der neue Anfang** (die Vertices werden beim Wechsel zu den neuen Originalen,
   die Zahl der neuen Art startet neutral — und `reapply_move` schreibt bei einem neutralen Wert die
   Originale wortwörtlich zurück, weil `pivot + (vertex − pivot)` nicht immer dieselbe Bitfolge ist und
   ein Wechsel das Modell nicht um einen Rundungsschritt bewegen darf; der Test vergleicht die Vertices
   byteweise); **die Mitte zieht mit** (der Drehpunkt wird aus den neuen Originalen neu gerechnet, also
   dreht eine Verschiebung-then-Drehung das *verschobene* Objekt um seine eigene Mitte); **eine Stufe,
   ein `Esc`, ein `Ctrl+Z`** (der Sitzungs-Schnappschuss bleibt unangetastet, `Enter` legt eine Stufe an,
   deren Name die Endart ist, und `Esc` stellt aus dem Schnappschuss wieder her — nicht aus den
   Originals, die der Wechsel neu geschrieben hat, sonst wäre es ein halbes `Esc`); **ein neutral
   endender gewechselter Zug ist trotzdem eine Stufe** (ein `baked`-Merkmal der Sitzung sagt, ob die Hand
   etwas getan hat — die Zahl der aktuellen Art sagt nur, was *sie* getan hat); und **die Achse bleibt**
   (`X` beschränkt den Move und danach die Drehung; eine andere Maske mit demselben Namen). Nebenbei:
   `G` bei offenem `F9`-Kasten schließt ihn weiterhin und startet den Move, obwohl die Zeile jetzt in der
   Modalkarte liegt statt in `Object Mode`. Dreißig der 56 Zeilen sind damit übernommen, 26 gezählt; ein
   neuer Operator (achtundzwanzig). 2487 Checks in `test_application`, 1497 in `test_headless`, 48.735
   insgesamt.
   *Vorhanden (neu):* **die Kugel** — `R` ein zweites Mal während einer Drehung, die Zeile `TRACKBALL`,
   die in der Referenz auf demselben Akkord liegt wie `ROTATE` und deshalb nie gepusht werden kann: eine
   Keymap hält einen Akkord einmal, die erste Zeile gewinnt (dieselbe Regel, die die IK-Zeilen kostet).
   Also wird sie gezählt — und der Operator, den die `ROTATE`-Zeile ruft, antwortet auf den zweiten Druck.
   Fünf Entscheidungen: **die Achse liegt in der Bildebene** (flach dreht um die Blickrichtung, die Kugel
   um die Achse quer zum Zug — nach rechts rollt um Bild-Oben, nach unten kippt die Oberseite zum
   Betrachter; der Test prüft beides über Skalarprodukte gegen `forward` und das Bild-Oben); **ein Radius,
   ein Viertel Umlauf** (Radius = halbe kürzere Viewport-Kante, der Winkel ist der Abstand vom Griffpunkt —
   absolut, also ist ein Zug zurück an den Griffpunkt wieder null und dasselbe Bild Bit für Bit);
   **Snapping und `Shift` gelten unverändert** (der Rollwinkel rastet auf fünf Grad und wird gezehntelt,
   weil er ein Winkel ist); **`X` schlägt die Kugel** (eine Beschränkung ist eine Entscheidung über das
   Modell, die Kugel nur die Art, wie die Hand fährt — bewiesen an den Vertices, nicht am Feld); und **ein
   Wechsel bäckt in beide Richtungen** (`R` ein drittes Mal gibt die Drehung an die flache Art zurück, mit
   dem gerollten Bild als neuem Anfang — dieselbe `bake_picture`, die schon `G`/`R`/`S` mitten im Zug
   benutzt, also eine Stufe, ein `Esc`, ein `Ctrl+Z`, und `F9` justiert um die Achse, um die wirklich
   gedreht wurde). Der Bericht bekommt ein Feld `trackball`; die Zahlen bleiben bei dreißig gepushten und
   26 gezählten Zeilen (die Kugel ist eine davon, erreicht über eine andere) und bei achtundzwanzig
   Operatoren — kein neuer Operator, eine neue Antwort. 2614 Checks in `test_application`, 1533 in
   `test_headless`, 48.898 insgesamt.
   *Vorhanden (neu):* **die Achse, die der Hand folgt** — `C` (`CONS_OFF`), `Mittel` (`AUTOCONSTRAIN`)
   und `Shift+Mittel` (`AUTOCONSTRAINPLANE`), drei Zeilen, die alle dieselbe Frage beantworten: welche
   Komponenten darf die Hand schreiben. Vier Entscheidungen: **die Achse wird nie gespeichert** (sie wird
   bei jedem Ereignis aus dem schon vorhandenen Zug gerechnet, also folgt sie der Hand — zwei verschiedene
   Züge in einer Sitzung geben zwei Achsen); **eine ausdrückliche Beschränkung schlägt die automatische**
   (`X` ist eine Entscheidung, die Mitteltaste eine Gewohnheit — an den Vertices geprüft, nicht am Feld);
   **`C` nimmt beides zurück** (der Benutzer, der „frei" sagt, meint nicht die eine oder die andere, und
   die Zahl wird aus dem Zeiger neu gerechnet statt aus der alten geschnitten); und **die Tasten sterben
   mit dem Zug**, wie `Shift` und `Ctrl`. Dazu eine Lücke, die der Test aufgedeckt hat: das Loslassen eines
   Knopfes wurde während eines Zugs verschluckt — für einen *gehaltenen* Zustand ist das eine Falle, jetzt
   fragt der Zug erst die Modalkarte.
   *Vorhanden (neu):* **die Snap-Quelle** — die vier restlichen Zeilen des Werkzeug-Vokabulars: `ADD_SNAP`
   auf `A` und `Ctrl+A`, `REMOVE_SNAP` auf `Alt+A`, `EDIT_SNAP_SOURCE_OFF/_ON` auf `B` (zwei Zeilen auf
   einem Akkord, also die erste gepusht und die zweite gezählt — ein Schalter statt zweier). Fünf
   Entscheidungen: **`A` legt einen Weltpunkt auf die Ebene durch den Drehpunkt** (ein Bild hat pro Pixel
   eine Tiefe; eine zweite zu erfinden wäre ein Ort, den niemand gewählt hat); **eine Quelle schlägt das
   Raster** (ein Punkt ist genauer als ein Schritt — mit Snapping landet der Drehpunkt exakt auf der
   Quelle); **welche Quelle, entscheidet die Zeigerposition** und nicht der Start- oder der genäherte
   Zielpunkt (`offset_for` rechnet an der Zielebene und würde bei jeder Perspektive driften); **`Alt+A`
   nimmt die nächste weg**; und **`B` wechselt, *welcher* Punkt landet** (Mitte oder der Vertex nächster
   zum Zeiger, festgelegt beim Druck). Die Quellen gehören zum Zug: `Esc` und `Enter` nehmen sie mit. Der
   Bericht hat `snap_sources` und `snap_source_edit`. Siebenunddreißig der 56 Zeilen sind damit gepusht,
   19 gezählt; zwei neue Operatoren (zweiunddreißig). 2732 Checks in `test_application`, 1604 in
   `test_headless`, 49.087 insgesamt.
   *Vorhanden (neu):* **der OBJ-Schreiber** — `scene.export` schreibt die Szene als Wavefront OBJ, die
   andere Hälfte des Lesers, den es seit dem OBJ-Import gibt. Der Test ist ein **Round-Trip**:
   exportieren, Szene leeren, zurücklesen, rendern — derselbe `viewport_hash` (und derselbe
   `Surface::hash` im Szene-Test). Drei Entscheidungen: **neun signifikante Stellen** (`%.9g`; `%f`
   bewegt jedes Vertex und lässt Bounding-Box-Tests davon nichts merken), **Normalen werden
   geschrieben** (eine Fläche mit `vn` speichert der Leser pro Ecke — 561 Vertices werden 2880, dafür
   bleibt die Kugel glatt statt facettiert), und **`o` pro Objekt bei einer globalen Vertexliste**
   (der Leser baute damals ein Objekt pro Datei, also überlebte die Geometrie und nicht die
   Gruppierung). Farbe bleibt Sache des Aufrufers, weil OBJ sie über eine zweite Datei trägt.
   *Vorhanden (neu):* **der Leser versteht `o`** — „zwei Objekte bleiben zwei": eine Datei mit zwei
   `o`-Blöcken kommt als zwei Objekte zurück, mit den Namen aus der Datei, und derselbe
   `viewport_hash` vor und nach dem Trip. Drei Entscheidungen: **`o` trennt, `g` nicht** (eine Gruppe
   kann mehrere Objekte halten — sie als Grenze zu lesen würde verschmelzen, was die Datei trennt);
   **jedes Objekt bekommt seine eigene, kompakte Vertexliste** (ein in der Datei geteilter Vertex ist
   im Dokument zwei, sonst zieht ein Move das andere Objekt mit — ein Fehler, der erst bei der zweiten
   Bewegung auffällt); und **ein Dokument kommt ganz oder gar nicht** (die Limits werden gegen die
   Summe geprüft, bevor das erste Objekt dazukommt — eine halb importierte Datei ist ein Dokument, über
   das der Nutzer raten müsste, und `parts`/`part_names` im Bericht sagen nur, was ganz da ist). Ein
   Parser für beide Formen, weil zwei Parser irgendwann verschieden urteilen. 281 Checks in
   `test_scene`, 1029 in `test_headless`.
   *Vorhanden (neu):* **die Normalen drehen mit** — `N` während einer Drehung, die Zeile `ROTATE_NORMALS`
   der `Transform Modal Map`: `sculper.rotate_normals` schaltet, ob eine Drehung neben den Vertices auch
   die Normalen schreibt. Fünf Entscheidungen: **nur während einer Drehung** (ein Move verschiebt keine
   Richtung, eine Skalierung ist keine Drehung — außerhalb antwortet der Operator `refused` mit seinem
   Namen); **eine Normale ist eine Richtung** (gedreht um die Achse durch den Ursprung, nicht um den
   Drehpunkt, und ohne Falloff: ein Gewicht beugt die Fläche, ein halber Winkel wäre eine Lüge über die
   Blickrichtung); **jedes Ereignis rechnet aus den Originalen**, nicht auf das zuletzt Geschriebene, also
   ist `N` an/aus bit-genau umkehrbar und ein `N` mitten im Zug setzt die Normalen zurück, während die
   Vertices stehen bleiben; **die Historie trägt beide Hälften** (`History::MeshState` aus Vertices und
   Normalen, `Esc`/`Ctrl+Z`/`Ctrl+Shift+Z` stellen beide wieder her, ein Mesh ohne Normalen bleibt ohne);
   und **der `F9`-Kasten kennt den Schalter** (er justiert mit dem `rotate_normals`, mit dem der Schritt
   bestätigt wurde). Der Bericht hat ein Feld `rotate_normals`; ein neuer Operator (dreiunddreißig), und
   weil `ROTATE_NORMALS` in der Referenz auf einem freien Akkord liegt (`N`, ohne Modifikator), sind es
   jetzt achtunddreißig gepushte und 18 gezählte Zeilen der 56. 2796 Checks in `test_application`, 1637 in
   `test_headless`, 49.184 insgesamt.
   *Vorhanden (neu):* **`Alt` lässt die Navigation durch** — `PASSTHROUGH_NAVIGATE`, die `Alt`-Zeile der
   `Transform Modal Map`: `sculper.passthrough_navigate` gibt während eines Zugs Mitteltaste und Rad an die
   Navigation zurück, damit man die Rückseite sehen kann, ohne den Zug abzubrechen. Fünf Entscheidungen:
   **die Taste ist der Zustand** (`ANY`: ein beim Druck, aus beim Loslassen, und wie `Shift` stirbt er mit
   dem Zug); **`Alt` nimmt der Mitteltaste den Zug weg** (Mitteltaste orbitet, `Shift+Mitteltaste` panned,
   `Strg+Mitteltaste` zoomt — die Zeilen einer Hand ohne Modifikator; die `Alt`-Zeilen der 3D-Ansicht,
   `view3d.view_axis` und `view3d.view_center_pick`, sind bewusst *nicht* die Antwort, weil ein Sprung auf
   eine Achse keine Navigation ist); **links und rechts passieren nie** (sie gehören Werkzeug und Verb —
   ein Transform, der zur Auswahl wird, wäre kein Passthrough); **ohne `Alt` bleibt alles** (`MMB` ist
   während eines Zugs `AUTOCONSTRAIN`, beide Antworten auf derselben Taste geprüft); und **das Bild wird
   neu verankert** (endet die Navigation, backt dieselbe `bake_picture` wie `G`/`R`/`S` — samt Normalen aus
   Schritt 69 —, weil die Kamera sich bewegt hat und derselbe Bildschirm-Offset jetzt ein anderer
   Welt-Offset wäre; ohne den Bake spränge das Modell beim nächsten Zucken der Hand). Nebenbei zwei
   Kleinigkeiten, die der Umbau erzwingt: eine `ANY`-Zeile **nimmt den ganzen Akkord** (sonst hätte der Bau
   die beiden `NODE_ATTACH_*`-Zeilen daneben gepusht, die auf demselben `Alt` liegen), und ein
   Navigation-Zug **besitzt den Zeiger** (er wird vor den Zahlen des Zugs gefragt). Der Bericht hat ein
   Feld `passthrough`, die Headless-Sprache den Tastennamen `leftalt`; ein neuer Operator
   (vierunddreißig), neununddreißig gepushte und 17 gezählte Zeilen der 56. 2825 Checks in
   `test_application`, 1683 in `test_headless`, 49.259 insgesamt.

   *Nicht gebaut, und warum:* die acht `AUTOIK_CHAIN_LEN_*`-Zeilen sind der Kettenlängen-Griff für
   Auto-IK auf **Knochen**. Dieses Dokument hält an keiner Stelle Arme oder Bones; einen Kettenlängen-Regler
   ohne Kette zu bauen wäre ein Schalter über ein Feature, das es nicht gibt — die Zeilen bleiben gezählt,
   bis es ein Rig gibt. Dasselbe für die beiden `NODE_ATTACH_*`-Zeilen (kein Node-Editor) und für
   `STRIP_CLAMP_TOGGLE` (keine Strips) — `VERT_EDGE_SLIDE` stand hier, bis der dreiundsiebzigste Schritt
   ihm eine Antwort gab.
   *Vorhanden (neu):* **der Zylinder** — das vierte Primitiv und das erste mit einem Regler: `scene.add`
   kennt `segments` (3..256, Standard 32), `size` ist der Radius und die Höhe das Doppelte — Blenders eigene
   Standardproportionen (Radius 1, Tiefe 2). Vier Entscheidungen: **zwei Oberflächen, zwei Normalen** (die
   Seite trägt radiale, glatte Normalen, die Deckel eine einzige Richtung ±Z, also existiert der Rand
   zweimal — dieselbe Trennung, die der Würfel an seinen Ecken macht, nur andersherum entschieden);
   **4n + 2 Vertices, 4n Dreiecke** (zwei Ringe für die Seite, zwei für die Deckelränder, zwei Mittelpunkte;
   2n Seiten-Quads und je ein n-Eck-**Fächer** pro Deckel, weil ein Mesh hier Dreiecke kennt und ein n-Gon
   keine Fläche ist); **der Regler wird geprüft, nicht geschluckt** (zwei Seiten ist eine Karte, dreihundert
   kauft unsichtbare Dreiecke — beides wird mit der Zahl abgelehnt, und `segments` an einem Würfel ist ein
   Satz statt eines stillen Zusatzes); und **die Form wird ohne Pixel geprüft** (jede Normale zeigt nach
   außen, jedes Dreieck windet mit ihr, kein Vertex liegt zwischen Achse und Rand, kein Dreieck hat
   Fläche null — bei 32 und bei 3 Seiten). 312 Checks in `test_scene`, 1713 in `test_headless`, 49.320
   insgesamt.

   *Vorhanden (neu):* **das Mesh kennt seine Kanten** — `geometry::analyze_topology` misst die *Form*
   statt des Speichers: Vertices auf demselben Punkt sind ein Vertex, und was übrig bleibt, sind Ecken,
   Kanten und Flächen. `scene.info` meldet pro Objekt `edges` und `euler`. Vier Entscheidungen: **gemessen
   wird die Form** (der Würfel hat 24 gespeicherte Vertices und 8 Ecken — die Duplikate sind eine
   Schattierungs-Entscheidung, keine Topologie; über die gespeicherten Indizes hätte er 36 unverbundene
   Kanten); **die Toleranz ist ein Abstand, kein Raster** (ein Ring, der auf `cos(2*pi)` schließt, liegt
   ulps neben `cos(0)`, also wird mit Toleranz verschmolzen — und die Suche sieht die 27 Nachbarzellen an,
   statt zu runden, sonst hinge die Antwort davon ab, wo das Modell steht); **Kanten liegen auf den
   Dreiecken** (die Diagonale eines Vierecks ist eine Kante; Vierecke zu behaupten wäre erfundene Daten);
   und **Euler ist die Frage, die man stellen wollte** (`V - E + F` = 2 geschlossen, 1 für eine Scheibe,
   1 für jeden Riss: ein Würfel ohne ein Dreieck liest 1 — die billigste Antwort auf „ist mein Modell
   wasserdicht?"). Geprüft an allen vier Primitives und an handgebauten Meshes (zwei Dreiecke mit
   geteilter Kante verschmelzen, ein Zentimeter Abstand nicht, ein Millionstel schon, zwei Punkte auf
   verschiedenen Zellgrenzen auch). 126 Checks in `test_obj`, 322 in `test_scene`, 1729 in
   `test_headless`, 49.363 insgesamt.

   *Vorhanden (neu):* **ein zweites `G` schiebt eine Ecke** — `VERT_EDGE_SLIDE`, die zweite der beiden
   `G`-Zeilen der Referenz, ist keine gezählte Zeile mehr, sondern eine Antwort: die Ecke, die die Hand
   nennt, läuft entlang einer ihrer Kanten, statt dass die ganze Auswahl frei wandert. Vier
   Entscheidungen: **die Ecke nennt die Hand** (es gibt keinen Edit-Modus, also ist es die Ecke, auf die
   der Zeiger im *Bild* zeigt — zwei Ecken in verschiedener Tiefe können auf demselben Pixel stehen —,
   und verschoben wird die *verschmolzene* Ecke samt aller gespeicherten Kopien, weil eine einzelne die
   Naht aufrisse); **die Kante wählt der Weg** (die größte Projektion des Zugs, wobei eine Kante, auf die
   der Weg zeigt, eine Gegenkante auch bei gleichem Winkel schlägt — sonst stünde die Würfelecke still,
   während die Hand zieht); **eine Schiebung endet am Nachbarn** (der Faktor ist geklemmt auf 0…1;
   darüber wäre es ein `G` mit Achse); und **der Kasten hat hier nichts zu drehen** (`F9` schreibt einen
   Offset über ganze Objekte zurück, und der Offset einer Schiebung ist null — er würde sie also
   stillschweigend rückgängig machen; „nichts einzustellen" ist die ehrliche Antwort, die Stufe selbst
   bleibt als `Move` im Undo). Ein drittes `G` gibt den Zug wieder frei, `Shift` macht den Schritt
   feiner, und die Normalen bleiben stehen: eine Fläche neu zu orientieren ist ein eigener Befehl.
   Die Topologie des vorigen Schritts ist dabei nicht schmückendes Beiwerk, sondern die Voraussetzung:
   ohne verschmolzene Ecken und ihre Kanten gäbe es nichts, woran eine Ecke entlanglaufen könnte. 2911
   Checks in `test_application`, 1792 in `test_headless`, 49.553 insgesamt.
   *Vorhanden (neu):* **ein `Shift+N` rechnet die Normalen nach** — die Folge der Schiebung: sie schreibt
   einen Punkt, und die Flächen daneben zeigen weiter in die alte Richtung, weil die Normalen Daten des
   Meshes sind (deshalb hat die Drehung ihre `ROTATE_NORMALS`-Zeile). Die Referenz antwortet mit
   `mesh.normals_make_consistent` in der Keymap `Mesh` — eine Schicht, die dieses Programm nicht hat, weil
   es keinen Edit-Modus hat —, also liegt die Zeile mit *derselben Taste und demselben Verb* in der
   Shell-Keymap, hinter `sculper.recalculate_normals`; der Name ist schmaler als das Vorbild, weil der
   Operator die Richtungen aus der Windung ableitet und keine Flächen umdreht. Vier Entscheidungen: **die
   Normale gehört dem gespeicherten Vertex, nicht der verschmolzenen Ecke** (die Topologie fasst die drei
   Kopien einer Würfelecke zusammen, und das ist für die *Form* richtig — über die Naht zu mitteln würde
   aber die Schattierungsentscheidung zurücknehmen, für die die Kopien existieren: aus jedem Würfel würde
   eine Kugel); **gewichtet wird nach Fläche, nicht nach Winkel** (die Summe der unnormalisierten
   Flächennormalen ist der Flächengradient — ein Splitter mit einem Prozent Fläche zählt ein Prozent, nicht
   die Hälfte); **entartete Dreiecke wählen nicht mit** (ein Nullvektor normalisiert wäre ein NaN, das
   jeden Nachbarn vergiftet); und **wo nichts zu messen ist, bleibt das Alte** (`kept` zählt die Löcher;
   ein Mesh, das gar keine Normalen speichert, nimmt auch keine, weil die Tür, die die Liste schreibt, nicht
   wächst — ein Befehl, der dort eine Messung meldete, behauptete einen Schreibvorgang, den es nicht gibt —
   dabei findet der Zähler zwei Leichen in `build_sphere`: die Polreihen werden als volle Reihe geschrieben,
   und je ein Vertex davon benennt kein Dreieck; repariert wird das nicht, denn die Indizes zu ändern wäre
   ein anderer Schritt). Geschrieben wird nur, was sich unterscheidet: auf einem Würfel, dessen Normalen
   schon stimmen, ist `changed` null und es entsteht **kein** Undo-Schritt, ein zweiter Druck ist folgenlos,
   und `Ctrl+Z` nimmt zuerst die Schattierung und dann die Schiebung zurück; `F9` antwortet danach, öffnet
   aber nichts mehr — es justiert die Operation *oben* auf dem Stapel, und ein Kasten über dem Zug darunter
   würde Geometrie unter einer Stufe umschreiben, die er nie gesehen hat (ein Druck ohne etwas zu schreiben
   lässt den Stapel stehen und den Kasten beim Zug). Für Skripte gibt es
   `scene.normals` (Bericht: `objects`, `triangles`, `vertices`, `changed`, `kept`); die Taste verweigert
   sich mit ihrem Namen ohne Auswahl und während eines Zugs (ein zweiter Schreiber über eine Form, die sich
   gerade bewegt). Keine neue Zeile der Transform Modal Map — die Taste liegt in der Shell-Keymap wie `Esc`
   —, aber ein neuer Operator (fünfunddreißig). 2995 Checks in `test_application`, 1861 in
   `test_headless`, 168 in `test_obj`, 49.734 insgesamt.

   *Vorhanden (neu):* **`H` versteckt, `Alt+H` holt zurück** — die drei Zeilen der `Object Mode`-Keymap,
   die dieses Programm bisher nur gezählt hat (`object.hide_view_set` mit `unselected` false und true,
   `object.hide_view_clear`). Der interessante Teil ist nicht die Taste, sondern der Ort der Flagge; fünf
   Entscheidungen: **die Sichtbarkeit gehört dem Dokument, nicht dem Betrachter** (sie sitzt am Objekt in
   der Szene, geht durch Export und Import und steht in `scene.info` — ein Viewer-Flag „dieses Objekt
   nicht zeichnen" wäre billiger und würde die Datei belügen, die man weitergibt); **versteckt ist nicht
   gelöscht** (alle Zahlen bleiben, nur der Blick ändert sich: `render` überspringt das Objekt, `pick_ray`
   trifft es nicht, das Band greift es nicht, `bounds()` und damit `Home` rahmen es nicht — alle vier
   fragen dieselbe Flagge, damit ein Klick nicht findet, was das Bild nicht zeigt); **was man nicht sieht,
   ist nicht ausgewählt** (das Versteckte fällt aus der Auswahl, `A` und `Ctrl+I` sehen nur Sichtbares,
   und `select(index)` verweigert mit dem Weg zurück — sonst bewegte ein `G` etwas, das niemand im Bild
   hat); **eine Taste, zwei Fragen** (`unselected` steht in der Referenz selbst, also antwortet ein
   Operator auf `H` und `Shift+H`; nichts zu tun ist ein `refused` mit Namen und keine stille Stufe, und
   während eines Zugs verweigern sich beide, weil der Zug die Vertices besitzt); und **nur echte
   Änderungen sind eine Stufe** (die Historie legt die Flagge in denselben Schnappschuss wie die
   Vertices, `Ctrl+Z` stellt beides zusammen wieder her — nie eine bewegte Form mit einer Sichtbarkeit von
   vorher). Der Bericht trägt die Zahl an drei Stellen: `scene.info` pro Objekt `hidden` und einmal für
   die Szene, `input.drain` ein Feld `hidden`, und `edit.undo`/`edit.redo` dasselbe, damit ein Skript über
   ein Verstecken zurückgehen kann, ohne ein zweites Mal zu fragen. Keine neue Zeile der Transform Modal
   Map — die Tasten liegen in `Object Mode` und in der Shell-Keymap wie `Esc` und `Shift+N` —, aber zwei
   neue Operatoren (sechsunddreißig und siebenunddreißig). 3067 Checks in `test_application`, 1914 in
   `test_headless`, 392 in `test_scene`, 49.900 insgesamt.

   *Vorhanden (neu):* **`X` und `Del` löschen** — die vier Zeilen der `Object Mode`-Keymap, die
   `object.delete` heißen (`X`/`Del` mit `use_global` false und `Shift` für true), und die erste
   Operation, die das Dokument *kürzer* macht. Genau darin liegt die Arbeit: bis hierher hielt ein
   Undo-Schritt Vertexlisten, und eine Liste mit einem Objekt zu wenig kann kein Objekt zurückbringen.
   Fünf Entscheidungen: **ein Schritt ist die Objektliste selbst** (je Objekt eine Kopie von Allem, was
   ein Objekt ausmacht — der erste Versuch hielt nur Vertices und Normalen und baute daraus ein Objekt
   ohne Indizes, und `scene.info` meldete nach dem Undo `triangles: 0` bei `vertices: 24`: der Bericht
   war die Rechnung, die den Fehler aufdeckte; eine Kopie kann kein Feld vergessen, das ein späterer
   Schritt hinzufügt); **ein Schritt, der die Form ändert, sagt das** (`Step::whole` — die Regel „ein
   Schritt gilt nur für ein Dokument derselben Form" bleibt für jede Bewegung stehen, und ein Lösch-Schritt
   ist die Form selbst; das ist nur sicher, weil jede Tür, die die Form ändert, die Historie vorher
   vergisst); **ein Druck, ein Schritt** (drei Objekte sind eine Stufe, nicht drei; die Überlebenden
   bleiben ausgewählt und werden in Klick-Reihenfolge neu numeriert, und ein Schritt, der die *Zahl*
   ändert, lässt die Auswahl fallen, statt den Nachbarn zu raten); **`use_global` ist dieselbe Löschung
   und `confirm` gibt es nicht** (jedes Objekt besitzt sein Mesh, also gibt es keinen zweiten Nutzer der
   Daten — und weil es keinen Dialog gibt, wird `confirm:true` mit Namen abgelehnt, statt still ohne
   Nachfrage zu löschen: das ist das Eine, was eine Bestätigung nicht tun darf); und **Verstecktes ist
   geschützt** (`A` wählt nur Sichtbares, also nimmt ein `X` nie ein Objekt mit, das im Bild nicht zu
   sehen war — und ein verstecktes Objekt kommt mit `Ctrl+Z` versteckt zurück, weil der Schritt das
   Dokument ist und nicht seine Sichtbarkeit). Der Bericht trägt die Zahl in `input.drain` und in
   `edit.undo`/`edit.redo` (`objects`), `scene.info` in `count`, die Stufe heißt `Delete`, und die
   Headless-Sprache kennt den Tastennamen `delete`. Ein neuer Operator (achtunddreißig). 3149 Checks in
   `test_application`, 1.972 in `test_headless`, 415 in `test_scene`, 50.063 insgesamt.

   *Vorhanden (neu):* **`Shift+D` kopiert und schiebt** — `object.duplicate_move`, die Gegenfrage zu `X`:
   die erste Operation, die das Dokument *vergrößert*, und die erste, die zwei Dinge in einem Zug tut
   (kopieren, dann die Kopie verschieben). Fünf Entscheidungen: **ein Schritt, und zwar der ältere**
   (`Ctrl+Z` muss die Kopie *und* ihre Stelle wegnehmen; eine Stufe über den Zug allein ließe einen
   zweiten Würfel auf dem ersten stehen, also ist die Stufe das Dokument vor den Kopien — der
   `whole`-Schritt aus dem vorigen Kapitel — und der Schnappschuss des Zuges ist der Zustand *mit* den
   Kopien, den `Esc` zurückholt); **`Esc` lässt die Kopien stehen** (die Taste hat Objekte gemacht, ein
   abgebrochener Zug macht sie nicht ungeschehen — sie bleiben trotzdem eine Stufe, sonst gäbe es Objekte
   ohne Rückweg); **die Kopie ist die Auswahl** (das nächste `G` bewegt, was die Taste gerade gemacht hat);
   **jede Kopie bekommt einen eigenen Namen** (`cube 2` → `cube 2.001`, eine Zahlenfolge nach dem letzten
   Punkt ist ein Zähler, die Kopie einer Kopie heißt `.002` und nicht `.001.001`, und die niedrigste freie
   Zahl gewinnt, damit eine gelöschte Nummer wieder vergeben wird); und **`F9` hat nichts zu justieren**
   (der Kasten schreibt Vertices zurück, die eine Stufe kennt — diese Objekte gab es nicht, als sie
   entstand). Kopiert wird tief und nicht geteilt, deshalb bleibt `Alt+D`
   (`object.duplicate_move_linked`) **gezählt** und wird mit seinem Namen abgelehnt: „verlinkt" ist ein
   Versprechen über geteilte Daten, und eines, das dieser Bau mit einem eigenen Mesh pro Objekt nicht
   halten kann — anders als `use_global` an `X`, wo es wirklich keinen Unterschied gibt. Die Szene hat
   dafür eine Tür (`Scene::duplicate_objects`: Budget geprüft, alles oder nichts, Namen vergeben) und ein
   neuer Operator ist es auch (neununddreißig). 3221 Checks in `test_application`, 2035 in
   `test_headless`, 449 in `test_scene`, 50.232 insgesamt.

   *Vorhanden (neu):* **`Ctrl+J` verschmilzt die Auswahl** — `object.join`, die zweite Operation, die das
   Dokument *kürzer* macht, und die einzige, die behält, woraus die Objekte gemacht waren. Sechs
   Entscheidungen: **das aktive Objekt überlebt** (das zuletzt angeklickte — weshalb die Auswahl ihre
   Klick-Reihenfolge behält: ohne sie gibt es keine Antwort auf „welcher der beiden Würfel behält den
   Namen"); **eine Stufe, und zwar die ältere** (ein Undo, das nur die Vertices des Siegers zurückschreibt,
   ließe die verschluckten Objekte gelöscht); **nichts wird verschweißt** (die Referenz verschmilzt beim
   Join auch keine Vertices, und zwei Würfel, die sich berühren, teilen danach keine Fläche — das wäre ein
   anderer Operator mit einem anderen Namen); **die Reihenfolge ist die des Dokuments** (die Teile werden
   in Szenen-Reihenfolge angehängt, damit dieselbe Menge zweimal verschmolzen dieselben Bytes ergibt);
   **ein Join kann kein Budget sprengen** (er *erhält* Dreiecke und Vertices — das Dokument zählt danach
   dieselben Ecken, nur in weniger Objekten, und die einzigen Grenzen, die er berührt, senkt er); und
   **alles oder nichts mit Namen** (ein einsames Objekt, ein Index, den es nicht gibt, ein Objekt zweimal
   in einer Liste, oder Teilnehmer, deren Normalen nicht zusammenpassen: pro Vertex schattiert und pro
   Dreieck schattiert lassen sich nicht zu einem Mesh machen, ohne die fehlende Hälfte zu erfinden). Der
   riskanteste Teil ist eine Zeile: die Indizes der Teile werden um die Zahl der schon vorhandenen Ecken
   *verschoben*, nicht kopiert — kopiert zeichnete der zweite Würfel die Ecken des ersten noch einmal, und
   das Bild sähe plausibel aus; die Szene prüft es an den Bounds, der Test an jeder einzelnen Ecke. Der
   Sieger verliert seinen Index, wenn Objekte unter ihm das Dokument verlassen (die Liste rückt nach), und
   `join_selection` zählt das, statt es anzunehmen. Nebenbei fällt eine Namenslücke auf: zwei einzeln
   hinzugefügte Würfel heißen beide `cube 2` — numeriert wird nur die Kopie —, also kann ein Join einen
   Namen zurücklassen, der nie eindeutig war. Ein neuer Operator (vierzig). 3295 Checks in
   `test_application`, 2.080 in `test_headless`, 589 in `test_scene`, 50.491 insgesamt.

   *Vorhanden (neu):* **`Alt+G` holt ein Objekt an den Ursprung** — `object.location_clear`, der Weg zurück
   von einem `G`, das zu weit ging, und die erste Operation, die Geometrie *ohne Zeiger* bewegt. Die Arbeit
   ist die Definition: in Blender setzt die Taste `object.location` auf null, hier hat ein Objekt keinen
   Transform (die Eckpunkte tragen die Form), also ist **der Ort eines Objekts der Mittelpunkt seines
   Kastens** — der Punkt, den `Home` rahmt und den der Bericht als Ort zeigt —, und ihn zu löschen heißt,
   die Eckpunkte so zu verschieben, dass dieser Punkt im Weltursprung steht. Fünf Entscheidungen: **eine
   Stufe für die ganze Auswahl** (`Clear Location`, und `F9` gehört dem Zug darunter); **ein Objekt, das
   schon dort steht, wird byteweise nicht angefasst**; **nichts zu tun ist eine Antwort, keine Stufe**
   (dieselbe Regel wie bei „Normale neu berechnen, es war schon richtig" — eine Stufe, die nichts geändert
   hat, läge im Stapel und nähme eine Änderung zurück, die niemand gemacht hat); **`clear_delta` ist die
   andere Hälfte der Referenz und hier die Antwort „war schon leer"** (dieses Build hat keinen
   Delta-Transform, der Delta ist immer die Identität — Erfolg, keine Stufe, keine Bewegung; ein
   *zitierter* `true` ist dagegen eine Ablehnung, weil der Generator Booleans nackt schreibt); und **`Alt+R`
   und `Alt+S` sind keine Operatoren**: dieses Build speichert keine Drehung und keine Größe, eine Zeile,
   die behauptet, sie zu löschen, wäre ein Versprechen über Zustand, den es nicht gibt — sie bleiben
   gezählt und werden mit ihrem Namen abgelehnt, wie `Alt+D`, aber aus dem entgegengesetzten Grund: dort
   gibt es die zweite Bedeutung nicht, hier gibt es den Zustand nicht, den die Taste meint. Ein neuer
   Operator (einundvierzig). 3362 Checks in `test_application`, 2125 in `test_headless`, 589 in
   `test_scene`, 50.603 insgesamt.

   *Vorhanden (neu):* **`Ctrl+1…5` unterteilt die Auswahl** — `object.subdivision_set`, die erste
   Operation, die Geometrie *erzeugt* statt sie zu verschieben, und der erste Operator, der eine
   **Ganzzahl** aus einer Keymap-Zeile liest (`read_int_arg`; `1.0`, `"1"` und `one` sind Ablehnungen und
   kein Standardwert). Das Schema ist **Catmull-Clark**, weil es das der Referenz *und* das richtige ist:
   es ist für beliebige Vielecke definiert, unterteilt also Dreiecke wie Vierecke, und eine zweite Runde
   arbeitet auf den Vierecken der ersten. Drei Geständnisse gehören dazu. **Der Käfig wird vorher
   verschweißt** — ein Würfel kommt mit 24 Ecken an (eine pro Flächenecke, für die flache Normale), und
   eine Unterteilung, die diese Indizes ernst nähme, zöge sechs unverbundene Blätter zu sechs runden
   Scheiben auseinander; verschweißt wird nach *exakter* Gleichheit, weil zwei Ecken, die nur ungefähr
   übereinstimmen, eine gebaute Naht sind. **Es gibt keinen Modifier-Stack** — das Level wandert in die
   Eckpunkte und ist danach nicht ablesbar, also ist `Ctrl+1` zweimal eine zweite *Runde* statt eines
   Levels von eins, `relative` wird abgelehnt (es gibt kein vorhandenes Level, relativ zu dem es wäre) und
   `Ctrl+0` ebenfalls (es gibt keine Einstellung, die man auf null setzen könnte — `Ctrl+Z` ist der Weg
   zurück), während `ensure_modifier` genau dadurch beantwortet ist, dass das Level danach wirkt. **Die
   Stufe ist `whole`** (die Vertex-Zahl ändert sich) und das Budget wird gegen die Summe geprüft: eine
   halbe Unterteilung wären zwei verschiedene Formen in einem Dokument. Die Zahlen sind nachprüfbar und im
   Test festgenagelt: ein Würfel (8 verschweißte Ecken, 18 Kanten, 12 Dreiecke) hat bei Level 1 38
   Eckpunkte und 72 Dreiecke, bei Level 2 146 und 288, und ein *Viereck*-Käfig ergibt nach einer Runde
   exakt das Volumen **5/12** — die geschlossene Form aus der Literatur statt „sieht rund aus"; die
   Kastenmaße bleiben bei Level 1 unverändert, weil ein Flächenpunkt auf seiner Fläche liegt. Der Kanal
   kennt dafür jetzt die Zahlennamen `zero`…`nine`. Ein neuer Operator (zweiundvierzig). 3416 Checks in
   `test_application`, 2162 in `test_headless`, 619 in `test_scene`, 418 in `test_mesh`, 50.764 insgesamt.

   Dazu `sculper/shell/input/ime.{h,cc}` für die Eingabemethoden. Die Regel, die zählt: **eine
   offene Komposition schluckt die Tastatur.** Enter schließt ab, Escape verwirft, alles andere
   gehört dem IME — sonst feuert das Tippen von „ni" in einer japanischen Komposition die Tasten N
   und I, und in einem Modellierprogramm löscht das Objekte. Dazu die **Todes-Tasten** (X11 liefert
   `dead_circumflex` und dann `e`; das `ê` zu bilden ist dort unsere Aufgabe, Windows liefert es
   fertig), mit einer aus den Unicode-Daten **erzeugten** Tabelle von 291 Paaren — handgetippt hätte
   ein falscher Eintrag still einen anderen Buchstaben erzeugt, was wie ein Schriftproblem aussieht
   und deshalb nie gemeldet wird. Wo Unicode kein vorkomponiertes Zeichen hat, kommen beide
   Tastenanschläge heraus (Basis, dann kombinierendes Zeichen), nie eine Erfindung; „^ dann
   Leertaste" ergibt das Akzentzeichen allein. Und das **Kandidatenfenster** bleibt auf dem Monitor:
   unter dem Cursor, wenn Platz ist, sonst darüber, an der Kante zur Seite geschoben — ein
   Kandidatenfenster unterhalb eines 1440-px-Monitors ist unsichtbar, und ein unsichtbares IME
   schaltet der Nutzer ab. 523 Checks.
   Dazu `sculper/shell/input/tablet.{h,cc}` und `ndof.{h,cc}` für Stifte und 3D-Mäuse. Druck wird je
   Gerät normalisiert (Windows 0…1024, XI2 0…65535) und ist bei aufgelegtem Stift **nie Gewicht
   null** — sonst ist der erste Millimeter jedes Strichs ein Pinsel mit Radius null und der Strich
   beginnt sichtbar zu spät. Windows' Azimut/Altitude (Zehntelgrad) werden zu den zwei Neigungen, die
   XI2 direkt schickt; wer sie verwechselt, macht aus einem nach vorn gelehnten Stift einen seitlich
   gelehnten — sichtbar nur, wenn der Pinsel neigungsgesteuert ist, also genau dann, wenn es der
   Künstler merkt. Der **Handballen wird verworfen, solange der Stift liegt**, und gezählt, weil
   eine Verwerfung, die niemand sehen kann, von einem kaputten Tablet nicht zu unterscheiden ist; der
   erste Testlauf fand hier einen echten Fehler (das *Loslassen* des Fingers wurde mitverworfen, das
   Tablet war nach einer Berührung tot). Die 3D-Maus hat die umgekehrte Falle: ihre Dead Zone
   **rechnet um statt abzuschneiden** (feine Bewegung springt nicht), und unterhalb von `idle` ist
   eine Achse exakt null — eine ruhende SpaceMouse meldet kleine Werte, und ein Viewport, der bei
   jeder Änderung neu zeichnet, kommt nie zur Ruhe. 157 Checks.
   Dazu die Standard-Keymaps selbst: `tools/compat/gen_default_keymaps.py` übersetzt
   `sdna/keymap-5.2.json` in `sculper/shell/input/default_keymaps.inc` (3.095 Zeilen, `--check` ist
   Teil der Python-Suite), `default_keymaps.{h,cc}` baut daraus **echte `Keymap`-Objekte** mit
   fester Speicherhaltung, und `keymap_dump.{h,cc}` schreibt sie als JSON zurück. Der Diff läuft
   damit über den Pfad, den die Shell wirklich benutzt — nicht über die Tabelle, aus der sie gebaut
   wurde: `test_default_keymaps --dump` plus `keymap_dump.py --cpp` melden „keymaps identical:
   280 keymaps, 3095 bindings". Drei Dinge fielen dabei auf und sind jetzt festgehalten:
   **Hyper** ist ein echter Modifier (7 Bindings) und war nicht darstellbar — er ist ein fünftes
   Bit; Blenders `any=True` (309 Bindings) heißt „ignoriere alle Modifikatoren", was unser
   `any_mods` („mindestens eines davon") *nicht* ausdrückt — dafür gibt es `any_modifiers`; und
   **109 Zeilen** der Referenz teilen sich Taste, Modifikatoren und Auslöser innerhalb einer Keymap
   (3D View bindet HOME dreimal), weil Blender sie zur Laufzeit über `poll()` trennt — für unseren
   „erster Treffer gewinnt"-Matcher ist das die offene Stelle, und sie ist als Zahl fixiert, damit
   sie nicht unbemerkt wächst. Die Zahlen sind keine Schätzung: 183 Keymaps passen auf den
   `VIEW_3D`/`WINDOW`-Kontext, deshalb ist die Registry (280) von dem Stapel (16) getrennt, den
   `default_stack_for()` für einen Editor baut — globales `Window` zuerst.
   *Nicht vorhanden:* nichts aus diesem Block — die 17 Wochen Eingabe sind belegt bis auf das
   Neu-Layout der Editoren, das bei der Skalierung fehlt.

   Für die DPI-Skalierung (100–250 %, Exit-Kriterium „ohne Bruch") steht `sculper/shell/scaling.{h,cc}`:
   die sieben Stufen mit Quantisierung, Rundung **halbe von der Null weg** (ein gespiegeltes Panel
   behält seine Größe), Umrechnung über **Kanten statt Größen** — dadurch teilen benachbarte
   Rechtecke dieselbe gerundete Kante, statt eine 1-px-Naht oder eine doppelt gezeichnete
   Grenze zu erzeugen —, `px_min1` für Haarlinien, die sichtbar bleiben müssen, Zeilenhöhe in
   *einer* Rundung statt drei (26 px vs. 25 px bei 125 %), und `split()` mit
   Restverteilung, damit Spalten exakt aufgehen. Die Monitorwahl folgt Windows: größte
   Schnittfläche, Gleichstand an den zuerst eingetragenen Monitor (1.397 Checks über alle sieben
   Stufen). Dazu `sculper/shell/scaling_reflow.{h,cc}`: der Plan für den Monitorwechsel. Die
   **logische** Größe überlebt (800×600 logisch bleibt 800×600, bei 200 % also 1600×1200 Geräte-),
   die Hysterese verhindert, dass ein Fenster an der Grenze bei 51 zu 49 % das Layout mehrfach pro
   Sekunde neu baut, ein zu großes Fenster wird ans Zielgerät geklemmt (`clamped`), ein sonst
   unerreichbares zurückgeholt (`moved`), und `plan(plan(x))` liefert nachweislich „nichts zu tun" —
   sonst löst der eigene `SetWindowPos` den nächsten Reflow aus. Der Anteil wird dabei an der
   **sichtbaren** Fensterfläche gemessen, nicht am ganzen Rechteck: sonst ändert ein geklemmtes
   Fenster seinen Anteil und löst einen zweiten Reflow aus (genau das hat der Test gefunden).
   *Nicht vorhanden:* das Neu-Layout der Editoren beim Skalierungswechsel — 5 der 15 Wochen.

**Exit:** Idle-CPU ≈ 0 (kein Redraw ohne Ereignis); 120-Hz-Display flüssig; alle Editoren
migriert (Outliner, Properties, 3D-Viewport-Overlays, Node-Editoren, Timeline) mit
Golden-Image-Parität; UI-Skalierung 100–250 % ohne Bruch; Lint „keine Literalfarben" grün.

### M7 — Plugin-Host, Installer, Signierung (14 Wochen, 5 Personen)
Bereits vor M7 erledigt, weil es ohne Zertifikat entscheidbar ist: MSIX-Manifest mit
`runFullTrust`, die sieben Kacheln (generiert aus der Logo-Geometrie), die berechnete Package
Family Name samt Test gegen Microsofts Referenzwert, die Regel „Publisher == Zertifikats-Subject"
und das Signier-Runbook ([12 — Signierung](12-signierung.md)). Offen bleibt die Beschaffung des
Zertifikats; sie hängt an der Rechtsträger-Entscheidung, nicht an der Technik.

Vom Plugin-Host stehen die 23 von 30 PW, die ohne Windows-Bridge entscheidbar sind.

**Protokoll + Call-Tabelle (18 PW, `test_plugins`, 354 Checks):** 16-Byte-Frame (Magic „SCLP", sechs
Typen, harte Längengrenze), ein Manifest als feste 12-Byte-Nutzlast (Version, Plugin-Id,
Capability-Maske) mit **einzeln unterschiedenen** Ablehnungsgründen, Verhandlung, die nur nach unten
geht (1.0–1.3, sonst `version_skew` bzw. `major_mismatch`), Capability-Prüfung **vor** dem Senden und
Call-Ids aus Slot und Generation, damit die verspätete Antwort auf einen abgelaufenen Call nicht beim
nächsten Besitzer des Slots landet. Die Zeit kommt als `now_ms` vom Aufrufer, damit „Timeout bei
101 ms" ein Test ist und kein Flake; im Call-Pfad alloziert nichts, eine volle Tabelle verweigert, und
ein toter Transport lässt alle offenen Calls mit `kPluginGone` scheitern.

**Pipe + Kindprozess-Start, POSIX (5 PW, `test_pipe`, 67 Checks):** `fork`/`exec` mit zwei Rohren plus
einer dritten Pipe mit `FD_CLOEXEC`, die einen `exec`-Fehler **synchron** meldet; nicht-blockierendes
Lesen, `waitpid` als Lebenszeichen, `SIGPIPE` ignoriert (ein sterbendes Plugin nimmt den Editor nicht
mit), stdin-Schließen als höflicher Stopp mit Frist, dann `SIGTERM`, dann `SIGKILL`. Getestet gegen
einen echten Kindprozess (`plugin_echo`), nicht gegen einen Mock: Manifest über die Leitung, Call
hin und zurück, 200 Byte über ein 5-Byte-Budget reassembliert, `SIGKILL` mitten im Call.

**Windows-Bridge, Named Pipes + Handle-Vererbung (1 PW, `named_pipe.cc`, 68 Checks derselben Suite
auf dem Windows-Runner):** `CreateProcessW` mit zwei anonymen Rohren und einem **expliziten
Handle-Listeneintrag** (`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`) — drei Handles, nichts sonst; ein Kind,
das jedes vererbbare Handle des Editors sieht, ist genau das Loch, das die Roadmap „Handle-Vererbung"
nennt. Drei Unterschiede zu POSIX, jeder mit Folge: `CreateProcessW` meldet einen Startfehler
**synchron**, also braucht Windows die Status-Pipe nicht, die auf POSIX `FD_CLOEXEC` heißt; anonymes
Rohr kennt kein Overlapped-I/O, also fragt `receive` per `PeekNamedPipe`, wie viel schon da ist
(nicht-blockierend bleibt nicht-blockierend, nur anders); und der Stopp hat eine Sprosse weniger —
nach der Frist ist `TerminateProcess` das Ende, weil es für einen Prozess ohne Konsole kein `SIGTERM`
gibt. `SpawnResult::limits_applied` sagt ausdrücklich, dass auf Windows **keine** Grenze gesetzt ist,
statt sie stillschweigend zu glauben.

**Gemessen:** der Median einer Call-Rundreise über das echte Rohr liegt auf dieser Maschine bei
**~16–18 µs** (50 Calls nach einem Aufwärm-Call). Die Exit-Marke von 2 ms/Call wird damit um zwei
Größenordnungen unterboten — als *Messung auf einer Maschine* und nicht als Release-Behauptung: der
Test prüft konservativ `< 2 ms`, weil die Zahl von der Hardware abhängt.

**Watchdog + Neustart, POSIX (4 PW, `test_supervisor`, 438 Checks):** der Fall, den die Pipe allein
nicht sieht — ein Plugin, das lebt, seine Pipe offenhält und nie wieder antwortet. Stille wird
gemessen (`silence_ms` seit dem letzten vollständigen Frame; ein Ping ist eine Frage, keine Antwort),
ein beschäftigtes Plugin ist nicht stumm, Neustarts warten 100 → 200 → 400 ms, mehr als
`max_restarts` im Fenster ist **Quarantäne** (endgültig, bis ein Operator sie aufhebt), und wer
`stable_ms` überlebt, bekommt sein Budget zurück. Die Entscheidungen sind eine Zustandsmaschine ohne
I/O und ohne eigene Uhr; getestet wird sie gegen ein Skript (Hang bei 201 ms, nicht bei 200) und
danach gegen einen echten Kindprozess, der per `SIGSTOP` stillgestellt wird: Hang erkannt, Kind
beendet, neuer Prozess mit neuer PID, nächster Call kommt durch.

**Sandbox: rlimits und Job-Objekt (1,5 PW + 0,25 PW Windows, `test_sandbox`, 59 Checks auf Linux,
mehr auf dem Windows-Runner):** die Grenzen, die der Kernel durchsetzt —
Adressraum, CPU-Zeit, Dateigröße, Deskriptoren —, gesetzt im Kind zwischen `fork` und `exec`, soft
gleich hard, damit ein Plugin sie nicht wieder hochsetzen kann. Getestet gegen ein Programm, das
wirklich alloziert, wirklich schreibt, wirklich spinnt und wirklich Deskriptoren öffnet: 64 MiB unter
einem Budget von 256 MiB gelingen (ein Budget, das funktionierende Plugins bricht, ist ein Bugreport),
1 GiB Reservierung scheitert, 4 MiB Schreiben unter 1 MiB Budget endet bei exakt 1 MiB mit Code 43,
200 Deskriptoren unter Budget 32 scheitern, eine Endlosschleife wird nach 1 s CPU-Zeit beendet.
Ende zu Ende: ein feindliches Plugin stirbt beim Call, der Host lebt, der Call endet mit
`kPluginGone` statt mit einem Timeout.

**Dieselben Zahlen auf Windows: ein Job-Objekt (0,25 PW, `sandbox_win.cc`):** der Prozess wird
**suspendiert** erzeugt, in den Job gesteckt und erst dann fortgesetzt — ein Plugin, das eine
Mikrosekunde ohne Kasten liefe, wäre nie in einem Kasten gewesen. Die Abbildung ist nah und nicht
exakt, und das steht im Code: `JOB_OBJECT_LIMIT_PROCESS_MEMORY` zählt **committeten** Speicher, nicht
reservierten Adressraum; `JOB_OBJECT_LIMIT_PROCESS_TIME` ist Nutzerzeit in 100-ns-Einheiten und
beendet den Prozess wie `RLIMIT_CPU`; für Dateigröße und Deskriptoren gibt es **kein** Gegenstück —
`sandbox_can_express` sagt das, und `SpawnResult::limits_applied` trägt es zum Aufrufer, statt eine
Grenze zu glauben, die es nicht gibt. Dazu zwei Grenzen, die POSIX nicht ausdrücken kann:
`JOB_OBJECT_LIMIT_ACTIVE_PROCESS = 1` (ein Plugin ist **ein** Prozess; ein Helfer, den es startet,
wird vom Kernel abgelehnt — das übliche Loch „Elternprozess sandboxen, Kind vergessen") und
`KILL_ON_JOB_CLOSE` (stürzt der Host ab, stirbt das Plugin mit ihm). Getestet wird gegen dasselbe
Programm wie auf POSIX: 64 MiB im 128-MiB-Job gelingen, 256 MiB scheitern mit Code 42, eine
Endlosschleife wird nach 1 s Nutzerzeit beendet, ein Helferstart mit Code 46 abgelehnt (ohne Job
gelingt er — der Kontrollfall), und ein Datei-Limit im Wunsch wird als „nicht durchsetzbar" gemeldet,
nicht verschwiegen.

**Installer + Updater (11 PW belegt von 22):** der klassische Setup läuft ohne Store und ohne
Adminrechte (`%LOCALAPPDATA%\Programs\Sculper`, maschinenweit nur auf Wunsch), die AppId ist eine
Konstante in `packaging/installer/identity.json`, die Version kommt aus dem Build, die Dateiliste wird
generiert, die `.blend`-Zuordnung wird **angeboten** (OpenWithProgids) und nur auf Ankreuzen genommen,
und ein bestehendes MSIX wird vor dem Start einmal angesprochen statt still danebengelegt. Geprüft
wird das ohne Windows: `installer.py --check` prüft 20 Eigenschaften gegen die Identität und die
MSIX-Identität, und `test_installer.py` bricht jede davon einmal absichtlich. Dass das Skript
**compiliert**, sagt der neue CI-Job `installer` mit dem echten Inno-Setup-Compiler (mit
Stub-Binaries und ohne Zertifikat). Der Updater entscheidet in `tools/packaging/updater.py`: Kanäle
sind Versprechen (stable wird nicht auf beta gezogen), Versionen ordnen wie Releases, Downloads werden
über die angekündigte Prüfsumme verifiziert und `http` verworfen, ein laufender Editor blockiert die
Installation, `install.json` hält die Vorversion für den Rückweg, und der First-Start-Marker sagt der
Anwendung, dass sie gerade aktualisiert wurde. **Delta-Updates** stehen seit dem letzten Schritt:
`tools/packaging/delta.py` schickt nur die geänderten Bereiche (1 MiB mit 4 KiB Änderung → unter 2 %
Patch), das Manifest nennt pro Basisversion ein Paket, und verifiziert wird immer das *Ergebnis*
gegen den Digest des vollen Pakets — ein Patch für die falsche Basis wird verworfen, und wenn ein
Patch nicht passt, wird das volle Paket geladen statt das Update scheitern zu lassen. **Delta-Ketten
stehen seit dem letzten Schritt (1,0 PW):** ein Manifest-Eintrag trägt `from` **und** `to`, der
Updater sucht den kürzesten Weg von der installierten Version zum Ziel, und jeder Sprung deklariert
sein Ergebnis (`to_sha256`/`to_size`) — sonst wäre der Zwischenstand das eine, was niemand prüft, und
aus dem Zwischenstand baut der nächste Patch. Geprüft wird nach **jedem** Sprung, ein Fehlschlag nennt
den Sprung statt des Pakets, und `tools/packaging/delta_set.py` baut die Kette aus einem Verzeichnis
versionierter Installer. **Die Update-Oberfläche steht seit dem letzten Schritt (1,0 PW):** das Panel ist
ein View-Modell (`sculper/app/update_surface.{h,cc}`), kein Dialog — es zeigt, was der Updater
entschieden hat, verweigert aber zwei Dinge, die ein Aufruferfehler nicht auf den Bildschirm bringen
darf (ein Angebot, das nicht neuer ist, und „fertig" ohne verifizierte Signatur), lässt den Fortschritt
nur vorwärts laufen, verweigert das Installieren bei laufender Anwendung mit einem Satz statt mit einem
Klick, der nichts tut, und zeigt die Patch-Ersparnis als Zahl. Was fehlt: ein Durchlauf auf einer
echten Maschine.

**Datei- und Netzwerk-Isolation (0,3 PW Linux + 1,5 PW Windows + 1,0 PW macOS belegt):** die zweite Sandbox
(`sculper/plugins/isolation.{h,cc}`) beantwortet, was ein Plugin *erreichen* darf. Eine **Allowlist**
statt einer Verbotsliste: das Plugin-Verzeichnis und der Loader read-only, ein Scratch-Verzeichnis
read-write, alles andere verweigert der Kernel — **Landlock** (ABI zur Laufzeit abgefragt, weil ein
Distributionskernel älter sein darf als die Header) plus ein **seccomp-Filter**, der jede Socket-Art
mit `EACCES` abweist; das Protokoll läuft ohnehin über zwei geerbte Rohre. Getestet wird das nicht mit
einem Mock, sondern mit einem geforkten Kind, das wirklich öffnet, wirklich anlegt und wirklich
`socket()` ruft — nachdem der Elternprozess dieselben drei Dinge ungefangen getan hat, damit eine
Verweigerung nicht „die Datei gibt es nicht" bedeutet. Der Test hält auch die Grenze fest, an der eine
Allowlist gefährlich wird: fehlt `/lib`, stirbt der Start im Loader, und ein echtes `plugin_echo`
startet unter der Vorgabe-Policy nur, weil die Runtime-Pfade ausdrücklich in der Liste stehen.

**Windows hat seit dem letzten Schritt dieselbe Antwort:** ein **AppContainer** (`Sculper.PluginHost`)
wird vom Elternprozess vorbereitet, per `PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES` an
`CreateProcessW` gehängt und mit genau den ACLs versehen, die die Policy nennt (lesen/ausführen für
das Plugin-Verzeichnis, alles für das Scratch-Verzeichnis, `FILE_TRAVERSE` auf den Elternpfaden —
additiv, die vorhandene DACL bleibt). **Keine Capabilities heißt kein Netz**, dieselbe Aussage wie der
seccomp-Filter auf Linux, nur von einem anderen Mechanismus. Geprüft wird das dort, wo Windows ist:
das Kind fragt sein eigenes Token (`TokenIsAppContainer`) und versucht eine Datei zu öffnen, die der
Benutzer lesen darf — beides muss dastehen, sonst wäre es die Meinung des Elternprozesses.

**macOS hat dieselbe Antwort bekommen, mit dem Werkzeug, das es gibt:** `sandbox_init` mit einem
**SBPL-Profil** — `(deny default)`, dann genau die Pfade der Policy (lesen für Plugin und Runtime,
schreiben für das Scratch-Verzeichnis), `(deny network*)` wenn die Policy das Netz verweigert. Die
Pfade werden per `realpath` aufgelöst, weil `/tmp` dort ein Symlink auf `/private/tmp` ist und eine
Regel auf `/tmp/x` nichts trifft; ein Pfad, den es nicht gibt, lässt `apply_isolation` scheitern,
statt dem Plugin weniger Rechte zu geben als versprochen. Drei Dinge hat die CI dort gekostet, und
alle drei sind jetzt im Code: **ein Pfad braucht beide Schreibweisen** — die Dateioperation wird
gegen den aufgelösten vnode geprüft, der Weg dorthin aber gegen den Text, den der Prozess schreibt,
also stehen `(subpath "/private/tmp/x")` und `(subpath "/tmp/x")` samt `file-read-metadata` für die
Elternverzeichnisse beider Schreibweisen im Profil (dieselbe Aussage wie `FILE_TRAVERSE` auf Windows,
nur leiser: fehlt sie, gibt es keine Fehlermeldung, nur ein `EACCES` an einer anderen Stelle);
**`deny default` verweigert auch das Netz**, eine Policy, die es erlaubt, braucht ein ausdrückliches
`(allow network*)`; und **„Socket geht auf" ist auf macOS die falsche Frage** — der Deskriptor
entsteht, verweigert wird erst `connect`, die Probe misst deshalb das Erreichen und nicht das
Anlegen. Die API ist seit 10.8 deprecated und weiterhin der einzige Weg, den ein unprivilegierter
Prozess hat — das steht hier, weil es stimmt.

**Die Signaturprüfung läuft inzwischen wirklich (1,0 PW):** kein Behaupten mehr, sondern `signtool
verify /pa` auf dem Installer, den der Windows-Job gerade gebaut hat — signiert mit einem
**Wegwerf-Zertifikat**, das nur für diesen Lauf im Maschinen-Root-Store liegt, und in derselben
Codebahn geprüft, die später das Update prüft (`signature_probe.py` startet `updater.py`, wie der
Nutzer es täte). Drei Fälle, alle echt: signiert und unverändert → angenommen und bereitgestellt;
**ein Byte hinter der Signatur angehängt** (Manifest für die manipulierten Bytes neu gebaut, damit nur
die Signatur der Grund sein kann) → verweigert; ein File, das niemand signiert hat → verweigert, ohne
Rest auf der Platte. Zwei Dinge hat die CI dabei gekostet: in den **Benutzer**-Root-Store schreiben
wartet auf einen Dialog, den kein Runner hat (der Maschinen-Store geht), und ein relatives
Arbeitsverzeichnis kann keine `file://`-URL im Manifest sein.

**Installieren und Deinstallieren ist seit dem letzten Schritt ausgeführt (1,0 PW):** drei Schritte auf
einem frischen Windows-Runner — stilles Installieren in ein leeres Verzeichnis, Prüfung jeder Zusage
des Skripts (Dateien, Startmenü, Uninstall-Eintrag, `sculper://`, „Open with" für `.blend`, aber
ausdrücklich nicht der Standardhandler), stilles Deinstallieren und die Gegenprobe: alles Installierte
ist weg, `%APPDATA%\Sculper` und die Kanalwahl nicht. Dabei ist ein echter Fehler aufgefallen:
`InstallDir` und `Version` überlebten die Deinstallation und zeigten danach auf ein gelöschtes
Verzeichnis — jetzt `uninsdeletevalue`, während der Kanal bleibt, weil er eine Wahl des Nutzers ist.

**Seit dem Plugin-Profil** (`sculper/plugins/plugin_profile.{h,cc}`) bekommt ein Plugin die **Policy,
die es verdient**, statt einer für alle: das Profil startet beim gemeinsamen Default und nimmt weg,
was die Deklaration nicht rechtfertigt — die Teilmengen-Eigenschaft ist über alle 31 vergebbaren
Capability-Kombinationen geprüft, nicht an drei Beispielen. Monoton (mehr deklarieren heißt nie
weniger Zugriff, sonst wäre die billigste Art an Rechte zu kommen eine überflüssige Angabe), und was
nicht vergebbar ist, wird **verweigert statt still gestrichen**: `kNetwork` gibt es im Protokoll, einen
Socket-Broker nicht, also ein Nein mit Satz statt eines Plugins, das am Kernel scheitert und wie ein
Host-Fehler aussieht. 31 Kombinationen, 237 Checks.

**Offen und nicht gezählt (2,5 PW):** ein Durchlauf auf einer **fremden** Maschine (fremdes Konto,
echter Virenschutz) und die Store-Einreichung.
Der **Datei-Dialog-Broker** (`sculper/plugins/file_broker.{h,cc}`) schließt die Lücke, die das Profil
offen ließ: ein Plugin kann jetzt um eine Datei *bitten* — und der Host besitzt den Dialog, weil ein
Dialog im Plugin ein Dialog ist, der sich skripten lässt. Eine Anfrage, die einen Pfad nennt, wird
**ungelesen** verweigert (kein `stat`, keine Anzeige: „existiert diese Datei" ist schon die
Beobachtung, die die Allowlist verhindern soll), ein Abbruch ist eine Ablehnung statt eines leeren
Pfads, ein Grant ist eine Datei mit Verbrauch (ein falscher Modus kostet kein Budget), und der
gespeicherte Pfad ist der zur Vergabezeit **aufgelöste** — ein danach umgehängter Symlink leitet das
Grant nicht um. Das Plugin erfährt den Pfad nie, nur Handle und Anzeigename; `policy_with_grants` legt
die vergebenen Pfade zur Policy, `revoke_all` nimmt sie wieder heraus. 89 Checks.

**Seit der Montage** (`plan_launch` in `plugin_profile.h`) ist auch das Zusammenbauen da: Manifest →
Profil → Grants → Policy in **einer** Entscheidung, und bei einer Ablehnung eine *leere* Policy statt
einer Default-Policy — ein Aufrufer, der `ok` ignoriert und nur `reason` liest, kann dann trotzdem
nicht starten. Die Datei-Ein-/Ausgabe geht über **Ströme** (`open_stream`/`read_stream`/
`write_stream`): das Plugin nennt Handle und Offset, nie eine Datei; ein Offset hinter dem Ende ist
eine kurze Lesung, ein Schreib-Stream zählt seine *Bytes* gegen ein Limit (nicht seine Offsets — sonst
wäre „einmal 64 MiB" durch Umsetzen auf Offset 0 beliebig oft gratis), und ein widerrufenes Grant
schließt seine Ströme. 144 Checks im Broker, 278 im Profil.

**Und der Start** (`sculper/plugins/launcher.{h,cc}`, `launch_plugin`): der eine Aufruf, der die
Entscheidung konsumiert. Er prüft selbst statt sich auf den Aufrufer zu verlassen — ein abgelehnter
Plan erreicht `spawn` nie (das Programm wird nicht einmal angesehen, damit eine Ablehnung im Log nicht
wie ein fehlgeschlagenes `exec` aussieht), ein handgebauter Plan mit `ok = true` und leerer Policy wird
abgelehnt (die Form eines Bypasses), und ein Startfehler kommt in den Worten des Betriebssystems.
`plugin_echo` startet unter der abgeleiteten Policy als Gegenbeweis, und der Isolationsbericht des
Kindes wird gegen `isolation_available()` geprüft. 24 Checks.

**Und die Sitzung** (`sculper/plugins/session.{h,cc}`, `PluginSession`): die Reihenfolge als ein
Objekt. `test_pipe`, `test_launcher` und `test_supervisor` bauten „Prozess starten, HELLO lesen,
verhandeln" vorher jeweils von Hand nach, um überhaupt etwas prüfen zu können — fünfmal derselbe
Ablauf, und keine Stelle, an der ein Fehler *in* der Reihenfolge auffallen konnte. Die Sitzung fügt
vier Zusagen hinzu, die es nur über den Teilen gibt: ein abgelehnter Plan startet keinen Prozess
(der einzige Einstieg geht durch `launch_plugin`, ein Call danach sagt `kNotReady` statt zu hängen),
die **Meldung hat eine Frist** (`hello_timeout_ms` ist der Unterschied zwischen „kein Plugin" und
„hängt" — und der Test misst beide Fälle getrennt: ein Prozess, der stirbt, wird in Millisekunden als
gestorben gemeldet, ein Prozess, der lebt und schweigt, nach der Frist als Frist), der **Call
blockiert, aber die Uhr gehört dem Aufrufer** (`call_timeout_ms` → `kTimeout`, als Fehler gezählt),
und **Schließen ist idempotent und sagt, was es tat** (`stop` mit Frist, Exit-Code). Eine Ablehnung
vor dem Senden wird dabei *benannt* statt als „noch offen" zurückgegeben: der Host kann für einen Call
ohne Id nicht antworten, also liest die Sitzung den Zähler, der sich bewegt hat (`kTooLarge` u. a.).
44 Checks. Ihr halbes Personenwochen-Gewicht kommt aus dem Pipe-Posten, nicht aus einem neuen: der
Plan ist Wochen × Personen, und dieser Schritt benennt eine Schätzung genauer, statt sie zu erhöhen —
deshalb bewegt sich die Fortschrittszahl nicht.

**Ein Befund, den erst dieser Test sichtbar macht (macOS, offen, ungezählt):** auf dem aktuellen
macOS-Runner startet ein Plugin unter `sandbox_init` und ist tot, bevor es ein Byte schreibt — das
Kind stirbt mit **SIGABRT** (`exit=-1 signal=6`), `sandbox_init` hat vorher Erfolg gemeldet und das
`exec` ist durchgelaufen. Vorher fragte das niemand: `test_pipe` startet ohne Policy,
`test_launcher` und `test_isolation` prüfen `alive()` **unmittelbar** nach dem Start und sehen den
Prozess in diesem Moment noch leben. Erst wer auf die *Ankündigung wartet* — die Sitzung — sieht,
dass nie eine kommt. Zwei Erklärungen wurden geprüft und **beide verworfen**, samt Rücknahme der
Änderung: ein fehlendes `file-map-executable` im Profil und eine zu schmale Pfadliste (Cryptex-Wurzel
statt `…/Cryptexes/OS/usr/lib`). Der Befund bleibt damit offen und ist im Test **namentlich
übersprungen** statt stillschweigend bestanden: `platform_kills_the_loader` prüft Signal 6 nach 20 ms
und schreibt den Grund in die Ausgabe. Was ihn entscheiden würde: eine macOS-Maschine und eine
Bisektion des Profils — oder der Nachweis, dass `sandbox_init` vor `exec` auf dieser Version nicht
mehr mit einer signierten Binärdatei zusammengeht (`libsystem_secinit`); dann ist die macOS-Isolation
selbst ein eigener Posten und keine Zeile in diesem.

**Und die Erlaubnis kommt vom Plan, nicht vom Plugin** (`Host::require_capabilities`, 20 Checks in
`test_plugins`): bis hierher glaubte der Host, was das HELLO behauptete — `capabilities_ =
manifest.capabilities`, ohne Vergleich. Die Policy regelt Dateien und Sockets; welche **Anfragen**
der Host ausführt, entscheidet die Capability-Maske. Ein Plugin, dessen Deskriptor „lesen“ verspricht
und das „schreiben“ und „Panel zeichnen“ dazuerfindet, hätte also Rechte bekommen, die ihm niemand
gegeben hat — der einzige Ort im ganzen Haus, an dem nicht der Plan, sondern der Plugin-Autor die
Rechte bestimmte. Jetzt gilt: was angekündigt wird, muss eine Teilmenge des Gewährten sein (weniger
ist erlaubt — ein Plugin, das mehr deklariert als es nutzt, ist ehrlich); sonst wird der Handshake
abgelehnt, `unrequested_capabilities` sagt wie viele, `capabilities()` bleibt leer und `ready` falsch,
und der erste Call ist `kNotReady`. Dieselbe Zeile steht im Supervisor-Pfad (`PipePlugin`), damit
nicht die eine Tür offen bleibt, die keinen Plan hat. Der Plan trägt dafür seine gewährte Menge
selbst (`LaunchPlan::granted`), und ein abgelehnter Plan trägt eine **leere** — „abgelehnt“ darf nicht
als „alles erlaubt“ gelesen werden.

**Und das Programm kann ein Plugin prüfen** (`sculper --plugin-check PATH --capability LIST`,
`sculper/app/plugin_check.{h,cc}`, 65 Checks in `test_plugin_check`): die ganze Kette — Plan, Policy,
Prozess, Pipe, Handshake, Call-Tabelle — war bis hierher nur aus Tests erreichbar, und „führ unsere
C++-Tests aus“ ist keine Antwort an einen Plugin-Autor. Jetzt gibt es eine, und sie ist dieselbe, die
der Editor benutzen wird: das Plugin wird unter der Policy gestartet, die seine deklarierten
Capabilities verdienen, muss sich anmelden, wird **einmal** gerufen (der erste Anfragetyp, den die
gewährten Rechte erlauben — `required_capability` ist die eine Abbildung, die auch der Host benutzt)
und wieder gestoppt. Vier Antworten, jede einzeln geprüft und im CI am **Binary** provoziert: 0
angenommen, 1 das Plugin hat sich danebenbenommen, 2 nichts ist gelaufen. Die Vokabel ist eine
Tabelle: sechs Namen, jeder zurückgelesen, ein Tippfehler wird benannt statt still zu weniger Rechten
zu führen. Auf macOS liefert der Modus heute ehrlich die 1 aus dem Loader-Befund weiter — dieselbe
Aussage, nur an einer Stelle, die ein Autor ohne C++-Kenntnisse lesen kann.

**Und ein Plugin sagt jetzt selbst, was es ist** (`sculper/plugins/descriptor.{h,cc}`, 155 Checks in
`test_descriptor`): bis hierher war der „Deskriptor" ein `PluginManifest`, das ein Host im Speicher
zusammensetzte — auf die Frage „wie sagt ein Plugin-Autor uns, was er braucht?" gab es keine Antwort
außer einem C++-Test. Jetzt gibt es eine Datei, `plugin.json` neben dem Binary, mit vier Fakten
(`schema`, `id`, `name`, `version`) und einer Liste von Capabilities. Gelesen wird eine **exakt
dokumentierte Teilmenge** von JSON, und alles andere wird mit einem Satz abgelehnt: verschachtelte
Objekte, Fließkomma, `true`/`null`, Kommentare, Komma am Ende, BOM, Text nach dem Objekt, ein
Schlüssel zweimal, ein Surrogat als Escape. Unbekannte Schlüssel und unbekannte Capabilities werden
**benannt, mit Vorschlag** (`"capabilties"` → `"capabilities"`, `"scene_read"` → `"scene-read"`) —
denn beides still zu schlucken hieße: ein Plugin mit weniger Rechten als gemeint, und ein Fehler, der
erst beim ersten Call auffällt. Die Grenze bleibt dieselbe wie überall in dieser Schicht: die Datei
ist eine *Deklaration*, keine Gewährung — `network` darf darin stehen, `plan_launch` verweigert es
trotzdem, und der Handshake verweigert weiterhin ein Plugin, das mehr ankündigt als gewährt wurde.
`sculper --plugin-check PATH` liest die Datei neben dem Binary; `--capability` bleibt für den
Einzeiler, und wenn beides da ist, müssen sie übereinstimmen („a declaration has one source").

**Und die Anwendung rendert** (`sculper/shell/surface.{h,cc}`, `sculper/shell/paint.{h,cc}`,
`sculper/app/application.{h,cc}`, 59 + 76 Checks): jede Schicht war gebaut und geprüft — Theme,
Tokens, Layout, fünf Draw-Passes, Befehlsliste, Damage, Batches — und **kein einziges Bild** war
daraus je entstanden. `sculper --frames 30 --size 1024x640 --out window.ppm` macht jetzt einen Frame:
Theme lesen, drei Editoren legen (Outliner | Viewport | Properties zwischen Kopf- und Statusleiste),
Befehlsliste bauen, Damage, Plan, und eine Referenz-Rasterisierung in eine RGBA8-Fläche, die als PPM
oder PNG herausfällt — das PNG ohne Bibliothek, mit gestapelten Deflate-Blöcken, weil ein Bild, das
man auf einem Rechner ohne Bildbearbeitung nicht öffnen kann, kein Bild ist, das jemand prüft. Die Pixelstufe ist bewusst die langsame: Rechtecke und gerundete Rechtecke mit 4×4-
Coverage in den Eckquadraten, ganzzahlig, ohne Zeit, ohne Threads — sie existiert, damit ein Frame auf
einer Maschine ohne GPU entsteht und damit ein echter Backend ein zweites Bild zum Vergleichen hat.
Deterministisch bis aufs Byte: derselbe Aufruf gibt denselben 64-Bit-Hash, und genau das ist die
Assertion, mit der CI prüft, dass „die Anwendung läuft" (30 Frames, PPM-Kopfzeile, gleicher Hash bei
zwei Läufen, anderer bei 200 %, PNG-Signatur, Ablehnung unter 640×400). Der Weg zum Fenster ist seit dem dreiunddreißigsten Schritt halb
gegangen: `--window` öffnet auf Windows ein echtes Win32-Fenster, rendert hinein, nimmt Größen-
änderungen aus der Nachrichtenschleife an und schließt auf Wunsch nach N Frames — CI öffnet es
bei jedem Lauf. Auf jeder anderen Plattform sagt dasselbe Programm in einem Satz, dass es dort
noch kein Backend gibt, und gibt 1 aus; X11 und Cocoa sind damit die nächsten zwei Dateien, nicht
die nächste Unbekannte. Was wirklich fehlt, ist Text (Font-Atlas) und die GPU — nicht der Rahmen.

**Und die Schnittstelle für Programme.** Ein Editor ist für Menschen; ein Agent braucht Zeilen. Seit
dem vierunddreißigsten Schritt gibt es `sculper --headless`: ein Befehl pro Zeile als flaches
JSON-Objekt, eine JSON-Antwort pro Befehl, Grenzen als Absagen, kein Wanduhr-Wert in keiner Zeile. Das
Vorbild ist `blender -b --python`, und die vier Dinge, die dort funktionieren, sind übernommen: ein
Modus ohne Oberfläche, ein Skript, ein Schalter für den Exit-Code eines gescheiterten Skripts, und ein
erster Aufruf (`env`), der die Maschine beschreibt, statt sie zu erraten. Drei Dinge sind bewusst
anders, weil das Vorbild an genau diesen Stellen weh tut: ein gescheiterter Befehl setzt den Exit-Code
**von sich aus** (Blenders `--python-exit-code` steht standardmäßig auf 0, und die Reihenfolge der
Argumente entscheidet, ob er wirkt), der Strom **stoppt** beim ersten Fehler statt drei Befehle später
auf einem halben Zustand weiterzulaufen, und es gibt **keine Python-Abhängigkeit** — die Befehlssprache
ist JSON, weil dieses Programm keine Bibliothek hat und keine will. Was das für den Betrieb heißt:
derselbe Frame, derselbe Hash, auf einem Laptop, in einem Container und auf einer Maschine ohne
Grafikkarte; die GPU ist für diese Schnittstelle keine Voraussetzung, sondern eine spätere Beschleunigung
desselben Bildes.

**Was noch fehlt:** der Editor, der die Sitzung hält — die Reihenfolge existiert jetzt als Objekt und
als Test, aber es gibt noch kein Fenster, das sie benutzt, und keine Store-Paketierung darum herum.

**Exit:** Out-of-Process-Bridge mit < 2 ms/Call; 3 Pilot-Partner integriert; signierter Installer
(Authenticode + Zeitstempel); Update-Kanäle (stable/beta/nightly); SmartScreen-Reputation
aufgebaut; Crash-Reporting opt-in; DSGVO-Doku.

### M8 — Parity-Hardening & 1.0 LTS (12 Wochen, 8 Personen)
**Exit:** Kompatibilitätskontrakt 100 % grün; zwei Upstream-Syncs (5.2.x) ohne Paritätsverlust
absolviert; 8-h-Soak; 3 Tiers im Budget; Release Notes; Support-Handbuch; Übersetzung
DE/EN; Bug-Budget: keine bekannten P0/P1.

## 3. Team

| Rolle | Anzahl | Aufgabe |
| --- | --- | --- |
| Tech Lead / Architekt | 1 | Schichten, Adapter, ADRs, Upstream-Sync |
| RHI-/Graphics-Engineer | 2 | Vulkan/D3D12, Residency, PSO, Profiling |
| Renderer-/Shading-Engineer | 1–2 | Forward+, Schatten, Probes, FSR |
| Engine-/Depsgraph-Engineer | 1 | Sculper Graph, Scheduling, Determinismus |
| Geometry-Engineer | 1 | SoA-Mesh, Cluster-LOD, Streaming, BVH |
| UI-/Tools-Engineer | 1–2 | Shell, Theme, Editoren |
| Build/Release/QA-Engineer | 1 | CI, Hardware-Lab, Installer, Signierung |
| Technical Artist | 0,5 | Szenen-Korpus, Golden Images, visuelle Abnahme |
| Product/Community | 0,5 | Doku, Release Notes, Issue-Triage |

**Peak:** 9–10 FTE (M5–M7). **Gesamtaufwand:** ~230–260 Personenmonate.

## 4. Budgetrahmen

| Block | Annahme | Kosten |
| --- | --- | --- |
| Personal | 240 PM × 11–13 k€ | 2,6–3,1 M€ |
| Hardware-Lab | 4 Geräte + Reserve | 12–18 k€ |
| Lizenzen/Tools | CI-Runner, Signierung, Tracy Pro optional | 25–40 k€ |
| Recht (G1) + Marke | Gutachten + Anmeldung | 15–25 k€ |
| Design (Logo final, UI-Feinschliff) | Agentur/Freelance | 20–35 k€ |
| Puffer (20 %) | — | 0,5–0,6 M€ |
| **Summe** | | **3,2–3,8 M€** (ohne Puffer-Variante bis 6 M€ bei langsamem Teamaufbau) |

**Abgespeckte Variante (empfohlen zum Start):** M0 + G1 + M1 + M2 + M3 = 8 Monate,
4–5 Personen, **0,55–0,8 M€** → ein Produkt, das bereits messbar schneller ist und eine eigene
Marke hat. Auf dieser Basis ist Finanzierung/Community-Aufbau realistisch.

## 5. Upstream-Sync-Kalender

| Zeitpunkt | Ereignis | Gate |
| --- | --- | --- |
| monatlich | 5.2.x-Bugfix-Merge auf `sync/next` | Konfliktfreiheit, CI grün |
| quartalsweise | vollständiger Sync + Parity-Run | Parität 100 %, Perf-Delta ≤ 2 % |
| jährlich | Bewertung: auf nächste LTS wechseln? | ADR + Migrationsplan |

## 6. Definition of Done (pro Feature)

1. Implementiert hinter Adapter, kein Kern-Patch ohne ADR.
2. Test: Unit + Integration + (bei Optik) Golden Image.
3. Performance: Messung vorhanden, im Budget oder begründete Ausnahme mit Ticket.
4. Doku: Nutzer-Doku (was sieht man) + Entwickler-Doku (wie erweitert man).
5. Parität: Kompatibilitätskontrakt grün.
6. Lizenz: SPDX-Header, keine fremden Codes ohne Provenance-Eintrag.
