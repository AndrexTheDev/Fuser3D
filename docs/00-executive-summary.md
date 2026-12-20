# 00 — Executive Summary

**Ziel:** Sculper — ein Blender-äquivalenter 3D-Editor für Windows, der auf schwacher Hardware
(Onboard-Grafik, 8 GB RAM) flüssig arbeitet, mit identischen Funktionen, identischen Schnittstellen
und identischen Ausgaben.

**Kernaussage:** Das Ziel ist erreichbar — aber nicht durch Nachprogrammieren, sondern durch
**Ableitung von Blender plus gezielter Neu-Architektur der Performance-kritischen Schichten.**

---

## 1. Warum ein Fork die einzige realistische Route ist

Die Forderung „komplett dieselben Funktionen, dieselben Plugin-Schnittstellen, dieselben Exporte"
ist im Kern eine Forderung nach **Verhaltensidentität**. Bei einer 30 Jahre gewachsenen Anwendung
ist das Verhalten selbst die Spezifikation — und diese Spezifikation ist nur im Quellcode vollständig
enthalten:

| Anforderung | Was sie technisch bedeutet | Nur per Fork erreichbar? |
| --- | --- | --- |
| `.blend` öffnen/speichern wie Blender | Byte-kompatibles DNA/SDNA-Schema inkl. Pointer-Relokation, Endianness, Versions-Patching | **Ja** — DNA ist ein Abbild der C-Structs; jede Abweichung bricht die Lesbarkeit |
| Add-ons laufen unverändert | RNA-Reflexion, Operatoren, Registrierung, `bpy.types`, Kontext-System, Keymaps | **Ja** — RNA wird aus DNA generiert, nicht handgeschrieben |
| Gleiche Exporte | glTF/FBX/USD/Alembic-Exporter inkl. aller Optionen, Mesh-Optimierung, Custom Attributes | Praktisch ja |
| Gleiche Render-Engine-Plugins | `bpy.types.RenderEngine`, Sync-/Draw-Callbacks, Pass-Handling | **Ja** |
| Gleiche Node-Systeme | `bNodeTree`-IDs, Socket-Identifier, Versionierung, Laufzeit-Evaluierung | **Ja** |
| Gleiche UI-Bedienung | Operatoren, Kontexte, Keymaps, Edit-Mode-Tool-Flows | **Ja** |

Ein Clean-Room-Nachbau würde bedeuten: DNA-Schema, RNA-Reflexion, ~200 Modifier, ~600 Nodes,
Compositor, Cycles-Anbindung, Sculpt-PBVH, Video-Sequencer, Grease Pencil, USD-Hydra, FBX-Parser
und Python-API-Semantik parallel zu einem sich bewegenden Upstream nachzubauen. Realistischer
Aufwand: **> 150 Personenjahre**, mit dauerhaftem Paritäts-Rückstand. Das ist kein Produkt, das
ist ein Forschungsprogramm.

**Deshalb:** Sculper ist ein **GPL-konformer Fork von Blender 5.2 LTS**, bei dem genau die
Schichten ersetzt werden, die für Performance und Marke verantwortlich sind. Der Kompatibilitätskern
(„Compat Core") bleibt unangetastet und wird per CI gegen ein Referenz-Blender geprüft.

## 2. Was neu gebaut wird (die eigentliche Ingenieursleistung)

| Neue Schicht | Ersetzt | Warum |
| --- | --- | --- |
| **Sculper RHI** (Vulkan 1.3 / D3D12 / GL-Fallback) | Blenders `gpu/`-Abstraktion | Explizites Speicher-Residency-Management, PSO-Cache, WARP-Fallback, bindless-lite |
| **Sculper Graph** (Scheduler + Frame-Budget-Governor) | interne Ablauflogik des Depsgraph | Priorisierte Arbeitsteilung, Latenz statt Durchsatz, keine UI-Blockade |
| **Sculper Geometry** (SoA, quantisiert, Cluster-LOD, Streaming) | Mesh-/Batch-Aufbereitung | Draw-Call-Armut und VRAM-Druck sind die iGPU-Flaschenhälse Nr. 1 und 2 |
| **Sculper Shading** (Forward+, Adaptive Quality, FSR) | EEVEE-Renderpfad | EEVEE Next ist auf Low-End nachweislich langsamer als Legacy und VRAM-hungrig |
| **Sculper Shell** (Retained GPU-UI, Damage-Rendering) | Teil der Editor-Draw-Pfade | 0-ms-Idle, 120-Hz-fähig, Theme-Tokens statt fester Farben |

Der Kompatibilitätskern bleibt: `makesdna`, `makesrna`, `bpy`, Node-Systeme, Modifier, Operatoren,
Exporter, Cycles (Apache-2.0, GPL-kompatibel), GHOST-Win32-Shell.

## 3. Performance-Versprechen (messbar, nicht rhetorisch)

Referenz T0 = Intel Iris Xe / UHD 620, 8 GB RAM, 4 Kerne, Windows 11, 1920×1080.

| Metrik | Blender 5.2 (typisch) | Sculper v1.0 (SLO) |
| --- | --- | --- |
| Kaltstart bis interaktiver Viewport | 4–9 s | **≤ 1,8 s** |
| Idle-CPU im Editor | 2–6 % | **≤ 0,5 %** |
| Orbit, 1 Mio. Dreiecke, Solid-Shaded | 20–45 fps | **60 fps** (16,6 ms p95) |
| Orbit, 5 Mio. Dreiecke | 5–15 fps | **30 fps** (33 ms p95) |
| Erster Material-Shader | 800–3000 ms Ruckler | **≤ 250 ms**, danach ≤ 16 ms |
| VRAM, Standardszene @1080p | 1,2–2,5 GB | **≤ 700 MB** |
| Undo (100 k Vertices) | 40–150 ms | **≤ 16 ms** |
| RSS nach Start | 450–900 MB | **≤ 380 MB** |

Vollständige Budgets inkl. Toleranzen: [`bench/budgets.yaml`](../bench/budgets.yaml).

## 4. Aufwand, Zeit, Geld

| Variante | Dauer | Team | Budget | Ergebnis |
| --- | --- | --- | --- | --- |
| **Fork-Rebrand** (M0–M2) | 4 Monate | 3 | 220–320 k€ | Sculper 0.1: eigener Name, eigenes Theme, identische Funktionen, erste RHI-Gewinne |
| **Fork + RHI + Quality-Governor** (M0–M5) | 14 Monate | 6–8 | 1,6–2,4 M€ | Sculper 0.5: iGPU-Versprechen erfüllt, Beta-fähig |
| **Vollprogramm** (M0–M8, v1.0 LTS) | 30–34 Monate | 8–10 | 3,5–6 M€ | Sculper 1.0 LTS, 3 Hardware-Tiers, Plugin-Host |

Realistische Startstrategie: **M0–M2 finanzieren, an messbaren iGPU-Gewinnen (M3) das Produkt
beweisen, dann skalieren.**

## 5. Die fünf größten Risiken

1. **Upstream-Drift** — wir verzweigen uns und können Blender-Updates nicht mehr ziehen.
   *Gegenmittel:* Patch-Budget (≤ 40 Dateien), Adapter-Schicht, vierteljährlicher Sync als
   Release-Gate.
2. **GPL** — kein proprietärer Build möglich; Add-ons und native Plugins bleiben GPL.
   *Gegenmittel:* Geschäftsmodell auf Support/Hosting/Schulung/Hardware-Bundles; Out-of-Process-
   Plugin-Bridge für kommerzielle Integrationen.
3. **Markenrecht** — Blender-Name und -Logo sind **nicht** Teil der GPL. *Gegenmittel:* eigener
   Name, originales Logo, „kompatibel mit Blender"-Formulierung, Anwaltsprüfung (Gate G1).
4. **Treiberqualität auf iGPUs** — dokumentierte Crashes/Artefakte auf Intel-Xe mit EEVEE Next.
   *Gegenmittel:* eigener Renderpfad, Safe-Mode-Renderer, Treiber-Matrix-CI, Crash-Telemetrie.
5. **Erwartungsmanagement** — „1:1" ist eine Invariante, die nur durch Disziplin hält.
   *Gegenmittel:* Paritäts-Tests als Build-Gate, keine „kleinen Verbesserungen" am Kern.

## 6. Name und Werkzeuge

Der frühere Arbeitstitel ist verworfen (Historie in [`brand.json → meta.history`](../brand/brand.json));
das Produkt heißt **Sculper** (von *sculpt* + *-er*: das Werkzeug, das Form aus Material schlägt). Der Name ist keine Marketing-Entscheidung am Rand,
sondern eine Variable: Produktname, EXE, Python-Namespace, Verzeichnisse und Domains stehen in
[`brand/brand.json`](../brand/brand.json). Ein Werkzeug
([`tools/rebrand/rebrand.py`](../tools/rebrand/rebrand.py)) wendet sie an, ein CI-Gate beweist,
dass kein Altname überlebt — auch nicht in Binärdateien. Runbook:
[Dokument 11](11-rebranding.md).

Bereits lauffähig (Phase 0, 77 Unit-Tests):

| Werkzeug | Prüft / erzeugt | CI-Gate |
| --- | --- | --- |
| `tools/rebrand/rebrand.py` | Umbenennung, Denylist, Binärschutz | `--check --strict-binary` |
| `tools/theme/gen_theme.py` | `theme_tokens.h`, Rollen-Dokument | `--check` |
| `tools/build/bootstrap.py` | Umgebungscheck, CMake-Presets, gepinnte Dependencies | `--write-presets` + `diff` |
| `tools/compat/sdna_hash.py` | `.blend`-Layout-Konformanz | `--expect sdna/ref-5.2.json` |
| `tools/docs/check_links.py` | relative Links in der Doku | Exit-Code |

## 7. Nächste Schritte (konkret, in Reihenfolge)

1. **G1 Recht:** Anwaltsprüfung Fork/GPL/Marke, Logo-Originalität (2 Wochen, ~5–8 k€).
2. **M1 Bootstrap:** Blender 5.2 LTS auf Windows bauen, Rebranding, Source-Publikation, Theme.
3. **M2 Harness:** DNA-Konformanz, `bpy`-Testsuite, Exporter-Golden-Files, Perf-Lab (3 Laptops).
4. **M3 RHI-Beweis:** Sculper RHI hinter bestehender Abstraktion; Ziel −25 % Framezeit, −40 % VRAM,
   −80 % Shader-Ruckler auf T0 — als öffentlich nachvollziehbarer Benchmark.
