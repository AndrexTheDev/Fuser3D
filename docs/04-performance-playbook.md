# 04 — Performance-Playbook (iGPU-first)

Dieses Dokument ist die Arbeitsanweisung für Performance: **Budgets**, **Taktiken pro Subsystem**,
**Regelkreis** und **Messmethodik**. Es gilt das Prinzip *„Messen, budgetieren, automatisieren,
erst dann optimieren"*.

---

## 1. Realitätscheck: was auf T0 wirklich limitiert

Auf einem 4-Kern-Laptop mit Intel UHD 620 / Iris Xe und 8 GB Shared Memory sind die Engpässe
in dieser Reihenfolge relevant:

| Rang | Engpass | Symptom | Hebel |
| --- | --- | --- | --- |
| 1 | **GPU-Speicher / Bandbreite** | Ruckeln, Nachladen, Treiber-Reset | Quantisierung, Streaming, Residency, kleinere Formate |
| 2 | **Shader-/PSO-Kompilierung** | Sekunden-Freezes | PSO-Cache, Vorwärmen, Surface-ABI, Fallback-Shader |
| 3 | **Draw-Call-/CPU-Overhead** | fps skaliert mit Objektzahl, nicht mit Pixeln | Batching, Indirect, Cluster-Culling |
| 4 | **Overdraw / Füllrate** | fps skaliert mit Auflösung | Render-Scale, FSR, frühe Tiefe, Shadow-Atlas-Reduktion |
| 5 | **Depsgraph-Latenz** | UI „hängt" nach Änderungen | Frame-Budget, Vertagen, inkrementelle Auswertung |
| 6 | **Startkosten** | 4–9 s bis interaktiv | Lazy-Init, Python-Precompile, mmap |
| 7 | **Thermik/Stromsparen** | nach 5 min bricht alles ein | Dauerlast-Budget, kein Dauer-Redraw, VSync-Anpassung |

Die Reihenfolge ist die Priorisierung der Roadmap: RHI (1,2,3) vor Graph (5) vor Shell (6,7).

## 2. Budgets

Vollständig maschinenlesbar in [`bench/budgets.yaml`](../bench/budgets.yaml). Auszug (p95, T0):

| Metrik | Budget | Messbedingung |
| --- | --- | --- |
| Frame Orbit, 1 Mio. Tri | ≤ 16,6 ms | 1080p, Solid + Overlays, 60 s Mittel |
| Frame Orbit, 5 Mio. Tri | ≤ 33,0 ms | dito, Auto-LOD aktiv |
| Frame idle (keine Interaktion) | ≤ 8 ms bei 30 Hz Redraw **oder** 0 Redraw | Idle-Erkennung |
| Input-Latenz (Maus → Bild) | ≤ 50 ms | 240-fps-Kamera, High-Speed-Cam optional |
| Shader-Erstkompilierung (Standardmaterial) | ≤ 250 ms | kalter PSO-Cache |
| Shader-Recompile nach Parameteränderung | ≤ 16 ms | warmer Cache |
| Undo 100 k Vertices | ≤ 16 ms | Transform-Operation |
| Sculpt-Step 1 Mio. Multires | ≤ 33 ms | Pinselstrich, 60 Hz Ziel |
| Datei laden, 100 MB `.blend` | ≤ 1200 ms bis Viewport | SSD, kalt |
| Datei speichern, 100 MB | ≤ 1500 ms | inkl. Kompression |
| Kaltstart bis interaktiv | ≤ 1800 ms | ohne Add-ons, kalter OS-Cache |
| RSS nach Start | ≤ 380 MB | Standardszene |
| VRAM Standardszene @1080p | ≤ 700 MB | inkl. Overlays + Schatten |
| GPU-Budget-Auslastung | ≤ 85 % des Gerätebudgets | Peak über 10 s |

**Regel:** Ein Budget ohne Test ist ein Wunsch. Jede Zeile hat einen Test in `bench/` und läuft
nächtlich auf dem T0-Runner (Dokument 10).

## 3. Taktiken pro Subsystem

### 3.1 Speicher (größter Hebel)

1. **Quantisierte Render-Meshes** (10/10/10/2-Normalen, half-UVs) → −55 % Vertex-Bytes.
2. **Chunk-lokale Koordinaten** (float3 relativ zur Chunk-Origin) → Präzision bei kleiner
   Bitzahl, weniger Bandbreite, bessere Vertex-Cache-Lokalität.
3. **Textur-Streaming** mit Mip-Tail-Upload: nur die sichtbaren Mip-Level resident, Rest auf Disk.
   KTX2/Basis-Kompression für importierte Assets, verlustfrei für `.blend`-interne Bilder (Parität).
4. **Residency-Budget = 70 %** des vom Treiber gemeldeten Budgets, mit harter Reserve für
   Frame-Spitzen; Eviction nach System-RAM (pinned), Wiedereinlagerung mit Deadline.
5. **Copy-on-write + Arenas**: Undo-Snapshots teilen unveränderte Blöcke; Allokationen in
   Pool-Arenen pro Subsystem, keine Fragmentierung über Sitzungsdauer (Blender-Allokator
   `guardedalloc` bleibt als Debug-Werkzeug verfügbar).

### 3.2 Geometrie & Draw-Submission

1. **Ein Draw pro Material-Batch**, Cluster-Auswahl auf der GPU, `DrawIndexedIndirect`.
2. **LOD-Auswahl nach Screen-Error**, nicht nach Distanz — vermeidet „Popping" bei
   Teleobjektiv-Kameras und spart mehr Dreiecke.
3. **HZB-Okklusion zweipassig** (Deferred → Disocclusion-Pass), damit keine sichtbare Geometrie
   fehlt; bei iGPUs per Default **an**, abschaltbar.
4. **Instancing-First**: identische Meshes (Bäume, Schrauben) laufen als Instanzen mit
   Per-Instance-Daten im Buffer, nie als eigene Objekte im Draw-Stream.
5. **Kein Re-Upload bei unveränderten Daten**: Versionierung pro Chunk; Änderung an einem
   Vertex lädt einen Chunk, nicht das Mesh.

### 3.3 Shading & Beleuchtung

1. **Clustered Forward+**, Cluster-Grid 16×9×24 als Startwert (empirisch bestätigt als guter
   Kompromiss aus Speicher und Shading-Kosten).
2. **Light-Culling im Compute-Pass**, Zugriff über Indizes statt kopierter Lichtlisten.
3. **Schatten:** ein Atlas, Cascades per Refit, 512–2048 px adaptiv; keine Virtual Shadow Maps.
4. **Probes:** Update-Rate adaptiv (jede N-te Frame), nicht pro Frame.
5. **TAA + FSR**: 2–8 TAA-Samples, Upscale 0,67×; bei starkem Budgetdruck 0,5×.
6. **Material-Permutationen begrenzen:** Surface-ABI mit Feature-Bits; PSO-Schlüssel =
   Hash(ABI-Version, Feature-Bits, Blend-State, MSAA, Render-Pass-Layout). Ziel: < 200 Pipelines
   im Standard-Set.

### 3.4 CPU & Scheduling

1. **Ein Job-System**, Work-Stealing, Prioritäten; Pool-Größe = physische Kerne.
2. **Frame-Budget-Governor** (Regelkreis, §4).
3. **Interaktionspfad ohne Allokationen**: Orbit/Transform/Sculpt nutzen vorab allokierte
   Scratch-Buffer; keine Heap-Allokation im Hot Path (Messung: Allokationen/Frame = 0).
4. **SIMD-Baseline AVX2** (mit SSE4.2-Fallback), optionaler AVX-512-Pfad; Datenlayout SoA.
5. **BVH-Bau** parallel, mit Top-Down-SAH und Tiefen-Cutoff; Embree-Nutzung prüfen
   (Apache-2.0, GPL-kompatibel) statt Eigenbau.

### 3.5 Start & IO

1. **Lazy-Init**: Renderer, Python-Interpreter, Add-ons, Asset-Browser erst bei Bedarf; Splash
   zeigt Fortschritt (kein „weißes Fenster").
2. **Python vorkompiliert** (`.pyc` gebündelt, `-X frozen_modules`), Add-on-Import in Worker-Thread.
3. **mmap für `.blend`**, sequentielles Vorablesen mit `posix_fadvise`-Äquivalent
   (`FILE_FLAG_SEQUENTIAL_SCAN`), Dekompression im Worker-Pool.
4. **Asset-Datenbank** als append-only Log + Index (kein Verzeichnis-Scan beim Start).
5. **Pipeline-Cache** im Benutzerprofil, versioniert, mit Größenlimit und LRU.

## 4. Der Regelkreis: Adaptive Quality Governor

Implementiert in `sculper/core/quality_governor.h` / `.cc`, geprüft durch
`sculper/tests/test_quality_governor.cc` (99 Checks) und `sculper/tests/governor_sim.cc`
(Szenario-Simulation). Der Regler ist der Grund, warum Sculper auf einem Laptop mit
integrierter Grafik *benutzbar* ist, ohne dass der Nutzer Slider suchen muss.

### 4.1 Warum eine Leiter und keine fünf Regler

Fünf unabhängige Regler (Render-Scale, Schatten, LOD, Probes, TAA) erzeugen kombinatorisches
Schwingen: jeder senkt den Druck des anderen, jeder reagiert auf dessen Wirkung. Deshalb gibt
es **sechs kohärente Stufen**, die nur gemeinsam geschaltet werden:

| Stufe | Render-Scale | Schattenatlas | LOD-Bias | Probe/N | TAA | Ray-Budget | GPU-Last |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 0 (voll) | 1,00 | 4096 | 0,0 | 1 | 8 | 1,00 | 1,00 |
| 1 | 0,85 | 3072 | +0,5 | 2 | 6 | 0,75 | 0,78 |
| 2 | 0,75 | 2048 | +1,0 | 2 | 4 | 0,50 | 0,61 |
| 3 | 0,67 | 1536 | +1,5 | 3 | 4 | 0,35 | 0,48 |
| 4 | 0,58 | 1024 | +2,0 | 4 | 2 | 0,25 | 0,37 |
| 5 (Boden) | 0,50 | 512 | +2,5 | 8 | 2 | 0,15 | 0,29 |

Die Stufen sind monoton: Render-Scale, Atlas und TAA fallen, LOD-Bias steigt. Das ist als
Test kodiert (`test_ladder_is_monotonic`), damit niemand beim Nachjustieren versehentlich eine
Stufe *teurer* macht als die vorherige.

### 4.2 Die vier Bremsen

Der eigentliche Aufwand liegt nicht im Senken der Qualität, sondern im **Nicht-Schwingen**:

1. **Rohwert-Counter, EWMA als Wächter.** „Zu langsam" wird auf dem *ungemittelten*
   Frame-Kostenwert gezählt (3 Frames in Folge nötig). Ein Zwei-Frame-Spike (Shader-Compile,
   OS-Scheduler) wird damit nicht zur „Entwicklung". Das Hochschalten verlangt zusätzlich,
   dass auch der geglättete Wert unter der Schwelle liegt — sonst schaukelt sich der Regler an
   einem einzelnen Ausreißer hoch.
2. **Asymmetrische Cooldowns.** Runter: 500 ms (Sicherheit). Hoch: 2500 ms (Komfort) — eine
   Szene, die zwischen dichtem und leerem Bereich pendelt, darf das Bild nicht alle zwei
   Sekunden umschalten.
3. **Änderungsbudget.** Maximal 4 Wechsel pro gleitendem 10-s-Fenster (gemessen auf der
   simulierten Frame-Uhr, nicht auf Wanduhr — ein pausiertes Fenster sammelt keine
   Gratis-Wechsel). Notfall-Ausnahme: bei mehr als 2× Budget darf trotzdem gesenkt werden,
   weil Ruckeln schlimmer ist als ein Qualitätssprung.
4. **VRAM-Vorrang.** Ab 90 % Speicherbudget wird sofort gesenkt (ohne Hysterese — das ist kein
   Weichheits-, sondern ein Allokationsproblem), danach getaktet mit 250 ms pro weiterer Stufe,
   damit ein einzelner Frame nicht die ganze Leiter kollabieren lässt. Hochschalten ist
   gesperrt, bis der Verbrauch unter 75 % fällt.

### 4.3 Was der Regler nie tut

* Er ändert **keine Semantik**: keine Objekte, keine Materialien, keine Ausgabe.
* Er gilt **nur für den interaktiven Viewport**. `F12` und Exporte laufen immer mit den vollen
  Einstellungen. Interaktivität ist adaptiv, das Ergebnis deterministisch.
* Er ist **deterministisch**: gleiche Frame-Zeitfolge rein, gleiche Stufenfolge raus
  (`test_deterministic`). Das macht Support-Fälle reproduzierbar.
* Er allokiert nicht, wirft nicht, macht kein I/O in `observe()` — die Funktion läuft einmal
  pro Frame.

### 4.4 Gemessene Ergebnisse der Simulation

Modell: `frame = max(cpu, gpu × Stufenlast) + present`, 60 Hz, Ziel 16,6 ms. Die Simulation
prüft die *Entscheidungen*, nicht die GPU — echte Zahlen kommen aus dem Hardware-Lab (§5).
Reproduzierbar mit `make -C sculper/tests sim`.

| Szenario | Endstufe | p95 | stabil nach | Wechsel | davon VRAM |
| --- | --- | --- | --- | --- | --- |
| leichte Szene (6 ms GPU) | 0 | 7,0 ms | — | 0 | 0 |
| mittlere Szene (11 ms) | 0 | 12,0 ms | — | 0 | 0 |
| schwere Szene (30 ms) | 3 | 15,6 ms | 1,05 s | 3 | 0 |
| sehr schwere Szene (90 ms) | 5 (Boden) | 27,3 ms | 0,82 s | 5 | 0 |
| Thermal-Rampe +2 %/s | 3 | 15,8 ms | 46,2 s | 3 | 0 |
| VRAM-Flut +2 %/s | 5 (Boden) | 7,0 ms | 33,4 s | 5 | 5 |
| pendelnde Last (3 s/3 s) | 1–2 | 16,6 ms | — | 11 / 40 s | 0 |

Lesart: Der Regler trifft in allen Fällen innerhalb von ~1 s eine stabile Stufe; die
„Thermal-Rampe" zeigt das gewünschte Nachführen (3 Wechsel über 46 s), die pendelnde Last das
Dämpfungsziel (11 Wechsel in 40 s statt dutzender). Zwei Szenarien enden am Boden — das ist
korrekt und wird als „Szene zu schwer für dieses Gerät" ausgewiesen, nicht als Reglerfehler:
bei 90 ms GPU-Last und bei dauerhaftem Speicherdruck gibt es keine Qualitätsstufe, die 60 fps
liefert.

### 4.5 Offen bis M2

* Anbindung an die echte Frame-Statistik (`GPUQuery`-Ring, Present-Timing) statt Modellwerten.
* Nutzer-Override „Feste Qualität" (Regler pausiert) und ein Overlay, das Stufe + Grund anzeigt.
* Geräteklassen: Ziel 33,3 ms für 30-Hz-Modus auf schwächsten Geräten, 50 ms im
  Batterie-/Hintergrundmodus.

## 5. Messmethodik

### 5.1 Hardware-Lab (Pflicht, sonst ist alles Theorie)

| Rolle | Gerät | Zweck |
| --- | --- | --- |
| T0-a | Laptop, i5-8250U, UHD 620, 8 GB, 1080p | härtester Fall |
| T0-b | Laptop, i7-1165G7, Iris Xe, 16 GB, 1080p | Zielgerät 2021+ |
| T1 | Desktop, GTX 1650, 16 GB | Mittelfeld |
| T2 | Desktop, RTX 3060, 32 GB | Referenz „läuft überall" |

Alle Geräte: Windows 11, feste Treiberversionen, **netzbetrieben**, definierte Energieprofile,
Raumtemperatur dokumentiert. Messungen mit **vsync aus**, 3 Wiederholungen, Median + p95.

Die Tabelle oben ist nicht nur Prosa: sie steht als Klassifikator im Code
([`sculper/core/device_profile.h`](../sculper/core/device_profile.h)) und wird gegen genau diese
vier Geräte getestet. Die Regeln sind bewusst konservativ, weil sie auf dem Gerät entschieden
werden, bevor der erste Frame existiert:

| Beobachtung | Folge |
| --- | --- |
| integrierte Grafik (geteilter Speicher) | **T0**, unabhängig von der gemeldeten VRAM-Größe — begrenzt wird die Bandbreite, nicht die Shaderzahl |
| dediziert, < 8 GB VRAM oder < 24 GB RAM | **T1** |
| dediziert, ≥ 8 GB VRAM und ≥ 24 GB RAM | **T2** |
| kein Vulkan und kein D3D12, < 512 MB Budget oder Treiber auf der Quirk-Liste | **Safe Mode** (funktioniert, statt zu warnen) |
| Mesh-Shader vom Treiber gemeldet, aber T0 | werden **nicht** aktiviert (Scheduler-Kosten > Nutzen) |
| Hardware-Raytracing, aber nicht T2 | **nicht** aktiviert (Denoiser teurer als die Einsparung) |
| Akku, oder T0 mit integrierter Grafik | Ziel **33,3 ms** statt 16,6 ms |

Der Klassifikator gibt zusätzlich einen Satz für das Performance-Overlay aus („Intel T0 safe mode
(no Vulkan/D3D12)"), weil §4.5 Stufe **und Grund** anzeigen will.

### 5.2 Szenen-Korpus

| Szene | Last | Prüft |
| --- | --- | --- |
| `default` | 1 Objekt | Start, Idle, UI-Kosten |
| `grid_1m` | 1 Mio. Tri, ein Mesh | Vertex-/Füllrate |
| `city_5m` | 5 Mio. Tri, 4 000 Objekte | Draw-Calls, Instancing |
| `textures_4k` | 200 × 4K-Texturen | VRAM/Streaming |
| `sculpt_1m` | Multires 1 Mio. | CPU-Geometrie + GPU |
| `shading_heavy` | 150 Materialien, 40 Lichter | PSO-Cache, Cluster-Lighting |
| `anim_rig` | 200 Bones, 5 000 Keys | Graph-Latenz |
| `io_100mb` | 100 MB `.blend` | Laden/Speichern |

### 5.3 Instrumentierung

- **Tracy** für CPU/GPU-Timeline (Frame-Marker pro Pass), Spans für Graph-Knoten.
- **GPU-Timestamps** pro Pass (RHI-Abstraktion, damit backendunabhängig).
- **Zähler**: Draw-Calls, Dreiecke submitted vs. gerastert, VRAM belegt/ Budget, PSO-Hits/Misses,
  Allokationen/Frame, Evictions/Frame.
- **Überlay** im Viewport (wie Blenders Performance-Overlay, aber mit Budget-Ampel).
- **Auto-Report** `sculper --bench <scene> --out json` für CI.

### 5.4 Anti-Muster (verboten)

- Optimieren ohne Baseline-Capture.
- „Mikro-Benchmarks" als Beweis für Nutzererlebnis (immer Szenen-Messung).
- p50 statt p95 berichten.
- Messen im Debug-Build.
- Messen mit VSync an (versteckt Jitter).
- Performance-PR ohne Vorher/Nachher-Tabelle im PR-Text.

## 6. Portierungs-Checkliste für übernommene Blender-Hot-Paths

Wenn ein Upstream-Pfad übernommen (nicht neu gebaut) wird, gilt:

1. Tracy-Span hinzufügen, Baseline messen, im Perf-Budget dokumentieren.
2. Allokationen im Hot Path zählen; > 0 → begründen oder Arena einführen.
3. Draw-Calls zählen; > 50 pro Editor-Redraw → batchen.
4. VRAM-Bedarf messen; > 64 MB pro Editor → streaming/kleinere Formate prüfen.
5. Erst danach optimieren — und das Ergebnis als Test ins `bench/` aufnehmen.
