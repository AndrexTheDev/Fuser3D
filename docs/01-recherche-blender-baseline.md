# 01 — Recherche: Blender als Baseline

Ziel dieses Dokuments: verstehen, **wie** Blender gebaut ist, **was** daran für einen Fork
unantastbar ist und **wo genau** die Performance auf schwacher Hardware verloren geht. Alle
Aussagen mit Quelle; Annahmen sind als solche markiert.

---

## 1. Versionslage (Stand: 30.11.2026)

| Version | Datum | Status | Relevanz für Sculper |
| --- | --- | --- | --- |
| 5.2 **LTS** | 14.07.2026 | stabil, Fixes bis **07/2028** | **Fork-Basis** (empfohlen) |
| 5.3 | 10.11.2026 | aktueller Stable | Feature-Referenz, nicht Basis |
| 5.4 | in Entwicklung (Alpha) | — | Beobachten |
| 4.5 LTS | 15.07.2025 | Fixes bis 07/2027 | Ausweichbasis, falls 5.x-Ökosystem zu jung |

Begründung 5.2 LTS: zwei Jahre Sicherheits-/Bugfix-Support, identisch zum Supportfenster, das
wir unseren Nutzer:innen versprechen können; 5.x-Serie ist die Linie mit Vulkan, neuer
Farbpipeline und Slotted Actions. Quelle: [Blender Release Notes Index](https://developer.blender.org/docs/release_notes/),
[5.2-LTS-Notizen](https://developer.blender.org/docs/release_notes/5.2/).

**Wichtig für Parität:** Blender 5.2 hat gegenüber 5.1 u. a. Socket-Identifier (Compare/Random
Value) und Grease-Pencil-Frame-Semantik geändert. Unsere Kompatibilitätsaussage gilt immer
**relativ zu genau einer Upstream-Version** — nie „Blender allgemein".

## 2. Die Architektur in fünf Schichten

Blender ist konsequent geschichtet. Diese Schichtung ist der Grund, warum ein Fork überhaupt
möglich ist, ohne das Produkt zu zerstören — jede Schicht hat eine definierte API.

| Schicht | Ort (Upstream) | Aufgaben | Von Sculper ersetzbar? |
| --- | --- | --- | --- |
| **DNA** | `source/blender/makesdna/` | Serialisierbare C-Structs = `.blend`-Format | **Nein** (Kompatibilitätskern) |
| **RNA** | `source/blender/makesrna/` | Reflexionsschicht, `bpy`-API, UI-Generierung | **Nein** |
| **BKE / Kernel** | `blenkernel/`, `blenlib/` | Datenoperationen, Modifier, Libs | Teilweise (Allokatoren, Caches) |
| **Depsgraph** | `depsgraph/` | Abhängigkeitsgraph, Evaluierung, Scheduling | **Ja** (Sculper Graph) |
| **Editors / WM** | `editors/`, `windowmanager/` | Operatoren, UI, Events, Screens | Teilweise (Draw-Schicht) |
| **GPU** | `gpu/` | Abstraktion über GL/Vulkan/Metal | **Ja** (Sculper RHI) |
| **GHOST** | `intern/ghost/` | Fenster, Events, Kontext, Tablets | Nein (nur Win32-Adapter) |
| **Engines** | `intern/cycles/`, EEVEE | Rendering | Cycles: nein; EEVEE-Pfad: ja |

Quellen: [Code Layout](https://developer.blender.org/docs/features/code_layout/),
[Architektur-Übersicht (Archiv)](https://archive.blender.org/wiki/2015/index.php/Dev:Source/Architecture/Overview/),
[Projekt-Wiki-Übersicht](https://deepwiki.com/blender/blender).

### 2.1 DNA / SDNA — warum man das `.blend`-Format nicht „nachbauen" kann

Ein `.blend`-File ist im Wesentlichen ein **Speicherabbild** der C-Structs, zerlegt in
File-Blocks (`BHead`: alte Speicheradresse, SDNA-Index, Count). Die Datei enthält am Ende einen
`DNA1`-Block: eine kompakte, maschinenlesbare Beschreibung **aller** Structs (Namen, Typen,
Feldreihenfolge, Größen). Beim Laden vergleicht Blender das Datei-SDNA mit dem eigenen SDNA und
mappt Felder: neue Felder werden genullt, entfernte übersprungen, Typänderungen konvertiert.

Konsequenz für Sculper: Das SDNA ist **kein abwärtskompatibles Protokoll, sondern eine
Struct-Layout-Beschreibung**. Wer das Layout ändert, kann alte Dateien noch lesen (dank SDNA),
aber:

- Blender kann Dateien, die Sculper schreibt, nur lesen, wenn die Structs **exakt** dem
  Upstream-Layout entsprechen (bzw. über SDNA-Mapping kompatibel sind).
- Pointer werden über die alten Adressen relokiert — Layout-Änderungen an Pointer-Feldern
  brechen die Relokation.

Genau deshalb ist die Regel „DNA bleibt unangetastet" keine Bequemlichkeit, sondern die
Voraussetzung für die Anforderung „Exporte und Ausgaben müssen dieselben sein". Details und
Prüfverfahren: [06 — Kompatibilitätskontrakt](06-kompatibilitaetskontrakt.md).

Quellen: [Mystery of the Blend](https://github.com/fschutt/mystery-of-the-blend-backup),
[Blender DNA erklärt](https://harlepengren.com/blender-dna-unraveling-the-internal-structure/),
[Dev-Wiki DNA](https://archive.blender.org/wiki/2015/index.php/Dev:Source/Architecture/Overview/).

### 2.2 RNA / `bpy` — die eigentliche Plugin-Schnittstelle

RNA ist eine Reflexionsschicht: Sie beschreibt jede Eigenschaft (Typ, Bereich, UI-Metadaten,
Callbacks) und generiert daraus Python-Properties, UI-Layouts **und** die Undo-/Datei-Anbindung.
Add-ons interagieren fast ausschließlich über RNA (`bpy.types.*`, `bpy.ops.*`, `bpy.context`),
selten über C.

Damit ist die Plugin-Frage beantwortet: **`bpy`-Parität = RNA-Parität = DNA-Parität.**
Wer RNA unverändert lässt, bekommt Add-on-Kompatibilität „gratis"; wer sie „aufräumt", verliert
sie sofort.

### 2.3 Depsgraph — der Performance-mitbestimmende Kern

Der Dependency Graph besteht aus äußeren Knoten (Datablöcke/Entitäten) und inneren
„atomic-eval"-Knoten (einzelne Auswertungsschritte). Ein Scheduler führt die markierten Knoten
in Abhängigkeitsreihenfolge aus, parallelisiert über einen Task-Pool.

Zwei strukturelle Eigenschaften sind für Low-End-Hardware relevant:

1. **Evaluierung ist eng an UI-Frames gekoppelt.** Teure Auswertungen (Modifier, Geometry Nodes,
   Subdivision) blockieren den Frame, wenn sie nicht rechtzeitig fertig werden.
2. **Granularität ist ungleich.** Manche Knoten sind trivial, andere (z. B. ein Remesh) dauern
   Sekunden. Ein Frame-Budget-Konzept existiert nicht systematisch.

Hier setzt Sculper Graph an (Dokument 03) — ohne die Semantik der Knoten zu verändern: gleiche
Ergebnisse, andere Ausführungsstrategie. Quelle:
[Depsgraph Design Overview (PDF)](https://wiki.blender.jp/images/2/24/Despgraph-DesignOverview-01.pdf).

### 2.4 GHOST und die Fensterschicht

GHOST (Generic Handy Operating System Toolkit) kapselt Win32/X11/Cocoa: Fenster, GL/Vulkan-Kontext,
Events, Tablets, NDOF. Für Windows ist `GHOST_SystemWin32` der Einstiegspunkt. Sculper behält
GHOST als Plattformschicht (es funktioniert und ist gut getestet) und ersetzt nur die
**Zeichen-** und **Speicher-**Schicht darüber.

## 3. Build-System und Build-Realität

- CMake + `make.bat` (Windows) als Wrapper; Visual Studio 2022 mit C++-Workload, Ninja empfohlen.
- Vorkompilierte Abhängigkeiten liegen in einem separaten `lib/win64_vc15`-Archiv (SVN), das über
  `make update` geholt wird. Dadurch ist der erste Build reproduzierbar, aber langsam
  (Größenordnung: 30–90 min je nach Maschine und Konfiguration — *Annahme, wird in M1 gemessen*).
- Ausgabe ist ein portables Verzeichnis; `INSTALL`-Target kopiert DLLs und Daten.

Für Sculper relevante Konsequenzen:

1. **Eigene Dependency-Pipeline nötig.** Wir wollen keine SVN-Abhängigkeit; M1 baut die
   Drittanbieter-Bibliotheken selbst (vcpkg-ähnlich, gepinnt, gehasht) und hostet sie intern.
2. **Inkrementelle Builds sind der Produktivitätsfaktor.** PCH, Unity-Builds, `ccache`/`sccache`,
   Ninja, split DWARF. Ohne das ist ein 10-Personen-Team nicht wirtschaftlich.
3. **Reproduzierbarkeit + Signierung** (Authenticode, SmartScreen-Reputation) sind Release-Gates,
   nicht Nacharbeit — Windows-Nutzer:innen installieren keine unbekannte EXE ohne Warnung.

## 4. Wo die Performance auf schwacher Hardware verloren geht

Die folgenden Punkte sind **belegt** und bilden die Anforderungsliste für die Neu-Architektur.
Sie sind der Grund, warum ein reines Rebranding nicht genügt.

### 4.1 Shader-Kompilierung: der größte gefühlte Performance-Killer

Materialänderungen und Einstellungswechsel (Schatten, Raytracing) lösen Pipeline-Kompilierung aus.
Nutzerberichte: „3 Minuten Compile" für einen Shader, Ruckler bei jedem Node-Anschluss. Blender
hat in 4.2 mehrthreadige Kompilierung eingeführt und in 5.0 die **Vorab-Kompilierung von
Pipelines parallelisiert** sowie die Shader-Quellen vorverarbeitet — laut Release Notes
„Materialien kompilieren deutlich schneller, auf NVIDIA/Vulkan bis zu 4×".
Quellen: [5.0-Release-Notes](https://www.blender.org/download/releases/5-0/),
[EEVEE-Next-Feedback (DevTalk)](https://devtalk.blender.org/t/blender-4-2-eevee-next-feedback/31813?page=30).

**Sculper-Konsequenz:** PSO-Cache (on-disk, keyed auf GPU+Treiber+Feature-Set), Vorwärmen im
Hintergrund, garantierter Fallback-Shader in < 16 ms, „Compile-Progress"-UI statt Freeze.

### 4.2 EEVEE Next ist auf Low-End **langsamer** als sein Vorgänger

Dokumentierte Regressionen: 4.1 → 4.2 teils 2–3× langsamere Viewport-Raten, Szenen mit Volumes
drastisch langsamer; auf einem Intel-iMac „nicht mal der Default-Cube orbitierbar".
Quellen: [Issue #128253](https://projects.blender.org/blender/blender/issues/128253),
[Issue #162318 (Benchmark-Regression)](https://projects.blender.org/blender/blender/issues/162318).

**Konsequenz:** Ein eigener, absichtlich **einfacherer** Forward+-Pfad mit adaptiver Qualität ist
auf T0 nicht „weniger Qualität", sondern die Voraussetzung für Interaktivität. Qualität bleibt
über Presets bis hin zu Cycles verfügbar.

### 4.3 VRAM-Erschöpfung, besonders unter Vulkan

Vulkan ist eine Low-Level-API und kann — anders als OpenGL-Treiber — GPU-Speicher nicht
transparent in System-RAM auslagern. Blender hat deshalb Vulkan **nicht** zum Default in 5.0
gemacht und experimentiert mit Sparse Memory.
Quelle: [Phoronix: Blender 5.0 likely OpenGL by default](https://www.phoronix.com/news/Blender-5.0-Vulkan-OpenGL-RAM),
[Viewport-Meeting 2026-07-03](https://devtalk.blender.org/t/2026-07-03-project-updates-meeting/45488).

**Konsequenz:** Sculper RHI bekommt von Tag 1 einen **Residency-Manager** (Budget aus DXGI/
`VK_EXT_memory_budget`, Eviction nach System-RAM, Priorisierung). Das ist der wichtigste
strukturelle Vorteil gegenüber Blender auf 2-GB-Shared-Memory-Geräten.

### 4.4 Treiberstabilität auf Intel-iGPUs

Dokumentierte Fälle: EEVEE Next mit Intel Xe → 100 % GPU-Last, falsches Rendering, Crash beim
Wechsel in die Shading-Workspace. Quelle:
[Issue #113618](https://projects.blender.org/blender/blender/issues/113618).

**Konsequenz:** Treiber-Matrix-CI (Intel/AMD/NVIDIA × aktuell + LTS-Treiber), Safe-Mode-Renderer,
Feature-Detection mit automatischem Downgrade statt Absturz, Crash-Telemetrie (opt-in).

### 4.5 Weitere belegte Budget-Fresser

- **Overdraw/Bandbreite:** Ein Blender-Patch, der einfarbige Texturen durch RGBA ersetzte, kostete
  5–10 % Framezeit allein durch Bandbreite (340 → 700 MB pro Pass).
  Quelle: [Issue #114590](https://projects.blender.org/blender/blender/issues/114590).
- **Draw-Call-/Batch-Aufbau** skaliert mit Objektzahl; auf 4-Kern-CPUs mit Shared Memory ist der
  CPU-Teil oft der Bottleneck, nicht die GPU.
- **Startkosten:** Python-Import, Add-on-Registrierung, Shader-Cache-Miss, Datei-Scan.

## 5. Was Blender richtig macht (und was wir erben)

1. **Klare Schichtung mit API-Grenzen** — Voraussetzung für selektiven Austausch.
2. **DNA/RNA-Trennung** — persistente Daten vs. Reflexion; extrem langlebig (Dateien von 1990
   öffnen noch).
3. **Cycles unter Apache-2.0** — bewusst permissiv lizenziert, GPL-kompatibel, für uns ohne
   zusätzliche Lizenzpflichten nutzbar. Quelle: [blender.org/about/license](https://www.blender.org/about/license/).
4. **Render-Engine-Plugin-API** — Drittanbieter-Engines (V-Ray, Octane, LuxCore) integrieren über
   `bpy.types.RenderEngine`. Diese API zu erhalten, ist ein Ökosystem-Multiplikator.
5. **Performance-Kultur** — tägliche Benchmarks und GPU-Tests im Buildbot
   ([Daily Benchmarks Intel](https://builder.blender.org/download/daily/benchmarks/main-windows-intel/report.html));
   wir übernehmen die Methodik und erweitern sie um T0-Hardware.

## 6. Offene Forschungsfragen (bewusst dokumentiert)

| Frage | Warum offen | Klärung |
| --- | --- | --- |
| Exakte LOC-/Modulgröße der Basis | Keine belastbare öffentliche Zahl | `cloc` in M1, Ergebnis im Repo |
| Realer Anteil der Depsgraph-Zeit am Frame auf T0 | Nur mit Profiling messbar | M2-Perf-Lab, Tracy-Captures |
| Ob Meshlet-Cluster-LOD auf UHD 620 netto gewinnt | Compute-Overhead vs. Draw-Ersparnis | Prototyp in M5, Abbruchkriterium definiert |
| Vulkan vs. D3D12 auf Intel-Treibern | Treiberabhängig | A/B in M3 auf 3 Geräten |
| Ob ein Out-of-Process-Plugin-Host akzeptable Latenz hat | Nur empirisch | Spike in M7 (Ziel: < 2 ms pro Call, shared memory) |
