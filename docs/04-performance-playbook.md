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

```
        ┌────────────────────────────────────────────────────────────┐
        │ FrameStats: gpu_ms, cpu_ms, present_ms, vram_used, temp?    │
        └───────────────┬────────────────────────────────────────────┘
                        ▼
        Ziel p95 ≤ target_ms (16.6 / 33.3 / 50 je Geräteklasse)
                        │
     ┌──────────────────┴───────────────────┐
     │ zu langsam?                          │ zu schnell (seit > 2 s)?
     ▼                                      ▼
  Stufe senken:                        Stufe heben (max. 1/Sekunde)
   1. render_scale 100 → 85 → 75 → 67 → 50 %
   2. Schattenatlas halbieren
   3. LOD-Bias +0.5
   4. Probe-Rate halbieren
   5. TAA-Samples halbieren
   6. Ray-Budget halbieren (EEVEE-Pfad)
                                        │
                        ┌───────────────▼───────────────┐
                        │ Hysterese: 250 ms Totzeit,    │
                        │ max. 1 Änderung/500 ms,       │
                        │ Nutzer-Override „Feste Qualität"│
                        └───────────────────────────────┘
```

Wichtig: Der Regler ändert **nur Qualitätsparameter**, nie Semantik oder Ausgabe. Ein Render
(`F12`) läuft immer mit den eingestellten (vollen) Qualitätsparametern — der Regler gilt nur für
den interaktiven Viewport. Das ist die entscheidende Trennung: **Interaktivität wird adaptiv,
das Ergebnis bleibt deterministisch.**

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
