# Benchmark-Harness

Alles, was Performance behauptet, wird hier gemessen. `budgets.yaml` ist der Vertrag,
dieses Verzeichnis die Umsetzung.

## Struktur (Zielzustand M2)

```
bench/
  budgets.yaml              # SLOs (Quelle der Wahrheit, im Repo)
  scenes/                   # Szenen-Korpus (git-lfs oder extern, nie im Git-Ballast)
    default.blend
    grid_1m.blend
    city_5m.blend
    textures_4k.blend
    sculpt_1m.blend
    shading_heavy.blend
    anim_rig.blend
    io_100mb.blend
  baseline/<tier>/*.json    # Referenzwerte pro Tier und Szene, eingecheckt
  results/                  # Messlaeufe (ignoriert)
  run_bench.py              # Orchestrierung: Szenen x Tier x Wiederholungen
  check_budgets.py          # Vergleich Ist/Soll -> Exit-Code fuer CI
```

## Aufruf (geplant, M2)

```bash
# Einzelszene, direkt in der Anwendung
fuser3d --background --bench bench/scenes/grid_1m.blend --frames 600 --out bench/results/t0.json

# Kompletter Lauf fuer ein Tier, 3 Wiederholungen, Median + p95
python bench/run_bench.py --tier T0 --repeats 3

# CI-Gate: Ist gegen budgets.yaml pruefen
python bench/check_budgets.py --results bench/results/t0.json --budgets bench/budgets.yaml
```

## Messregeln

1. Release-Build, VSync aus, Netzbetrieb, definiertes Energieprofil, Gerät kalt (< 40 °C Start).
2. Drei Läufe; berichtet werden **Median und p95** — nie nur der Mittelwert.
3. Frame-Zeit wird über GPU-Timestamps **und** CPU-Frame-Marker erfasst; die Differenz ist
   Diagnoseinformation, nicht Rundungsfehler.
4. Jede Messung speichert Metadaten: Build-Hash, GPU, Treiberversion, OS-Build, Raumtemperatur.
5. Ausreißer werden erklärt (Thermik, Hintergrundprozess) oder der Lauf wird wiederholt —
   niemals stillschweigend verworfen.

## Was ein Ergebnis enthält

```json
{
  "tier": "T0",
  "scene": "grid_1m",
  "build": "0.2.0+git.abc1234",
  "gpu": "Intel Iris Xe (96EU)",
  "driver": "31.0.101.5333",
  "samples": 3,
  "frame_ms": { "p50": 15.1, "p95": 16.4, "max": 21.9 },
  "counters": { "draw_calls": 41, "tris_submitted": 1048576, "vram_mb": 612,
                "pso_hits": 37, "pso_misses": 0, "evictions": 0,
                "heap_allocations_per_frame": 0 },
  "verdict": "PASS"
}
```

## Szenen-Korpus: Regeln

- Jede Szene hat **eine** Aussage (siehe `budgets.yaml`, Feld `scenes`). Keine „Alles-Szenen".
- Szenen werden versioniert; Änderungen an einer Szene invalidieren ihre Baseline und müssen
  im PR begründet werden.
- Große Szenen liegen nicht im Git, sondern in einem gepinnten Objektspeicher mit Hash-Prüfung.
- Der Korpus enthält bewusst **keine** Assets mit unklarer Lizenz (nur eigene/generierte oder
  CC0).
