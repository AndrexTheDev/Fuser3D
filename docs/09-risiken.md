# 09 — Risikoregister

Bewertung: Wahrscheinlichkeit (W) und Auswirkung (A) je 1–5. Risikowert = W × A.
Ab 12: Maßnahme ist Pflicht vor dem nächsten Meilenstein. Register wird monatlich überprüft.

| ID | Risiko | W | A | RW | Frühwarnindikator | Gegenmaßnahme |
| --- | --- | --- | --- | --- | --- | --- |
| R1 | **Upstream-Drift**: Syncs werden teuer, wir verlieren Blender-Fixes | 4 | 5 | 20 | Sync > 5 PT/Quartal; Patch-Dateien > 40 | Patch-Budget als Gate, Adapter-Schicht, wöchentliche Auto-Rebase-CI, Upstream-first-Politik |
| R2 | **GPL verhindert Geschäftsmodell** | 3 | 4 | 12 | Partner fordern Closed-Source-Integration | Out-of-Process-Bridge, Service-Geschäft, Erwartungen in Doku klarstellen |
| R3 | **Markenkollision „Sculper"** | 3 | 4 | 12 | Recherche in G1 | Alternativnamen vorbereiten, Domain früh sichern, G1 vor M1 |
| R4 | **Logo zu nah am Blender-Logo** | 2 | 4 | 8 | Anwaltsbewertung | Eigenständige Silhouette, kein Orange/Blau, Vektor-Neuzeichnung, Dokumentation |
| R5 | **iGPU-Performance-Ziel wird verfehlt** | 3 | 5 | 15 | M3-Exit nicht erreicht | Früh prototypisieren (M3), Abbruchkriterium in Dok. 02 §7, Fallback: Option A + Upstream-PRs |
| R6 | **Treiberinstabilität (Intel/AMD)** | 4 | 3 | 12 | Crashes im Soak-Test | Treiber-Matrix-CI, Safe-Mode-Renderer, Feature-Downgrade, Crash-Telemetrie |
| R7 | **Paritätsverlust durch „Verbesserungen"** | 4 | 5 | 20 | Rote Paritätstests, Add-on-Bugs | Kontrakt als Build-Gate, Review-Regel „Kern ist eingefroren", ADR-Pflicht |
| R8 | **Team-Knowledge zu Blender-Interna** | 4 | 3 | 12 | Onboarding > 8 Wochen | Pairing, interne Doku, Upstream-Community-Einbindung, 1 erfahrener Blender-Contributor |
| R9 | **Build-/Release-Komplexität (Windows)** | 3 | 3 | 9 | Buildzeit > 90 min, flaky CI | sccache/Ninja/PCH, gepinnte Deps, reproduzierbare VM-Images |
| R10 | **Erwartungsmanagement Community** („1:1 sofort") | 4 | 3 | 12 | Feature-Requests nach Blender-Neuheiten | Klare Versionierungsaussage, Roadmap-Doku, „Parität = Invariante" kommunizieren |
| R11 | **Rechtliche Unsicherheit bei KI-generierten Assets** | 3 | 2 | 6 | — | Konzept vs. finales Asset trennen, Vektor-Neuzeichnung, Provenance |
| R12 | **Finanzierung reicht nicht bis 1.0** | 3 | 4 | 12 | M3-Exit verspätet | Abgespeckte Variante (M0–M3) als eigenständig lieferbares Produkt planen |
| R13 | **Performance-Regressionen unbemerkt** | 3 | 4 | 12 | Nachtlauf-Ausreißer ohne Ticket | Budgets als CI-Gate, p95, feste Hardware, Baseline-Tabelle im PR |
| R14 | **Sicherheitslücken in Datei-Parsern** | 2 | 5 | 10 | Fuzzing-Findings | Fuzzing der Importer, ASAN-Builds, schnelle Patch-Kette via Upstream-Sync |
| R15 | **Scope Creep** (eigene Features vor Parität) | 4 | 4 | 16 | Backlog voller „nice to have" | Regel: erst Parität + Performance, neue Features nur additiv (`sculper.*`) nach 1.0 |

## Die drei Risiken, die das Projekt wirklich töten können

**R1 (Drift), R7 (Paritätsverlust), R5 (Performance-Ziel verfehlt).**

Alle drei sind **Prozessrisiken**, keine Technikrisiken. Deshalb sind die Gegenmaßnahmen
automatisiert (CI-Gates) und nicht „wir achten darauf":

- R1 → wöchentlicher Auto-Rebase mit Bericht; Patch-Budget als numerisches Limit.
- R7 → Paritätstests brechen den Build; kein „gelb, wir mergen trotzdem".
- R5 → Budgets sind maschinenlesbar (`bench/budgets.yaml`); M3 hat ein hartes Abbruchkriterium.

## Eskalationsregeln

1. Ein rotes Gate wird **nicht** durchgewinkt. Ausnahme nur mit ADR + Ticket + Zeitplan.
2. Jede Ausnahme wird im Register als eigenes Risiko geführt (keine stillen Ausnahmen).
3. Ein Sync, der das Patch-Budget verletzt, stoppt Feature-Arbeit, bis die Architektur
   korrigiert ist.
