# 03 — Zielarchitektur

Dieses Dokument beschreibt, **wie Sculper gebaut wird**: Schichten, Schnittstellen, Datenflüsse,
Threading- und Speichermodell. Es ist die technische Referenz für M1–M8.

Leitsatz: *Der Kompatibilitätskern liefert die Semantik. Die Sculper-Schichten liefern die Leistung.
Zwischen beiden steht eine schmale, testbare Adaptergrenze.*

---

## 1. Schichtenbild

```mermaid
flowchart TB
  subgraph L5["L5 · Sculper Shell (neu)"]
    UI["Editor-UI: Retained Display-Liste, Theme-Tokens, Damage-Rects"]
    WID["Widgets, Splash, Preferences"]
  end
  subgraph L4["L4 · Compat Core (geerbt, eingefroren)"]
    OPS["Operatoren · Kontext · Keymaps"]
    RNA["RNA / bpy · Node-Systeme · Modifier"]
    DNA["DNA / SDNA · .blend-IO"]
    IO["Importer/Exporter · Cycles-Anbindung"]
  end
  subgraph L3["L3 · Sculper Subsysteme (neu)"]
    FG["Sculper Graph · Scheduler + Frame-Budget"]
    FGE["Sculper Geometry · SoA, Cluster-LOD, Streaming"]
    FS["Sculper Shading · Forward+, AQ-Governor, FSR"]
    FRHI["Sculper RHI · Vulkan/D3D12/GL, Residency, PSO-Cache"]
  end
  subgraph L2["L2 · Plattform (geerbt, dünn)"]
    GHOST["GHOST-Win32 · Fenster, Events, Tablet, NDOF"]
    OS["Win32 · DXGI · Threads · IO"]
  end
  UI --> OPS
  OPS --> FG
  RNA --> FG
  FG --> FGE
  FG --> FS
  FGE --> FRHI
  FS --> FRHI
  FS --> RNA
  UI --> GHOST
  FRHI --> OS
  GHOST --> OS
  DNA --> IO
```

**Kritische Regel:** Alle Pfeile von „geerbt" nach „neu" laufen über Adapter-Header in
`sculper/adapter/`. Kein Upstream-Code inkludiert Sculper-Header direkt — dadurch bleibt der
Patch-Bestand klein und der Upstream-Merge billig.

## 2. Sculper RHI — die Speicher- und Zeichenbasis

### 2.1 Anforderungen

| Anforderung | Warum | Konsequenz |
| --- | --- | --- |
| Explizite Allokation + Budget | iGPU-Shared-Memory, Vulkan kann nicht auslagern | Residency-Manager als Pflichtinstanz |
| Pipeline-Cache persistent | belegter Ruckler-Faktor Nr. 1 | PSO-Cache + Vorwärmen |
| 3 Backends | Altgeräte (GL), Windows-Brei (D3D12/WARP), Upstream-Ziel (Vulkan) | dünne Schnittstelle, ~20 Befehle |
| Bindless-lite | Draw-Call-Armut | Descriptor-Arrays, statische Slots |
| Fallback-Renderer | Intel-Treiberfehler | zweiter, simpler Pfad („Safe Mode") |

### 2.2 Schnittstelle (Auszug)

```cpp
// sculper/rhi/sculper_rhi.h  — bewusst klein gehalten
namespace sculper::rhi {

struct DeviceCaps {
  bool bindless, mesh_shader, timeline_semaphores, unified_memory;
  uint64_t vram_budget, vram_budget_min;   ///< aus VK_EXT_memory_budget / DXGI 1.4
  uint32_t subgroup_size, max_push_constants;
  Api api;                                  ///< VULKAN | D3D12 | GL
};

struct ResidencyBudget {
  uint64_t target_bytes;    ///< harte Obergrenze (z. B. 70 % des Budgets)
  uint64_t hard_limit;
  float    eviction_slack;  ///< Reserve für Frame-Spitzen
};

class Device {
 public:
  static Device* create(const DeviceDesc&);          // wählt Backend
  virtual TextureHandle  create_texture(const TextureDesc&) = 0;
  virtual BufferHandle   create_buffer(const BufferDesc&, Residency) = 0;
  virtual void           make_resident(Handle) = 0;   // blockierend, mit Priorität
  virtual void           evict(Handle) = 0;           // nach System-RAM, pinned
  virtual PipelineHandle get_pipeline(const PipelineKey&) = 0; // Cache-hit oder async compile
  virtual void           submit(const FrameGraph&) = 0;
  virtual DeviceStats    stats() const = 0;           // ms, bytes, cache-hits
};

} // namespace sculper::rhi
```

Der Vertrag selbst steht in [`sculper/rhi/device.h`](../sculper/rhi/device.h): undurchsichtige
Handles (0 = ungültig), Deskriptoren, `DeviceCaps`, Prioritätsbänder. Die erste Implementierung ist
[`sculper/rhi/null_device.cc`](../sculper/rhi/null_device.cc) — ein **Headless-Backend**, das nichts
zeichnet, aber Residency und PSO-Cache genauso bedient wie ein echtes Gerät. Damit läuft alles oberhalb
der RHI (Frame-Graph, Benchmarks, Vergabetests) schon jetzt in CI, deterministisch und ohne GPU; wenn
Vulkan und D3D12 dazukommen, implementieren sie denselben Header und die Tests bleiben stehen.

Zwei Details, die dort bewusst so sind: Eviction macht Handles **tot statt baumelnd** (nach jeder
Anfrage wird die Live-Liste gegen die Residency-Tabelle abgeglichen), und `Priority::Pinned` pinnt
die Ressource wirklich — eine Überbuchung endet dann als Ablehnung mit Grund, nicht als Thrashing.

### 2.3 Residency-Manager (der wichtigste Unterschied zu Blender)

```
                          ┌──────────────────────────────────────────┐
  Anfrage (Textur/Mesh)   │  ResidencyManager                        │
  ───────────────────────►│  1. passt es ins Budget? → make_resident │
                          │  2. sonst: Eviction-Kandidaten ranken    │
                          │     (letzte Nutzung, Priorität, Größe)   │
                          │  3. Evict → System-RAM (pinned staging)  │
                          │  4. Re-Resident mit Frame-Deadline       │
                          │  5. Budget überschritten? → Quality-Drop  │
                          └──────────────────────────────────────────┘
```

Regeln:

- **Nie OOM.** Bei Budgetdruck wird zuerst Qualität reduziert (Mip-Level, LOD-Bias,
  Shadow-Atlas), dann erst blockiert.
- **Unified Memory wird erkannt** (`DeviceCaps::unified_memory`) und anders budgetiert
  (z. B. 55 % des Shared-Budgets, weil das OS und der Browser mitspielen müssen).
- **Eviction ist billig:** Alles, was evictet werden kann, ist aus CPU-Daten reproduzierbar
  (Mesh aus Compat Core, Textur aus Datei) — keine Datenverluste.

Umgesetzt ist der Kern davon in [`sculper/core/residency.h`](../sculper/core/residency.h) — die
Buchhaltung ohne GPU, mit den Regeln oben als Code:

| Regel | Umsetzung |
| --- | --- |
| zwei Grenzen | `target` (70 % des Budgets, bei Unified Memory 55 %) und `hard_limit`; dazwischen wird gearbeitet |
| Rangfolge | niedrigste Priorität zuerst, dann älteste Nutzung, dann die größte Ressource (mehr Luft pro Eviction) |
| nie OOM | eine Anfrage über `hard_limit` wird **vor** jeder Eviction abgelehnt, mit Grund (`TooLarge`, `Pinned`, `TableFull`) |
| Pinning | gepinnte Ressourcen werden nie verdrängt; eine Ablehnung wegen Pinning ist eine normale Antwort, kein Fehler |
| keine Allokation | feste Tabelle (4.096 Einträge, ~200 KB); voll heißt „abgelehnt", nicht `std::bad_alloc` |
| Determinismus | dieselbe Anfragesequenz ergibt dieselbe Belegung — im Test nachgewiesen |

## 3. Sculper Graph — Evaluierung mit Frame-Budget

Der erste Teil davon steht in [`sculper/graph/graph.h`](../sculper/graph/graph.h): Kanten werden
**deklariert** (ein Pass sagt, was er liest und schreibt), nicht zur Laufzeit entdeckt. Darauf
laufen drei Entscheidungen, die alle ohne GPU prüfbar sind:

| Entscheidung | Regel | Warum |
| --- | --- | --- |
| **Culling** | Rückwärts-Fixpunkt: ein Pass bleibt, wenn er eine Ausgabe schreibt oder etwas, das ein bleibender Pass liest | ein unsichtbarer View-Layer oder ein zugeklappter Editor kostet dann *nichts*, statt wenig |
| **Reihenfolge** | Kahn mit deterministischem Tie-Break nach Deklarationsindex | zwei Builds derselben Anwendung müssen dieselbe Pass-Reihenfolge submitten, sonst ist ein Frame-Capture nicht reproduzierbar |
| **Ablehnung** | Zyklus, zwei Schreiber auf einer Ressource, keine Ausgabe, leerer Graph | ein Graph, der stillschweigend nichts tut, ist schlimmer als keiner |

Noch nicht umgesetzt (und deshalb auch nicht in der Fortschrittsschätzung): die eigentliche
Pass-Ausführung mit Barrieren, transienten Ressourcen und Aliasing.

### 3.1 Zielkonflikt

Blenders Depsgraph optimiert **Durchsatz**: alle markierten Knoten abarbeiten, dann zeichnen.
Auf einem 4-Kern-Laptop mit iGPU führt das zu langen Frames. Sculper Graph optimiert **Latenz**:
ein Frame hat ein Budget; was nicht hineinpasst, wird **vertagt, vereinfacht oder als
Platzhalter** dargestellt — mit sichtbarem Status.

### 3.2 Modell

```cpp
struct Task {                 // ein ausführbarer Evaluierungsschritt
  TaskId id; NodeId node;
  Cost cost_estimate;         // aus Historie gelernt (EMA pro Knotentyp + Datengröße)
  Priority prio;              // UI > VIEWPORT_INTERACTIVE > VIEWPORT_IDLE > BACKGROUND
  CancelPolicy cancel;        // NEVER | SAFE_POINT | RESTARTABLE
};

class FrameBudgetGovernor {
  // Eingang: p95-Framezeit der letzten 30 Frames, Geräteklasse, Thermik-Proxy
  // Ausgang: budget_ms für Sculper Graph, render_scale, lod_bias, shadow_quality
  QualityTarget regulate(FrameStats);
};
```

Eigenschaften:

- **Deterministische Ergebnisse:** Die Ausführungsreihenfolge ändert nie das Resultat, nur den
  Zeitpunkt der Sichtbarkeit. Das ist testbar (Hash über evaluierte Daten bei gleicher Szene).
- **Kostenmodell kalibriert sich selbst** (EMA pro Knotentyp × Elementanzahl); Startwerte aus
  M2-Messungen.
- **Interaktive Vorrangregel:** Während einer Maus-Interaktion (Orbit, Sculpt-Stroke) werden
  teure, nicht sichtbare Zweige zurückgestellt; nach Stroke-Ende wird nachgezogen.
- **Sichtbarkeitsbewusst:** Nur was in mindestens einem Viewport/ Render sichtbar ist, wird
  evaluiert (ähnlich View-Layer-Culling, aber feiner).

### 3.3 Was Sculper Graph **nicht** tut

Es ändert keine Knoten-Semantik, keine Modifier-Reihenfolge, keine Ergebnisse. Es ist eine
Ausführungsstrategie über derselben Knotenmenge. Damit bleibt Parität erhalten.

## 4. Sculper Geometry

### 4.1 Zwei Repräsentationen, eine Wahrheit

| Repräsentation | Zweck | Eigenschaften |
| --- | --- | --- |
| **Edit-Mesh** (BMesh-kompatibel) | Modellieren, Topologie, Undo | halb-kantenbasiert, mutierbar, copy-on-write |
| **Render-Mesh** (neu, SoA) | Zeichnen, Cluster, Streaming | quantisierte Attribute, unveränderlich, versionsbehaftet |

Der Compat Core arbeitet auf dem Edit-Mesh (Parität). Die neue Schicht erzeugt daraus Render-Meshes
und hält sie inkrementell aktuell (nur geänderte Bereiche).

### 4.2 Quantisierung & Speicher

| Attribut | Format | Bytes/Vertex |
| --- | --- | --- |
| Position | float3 relativ zur Chunk-Origin | 12 |
| Normale | 10/10/10/2 snorm | 4 |
| Tangent (signed) | 10/10/10/2 snorm | 4 |
| UV0 | 2× half | 4 |
| UV1 | 2× half (optional) | 4 |
| Farbe | RGBA8 | 4 |
| **Summe typisch** | | **28–32** |

Gegenüber klassischem Layout (Pos 12 + Norm 12 + Tan 16 + UV 8 + UV1 8 + Col 16 = 72 B) ist das
eine **Reduktion um > 55 %** — bei iGPU-Shared-Memory direkt framezeitrelevant, weil Bandbreite
und Cache-Druck sinken.

### 4.3 Cluster-LOD

```
Mesh ──► Clusterizer (128 Dreiecke, ≤ 64 Vertices, gruppenweise, Grenzen gelockt)
          │
          ├── LOD0 (Original)
          ├── LOD1 (50 %) ──┐  monotone Fehlerschranke,
          ├── LOD2 (25 %)   │  crack-freie Grenzen (boundary lock)
          └── LOD3 (12 %) ──┘
          │
     GPU-Culling: Frustum · Normal-Cone · HZB-Okklusion (zweipassig, konservativ)
          │
     ein Indirect-Draw pro Material-Batch (kein CPU-Roundtrip)
```

**Fallback-Leiter** (wichtig für alte iGPUs):

1. Vulkan + `VK_EXT_mesh_shader` (Iris Xe, RDNA2+, Turing+) → Mesh-Shader-Pfad.
2. Vulkan ohne Mesh-Shader → Compute-Culling + `vkCmdDrawIndexedIndirect`. 
3. GL 4.3 / Safe Mode → klassische Batches mit CPU-LOD-Auswahl (kein Cluster-System).

Jede Stufe ist eine **Qualitäts-/Feature-Stufe**, kein Sonderfall im Code: dieselbe Szene, dieselbe
Semantik, unterschiedliche Aufbereitungstiefe.

## 5. Sculper Shading

- **Forward+ mit Clustered Lighting** (16×9×24-Gitter als Startwert, empirisch zu tunen):
  ermöglich viele Lichter ohne Deferred-Bandbreitenachteil.
- **Fixer Surface-ABI:** Node-Graph → einheitlicher „Surface-IL"-Block; das vermeidet
  Permutations-Explosion (Hauptursache der Kompilier-Ruckler) und erlaubt einen PSO-Cache mit
  ≤ 200 Pipelines im Standardfall.

Die Buchhaltung dieses Caches steht in [`sculper/rhi/pso_cache.h`](../sculper/rhi/pso_cache.h) —
bewusst ohne Treiber, damit Eviction, Vertagung und der persistente Blob auf einer Maschine ohne
GPU prüfbar sind:

| Entscheidung | Grund |
| --- | --- |
| eigener Hash über benannte Felder | `std::hash` über eine Struktur hasht Padding; identische Pipelines wären dann je nach Build ein oder zwei Einträge |
| Zustandsmaschine statt Flag | `Pending`/`Compiling`/`Ready`/`Failed`; ein Treffer ist nur `Ready`, und `Failed` wird gemerkt statt jeden Frame neu versucht |
| Eviction verschont `Compiling` | sonst verschwindet Arbeit, die ein Compiler gerade zurückgeben will |
| voller Tisch aus Compilern → Handle 0 | die Anfrage wird auf den nächsten Frame vertagt, statt Arbeit zu stehlen |
| Blob deterministisch, versioniert, feldweise | zwei Läufe desselben Builds erzeugen dieselben Bytes; nur `Ready` wird geschrieben |
- **Adaptive Quality Governor** regelt pro Frame: interne Renderauflösung (50–100 %),
  Schattenatlas 512–4096, Probe-Update-Rate, Ray-Budget, LOD-Bias, TAA-Sample-Zahl.
  Ziel: p95-Framezeit ≤ Budget, mit Hysterese gegen Oszillation.
- **Upscaling:** FSR 1 (EASU+RCAS, MIT) als universeller Default, FSR 2/XeSS/DLSS optional.
  Bei 0,67× Render-Scale sinkt die Pixelarbeit um ~55 % — der größte Einzelhebel auf T0.
- **Shadow-Strategie:** gecachte Atlas-Shadows + Cascade-Refit statt Virtual Shadow Maps
  (VSM ist auf iGPUs unverhältnismäßig teuer).
- **Cycles bleibt unverändert** (Parität, Apache-2.0) — inkl. Texture-Cache aus 5.2.

## 6. Sculper Shell — UI, die nichts kostet

| Technik | Wirkung |
| --- | --- |
| Retained Display-Liste, GPU-seitig | kein Re-Layout pro Frame |
| Damage-Rects | nur geänderte Regionen neu zeichnen → Idle-CPU ≈ 0 |
| SDF-Glyph-Atlas + Icon-Atlas | Text/Icons in einem Draw statt vielen |
| Theme-Tokens statt Literalfarben | Rebranding/Theme-Wechsel ohne Codeänderung |
| `Waitable Swapchain` / DXGI-Flip | niedrige Latenz, kein Tearing, wenig Strom |

Die Shell ersetzt **nur die Zeichen- und Layoutschicht**, nicht das Editorverhalten: Operatoren,
Kontexte, Areas, Screens und Keymaps bleiben die des Compat Cores. Die Migration erfolgt
editor-weise (Outliner → Properties → 3D-Viewport-Overlays → Node-Editoren), jeweils mit
Golden-Image-Tests gegen das Referenz-Blender.

## 7. Threading-Modell

```
Main/UI-Thread        : Events, Operatoren, sofortige UI-Rückmeldung (nie > 8 ms blockiert)
Frame-Thread          : Sculper Graph Scheduling, Submit an RHI
Worker-Pool (N-1)     : Geometrie, Modifier, BVH, Shader-Vorwärmung, IO, Import
Background-Threads    : Autosave, Thumbnails, Netzwerk (Erweiterungen), Telemetrie
```

- Einziger Job-System (kein zweites Thread-Pool à la TBB + eigener Pool parallel).
- **Kein Oversubscription** auf 4-Kern-Geräten: Pool-Größe = physische Kerne, UI-Thread zählt mit.
- Alle Frame-relevanten Wartebedingungen haben ein Deadline-Objekt; bei Überschreitung wird
  abgebrochen und ein Platzhalter gezeichnet („progressive Ergebnisse").

## 8. Plugin-Architektur

| Typ | Mechanismus | Lizenzfolge |
| --- | --- | --- |
| Python-Add-on / Extension | unverändert `bpy`, `blender_manifest.toml` kompatibel | GPL-kompatibel (Upstream-Regel) |
| Render-Engine | unverändert `bpy.types.RenderEngine` | GPL (In-Process) |
| Native Erweiterung | **Out-of-Process-Bridge** (shared memory + Cap'n-Proto-artiges Schema) | proprietär möglich, weil separater Prozess |
| Node-/Asset-Pakete | unverändert `.blend`-Assets | Assets bleiben beim Urheber |

Die Bridge ist der legale und technische Trick, kommerzielle Integrationen zu ermöglichen, ohne
die GPL zu verletzen (kein dynamisches Linken, definierte Datenübergabe). Latenzziel < 2 ms/Call.

## 9. Datenfluss eines Frames (Beispiel: Orbit in einer 5-Mio.-Dreiecke-Szene)

```
Input ──► Operator (Compat Core) ──► Kamera-Matrix geändert
     ──► Sculper Graph: nur View-abhängige Knoten invalidieren
     ──► Sculper Geometry: Cluster-Auswahl + Culling (GPU, 1–2 Compute-Pässe)
     ──► Sculper Shading: Forward+ Pass, Schatten-Refit, TAA/FSR
     ──► Sculper RHI: Residency-Check, Submit, Present
     ──► Governor: Framezeit messen → nächste Frame-Parameter
```

Sichtbar für Nutzer:innen: flüssiges Orbits, ohne dass etwas „nachlädt" — weil LOD und Streaming
bereits im Vorfeld (Idle-Zeit) arbeiten.

## 10. Verzeichnisstruktur (Zielzustand)

```
sculper/
  rhi/            # Backends: vulkan/ d3d12/ gl/  + residency/ pipeline_cache/
  graph/          # scheduler, budget governor, cost model
  geometry/       # render_mesh, clusterizer, streaming, culling
  shading/        # forward+, shadow, probe, upscaler
  shell/          # display list, widgets, theme, icons
  adapter/        # die einzigen Berührungspunkte zum Compat Core
vendor/blender/   # git subtree, 5.2 LTS, unverändert
patches/          # ≤ 40 Dateien, nummeriert, begründet, getestet
branding/         # Logo, Tokens, Theme
bench/            # Budgets, Szenen, Harness
tools/            # compat, build, release
docs/             # diese Dokumente
```
