# 02 — Strategieoptionen & Entscheidung

Vier Wege führen zu „ein Blender-ähnliches Produkt namens Sculper". Dieses Dokument bewertet sie
gegeneinander, dokumentiert die Entscheidung und hält die Architektur-Entscheidungen (ADRs) fest,
die daraus folgen.

---

## 1. Die vier Optionen

### Option A — Reines Rebranding („Skin")
Blender forken, Namen/Logo/Theme/Splash/Doku ersetzen, ansonsten Upstream 1:1 folgen.
**Aufwand:** 2–3 Personenmonate. **Ergebnis:** vollständige Parität, aber keine
Performance-Verbesserung — die iGPU-Anforderung bleibt unerfüllt.

### Option B — Fork + gestufte Neu-Architektur (**empfohlen**)
Wie A, aber die Performance-kritischen Schichten werden über Adapter ersetzt: RHI, Scheduler,
Geometrie-Pipeline, Shading-Pfad, UI-Draw-Layer. Der Kompatibilitätskern bleibt unverändert.
**Aufwand:** 30–34 Monate, 8–10 FTE. **Ergebnis:** Parität + messbar bessere Performance + eigene
Marke/Architektur.

### Option C — Clean-Room-Nachbau mit Kompatibilitätsschicht
Neue Engine (Rust/C++), eigene Datenstrukturen, Importer/Exporter für `.blend` und eine
`bpy`-kompatible API-Fassade.
**Aufwand:** geschätzt > 150 Personenjahre bis zur Funktionsparität, dauerhaft rückläufig.
**Ergebnis:** echte Eigenarchitektur, aber „1:1 dieselben Funktionen" ist über Jahre unerreichbar;
jede Blender-Version entfernt sich weiter.

### Option D — Host/Embedding
Blender als Bibliothek einbetten (`bpy` + GHOST), eigene UI darum bauen.
**Aufwand:** 6–12 Monate für eine Nische. **Ergebnis:** eigene Oberfläche, aber kein vollwertiger
Editor: Undo, Kontextsystem, Workspaces, Edit-Mode-Interaktion hängen an Blenders UI-Schicht.
Für „komplett dieselben Funktionen" ungeeignet — als Testharness aber nützlich.

## 2. Bewertung

Kriterien gewichtet nach Produktziel (Gewicht in Klammern):

| Kriterium (Gewicht) | A Rebrand | **B Fork+Rearch** | C Clean-Room | D Embedding |
| --- | --- | --- | --- | --- |
| Funktionsparität „1:1" (30 %) | 5 | **5** | 1 | 2 |
| Plugin-/API-Parität (20 %) | 5 | **5** | 2 | 4 |
| Export-/Datei-Parität (15 %) | 5 | **5** | 2 | 4 |
| iGPU-Performance (20 %) | 1 | **4** | 5 | 2 |
| Zeit bis Marktfähigkeit (10 %) | 5 | **4** | 1 | 4 |
| Risiko/Wartbarkeit (5 %) | 4 | **3** | 1 | 2 |
| **Gewichtete Summe** | 4,25 | **4,60** | 2,10 | 2,75 |

B gewinnt nicht, weil es perfekt ist, sondern weil es als einziges **beide** Kernversprechen
gleichzeitig hält: Parität *und* Performance. Die Schwäche (Wartbarkeit, Drift) wird durch
Prozess beherrscht, nicht durch Hoffnung (siehe §4).

## 3. Entscheidung

> **ADR-001: Sculper wird als GPL-konformer Fork von Blender 5.2 LTS entwickelt, mit gestufter
> Neu-Architektur der Performance-Schichten.**

Daraus folgen fünf bindende Regeln:

1. **Kompatibilitätskern ist eingefroren.** `makesdna`, `makesrna`, Node-Systeme, Modifier,
   Operatoren, Exporter, Keymaps werden nicht „verbessert".
2. **Neue Schichten liegen hinter Adaptern.** Kein neuer Code ruft direkt in `gpu/`-Interna.
3. **Patch-Budget.** Maximal ~40 berührte Upstream-Dateien für Kern-Patches; alles andere sind
   neue Module.
4. **Upstream-Sync ist ein Release-Gate.** Vierteljährlich wird der aktuelle 5.2-LTS-Stand
   gemerged; ein Sync, der > 5 Personentage kostet, ist ein Architekturfehler und wird eskaliert.
5. **Parität ist testbar.** Jede Paritätseigenschaft hat einen automatisierten Test
   (Dokument 06). Kein Merge ohne grünes Paritäts-Gate.

## 4. Wie Drift beherrscht wird (der kritische Punkt jedes Forks)

Forks scheitern nicht an Technik, sondern an Merge-Kosten. Deshalb:

```
upstream/blender  ──── (5.2 LTS, read-only, git subtree) ────────────────┐
                                                                          │  quarterly merge
sculper/main  ◄──── compat-core (unverändert)  ◄────────────────────────────┘
                 ├── sculper/rhi/            (neu, kein Upstream-Patch)
                 ├── sculper/graph/          (neu)
                 ├── sculper/geometry/       (neu)
                 ├── sculper/shading/        (neu)
                 ├── sculper/shell/          (neu)
                 └── patches/000x-*.patch  (≤ 40 Dateien, jede mit Begründung + Test)
```

Mechanik:

- `vendor/blender/` als **git subtree** (nicht Submodule: Submodule brechen bei CI-Checkouts und
  erschweren Patches).
- Patch-Serie als `git format-patch`-Reihe unter `patches/`, jede Datei mit
  `SPDX-FileCopyrightText`, Begründung, Upstream-PR-Link (falls eingereicht) und Testverweis.
- **Auto-Rebase-CI:** Ein Job merged wöchentlich den neuesten 5.2-LTS-Tag auf einen
  `sync/next`-Branch und meldet Konflikte + Perf-/Paritäts-Deltas. Damit ist Drift ein
  wöchentliches Messergebnis, kein Quartals-Schock.
- **Upstream-first-Politik:** Jeder Fix, der nicht Sculper-spezifisch ist, geht zuerst als
  Blender-PR upstream. Was angenommen wird, verschwindet aus unserem Patch-Bestand.

## 5. Weitere Architektur-Entscheidungen (ADR-Kurzform)

| ID | Entscheidung | Begründung | Konsequenz / Preis |
| --- | --- | --- | --- |
| ADR-001 | Fork Blender 5.2 LTS | einzige Route zu Parität | GPL, Upstream-Pflege |
| ADR-002 | GPL-3.0-or-later für alles | Lizenz des Kerns | kein proprietärer Build |
| ADR-003 | Vulkan 1.3 als Primär-RHI, D3D12 sekundär, GL 4.3 als Fallback | Vulkan ist Upstream-Zielplattform; D3D12 für WARP-Fallback und Treiberbreite; GL für Altgeräte | 3 Backends pflegen — durch dünne RHI-Schnittstelle begrenzt |
| ADR-004 | Eigener Speicher-Residency-Manager mit CPU-RAM-Eviction | belegtes Hauptproblem auf iGPUs | zusätzliche Komplexität, explizite Locks nötig |
| ADR-005 | Cluster-LOD (meshlet-basiert) mit Hardware-Raster-Fallback | Draw-Calls/Dreiecksflut sind iGPU-Killer | Import-/Evaluierungsaufwand, Testkorpus nötig |
| ADR-006 | Forward+ statt Deferred als Standard | MSAA, Materialvielfalt, weniger Bandbreite auf iGPU | komplexere Beleuchtung im Shader |
| ADR-007 | FSR 1/2 als Default-Upscaler, XeSS/DLSS optional | FSR 1 ist MIT-lizenziert und läuft überall | Bildqualität < DLSS; Presets nötig |
| ADR-008 | UI als Retained-Mode-Display-Liste mit Damage-Rects | Idle-CPU ≈ 0, 120 Hz | Neubau der Draw-Pfade, Testaufwand |
| ADR-009 | Out-of-Process-Plugin-Bridge für native Erweiterungen | GPL erlaubt keine proprietären In-Process-Plugins | IPC-Latenz, Debugging |
| ADR-010 | Parität gegen **eine** Referenzversion, nicht „Blender" | anders nicht testbar | Versionsmatrix in Doku/CI |
| ADR-011 | Python 3.13 (Upstream-Stand) mit vorcompilierten Modulen | Startzeit; Parität | Toolchain-Bindung |
| ADR-012 | Tracy + eigene Telemetrie (opt-in) als Profiling-Standard | Vergleichbarkeit über Geräte | Datenschutz-Doku |
| ADR-013 | Produktname **Sculper** (löst den Arbeitstitel ab, Historie in `brand/brand.json`); alle abgeleiteten Identifier werden daraus generiert | Markenklarheit vor dem ersten Build: der Arbeitstitel war markenrechtlich vorbelastet, „Sculper" (sculpt + -er) ist eigenständig, kurz und in DE/EN aussprechbar | ein zusätzliches Werkzeug + CI-Gate; Umbenennung dokumentiert in Dokument 11 |
| ADR-014 | Name, Theme und Build-Konfiguration sind **Daten**, keine Literale | Rebranding bleibt ein Ein-Datei-Vorgang; Drift ist maschinell erkennbar | Code-Generierung (`tools/theme`, `tools/build`, `tools/rebrand`) muss gepflegt werden |

## 6. Was ausdrücklich **nicht** gemacht wird

- **Kein „Aufräumen" des Kerns.** Verlockend, aber jeder Refactor dort ist Paritätsverlust.
- **Keine neue Dateiformat-Version.** Wir schreiben `.blend` im Upstream-Format; eigene
  Metadaten nur in dafür vorgesehenen Custom-Properties.
- **Kein Fork der Python-API-Semantik.** Neue Sculper-Funktionen kommen als *zusätzliche*
  Namespaces (`sculper.*`), nie als Änderung bestehender `bpy`-Semantik.
- **Kein „schnellerer Cycles" als Marketingziel.** Cycles wird unverändert übernommen; die
  Performance-Arbeit gilt dem interaktiven Pfad.

## 7. Abbruch- und Umkehrkriterien

Ein Strategiewechsel ist gerechtfertigt, wenn nach M3:

- die RHI-Ersetzung < 10 % Framezeitgewinn auf T0 bringt **und** der Patch-Aufwand > 15 % der
  Entwicklungszeit frisst → Rückfall auf Option A + Investition in Upstream-Performance-PRs
  (dann ist Sculper primär eine Distribution mit eigenem Theme, was legitim und nützlich ist).
- die Upstream-Syncs mehr als 10 Personentage pro Quartal kosten → Option A.
- ein Gericht/Anwalt die Fork-Nutzung oder das Logo beanstandet → Umbenennung/Neugestaltung
  (Gate G1 prüft das vorher).
