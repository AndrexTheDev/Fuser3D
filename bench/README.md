# Benchmark-Harness

Alles, was Performance behauptet, wird hier gemessen. `budgets.yaml` ist der Vertrag,
dieses Verzeichnis die Umsetzung.

## Struktur

```
bench/
  budgets.yaml              # SLOs (Quelle der Wahrheit, im Repo)            [existiert]
  check_budgets.py          # Vergleich Ist/Soll -> Exit-Code fuer CI          [existiert]
  scenes/                   # Szenen-Korpus (extern, nie im Git-Ballast)       [M2]
  baseline/<tier>/*.json    # Referenzwerte pro Tier und Szene, eingecheckt    [M3]
  results/                  # Messlaeufe (ignoriert)                          [M3]
  run_bench.py              # Orchestrierung: Szenen x Tier x Wiederholungen  [M2, siehe unten]
```

Was **heute** schon läuft, ist der Vertrag: `check_budgets.py` validiert `budgets.yaml` bei jedem
Push und vergleicht Messergebnisse gegen ihn. Was noch fehlt, ist der Erzeuger der Messungen —
`run_bench.py` orchestriert die Anwendung, und die Anwendung gibt es noch nicht. Ein
`run_bench.py` ohne Anwendung wäre ein Skript, das Zahlen erfindet.

## Aufruf

```bash
# Vertrag pruefen (CI, braucht keine Hardware, keine Abhaengigkeiten)
python3 bench/check_budgets.py --check

# Alle Budgets als Tabelle
python3 bench/check_budgets.py --report

# Messergebnis gegen den Vertrag pruefen
python3 bench/check_budgets.py --results bench/results/t0.json
python3 bench/check_budgets.py --results bench/results/t0.json --baseline bench/baseline/T0/nightly.json
python3 bench/check_budgets.py --results bench/results/t0.json --strict   # "ueber Ziel" = Fehler
```

Geplant fuer M2, sobald die Anwendung laeuft:

```bash
sculper --background --bench bench/scenes/grid_1m.blend --frames 600 --out bench/results/t0.json
python bench/run_bench.py --tier T0 --repeats 3
```

## Was `check_budgets.py` entscheidet

| Lage der Messung | Ausgabe | Exit |
|---|---|---|
| `<= budget` | `ok` | 0 |
| `> budget`, `<= ceiling` | `WARN` | 0, mit `--strict` 1 |
| `> ceiling` | `FAIL` | 1 |
| Regression gegen `--baseline` ueber `tolerance_pct` | `FAIL` | 1 |
| Metrik im Ergebnis nicht enthalten | `----` (nicht gemessen) | 0 |
| Ergebnis nennt Tier/Szene ohne Budget | Fehler | 2 |

Ein fehlender Messwert ist **kein** bestandener Test: er wird als „nicht gemessen" ausgewiesen,
damit ein unvollstaendiger Lauf nicht als gruen durchgeht.

`tolerance_pct: 0` heisst „keine Regression erlaubt" und steht genau bei den Metriken, bei denen
eine Verschlechterung ein Defekt ist (VRAM-Residenz, Allokationen im Hot Path). `budget: 0` ist
ein gueltiges Ziel — „null Allokationen pro Frame" ist die staerkste Aussage, die ein Budget
treffen kann; der `ceiling` erlaubt trotzdem einen kleinen Spielraum.

## Warum ein eigener YAML-Parser

Die CI-Gates laufen mit dem System-Interpreter, und der hat kein PyYAML. Statt eine Abhaengigkeit
nachzuziehen, parst `tools/bench/yaml_subset.py` genau die Teilmenge, die `budgets.yaml` benutzt
(Abbildungen, Listen, Flow-Collections, Kommentare) und **lehnt alles andere ab**, statt es zu
raten. `tools/bench/test_check_budgets.py` vergleicht das Ergebnis mit PyYAML aus der
Toolchain-Venv — beide Parser muessen auf der echten Datei dasselbe liefern.

Dieser Test hat beim ersten Lauf sofort einen Fehler in dieser Datei gefunden:
`shading_heavy:{ ... }` ohne Leerzeichen nach dem Doppelpunkt. PyYAML verweigert diese Zeile,
ein nachsichtiger Parser liest sie. Genau deshalb steht der Vergleich im Test.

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
