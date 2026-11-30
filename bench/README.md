# Benchmark-Harness

Alles, was Performance behauptet, wird hier gemessen. `budgets.yaml` ist der Vertrag,
dieses Verzeichnis die Umsetzung.

## Struktur

```
bench/
  budgets.yaml              # SLOs (Quelle der Wahrheit, im Repo)            [existiert]
  check_budgets.py          # Vergleich Ist/Soll -> Exit-Code fuer CI          [existiert]
  run_bench.py              # Orchestrierung: Szenen x Wiederholungen          [existiert]
  scenes/                   # Szenen-Korpus (extern, nie im Git-Ballast)       [M2]
  baseline/<tier>/*.json    # Referenzwerte pro Tier und Szene, eingecheckt    [M3]
  results/                  # Messlaeufe (ignoriert)                          [M3]
```

Beide Werkzeuge existieren und sind getestet; offen sind die **Szenen** (M2) und die
**Baselines** (M3). `run_bench.py` startet ein beliebiges Programm, das das unten beschriebene
Frame-Protokoll spricht — die Testsuite tut das mit einem Stub, weil Aggregation, Absturz-
behandlung und Übergabe an das Gate genau die Teile sind, die stimmen müssen, **bevor** etwas
gemessen wird. Die Anwendung selbst implementiert das Protokoll in M2; das ist ein Tagesauftrag,
kein Umbau.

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

Kompletter Lauf samt Urteil (die Anwendung implementiert das Frame-Protokoll, s. u.):

```bash
python bench/run_bench.py \
    --app "build/sculper --background --bench {scene} --frames {frames}" \
    --tier T0 --repeats 3 --out bench/results --check
```

`--scenes` weglassen heißt: alle Szenen, die `budgets.yaml` für dieses Tier nennt. `--check`
urteilt jede erzeugte Datei sofort gegen den Vertrag; Exit 1, sobald ein Budget reisst.

## Frame-Protokoll (was die Anwendung ausgeben muss)

Eine JSON-Zeile pro Frame auf stdout, optional eine Manifest-Zeile:

```json
{"build": "0.2.0+git.abc1234", "gpu": "Intel Iris Xe", "driver": "31.0.101.5333"}
{"frame": 0, "frame_ms": 16.2, "counters": {"draw_calls": 41}}
{"frame": 1, "frame_ms": 15.9, "counters": {"draw_calls": 41}}
```

- `frame_ms` ist Pflicht, positiv, in Millisekunden. `frame` dient der Lücken-/Duplikaterkennung.
- `counters` sind optional und werden als **Maximum** aggregiert — die Frage lautet „schlimmster
  Frame“, nicht „durchschnittlicher Frame“.
- Zeilen mit `#` und Leerzeilen werden ignoriert, Logausgaben stören also nicht.
- Exit-Code ≠ 0 verwirft die ganze Wiederholung: ein abgestürzter Lauf ist kein langsamer Lauf.
- Fehlende Manifest-Felder werden als `unknown` geschrieben — ein Ergebnis behauptet nie mehr,
  als gemessen wurde.

## Aggregation

Pro Wiederholung p50/p95/max (Nearest-Rank, keine Interpolation: der berichtete Wert ist immer
ein Frame, der wirklich stattgefunden hat). Berichtet wird die Wiederholung mit dem **medianen
p95**; alle Wiederholungen stehen unter `runs`, damit die Streuung sichtbar bleibt statt
weggemittelt zu werden.

## Was `check_budgets.py` entscheidet

| Lage der Messung | Ausgabe | Exit |
|---|---|---|
| `<= budget` | `ok` | 0 |
| `> budget`, `<= ceiling` | `WARN` | 0, mit `--strict` 1 |
| `> ceiling` | `FAIL` | 1 |
| Regression gegen `--baseline` über `tolerance_pct` | `FAIL` | 1 |
| Metrik im Ergebnis nicht enthalten | `----` (nicht gemessen) | 0 |
| Ergebnis nennt Tier/Szene ohne Budget | Fehler | 2 |

Ein fehlender Messwert ist **kein** bestandener Test: er wird als „nicht gemessen“ ausgewiesen,
damit ein unvollständiger Lauf nicht als grün durchgeht.

`tolerance_pct: 0` heißt „keine Regression erlaubt“ und steht genau bei den Metriken, bei denen
eine Verschlechterung ein Defekt ist (VRAM-Residenz, Allokationen im Hot Path). `budget: 0` ist
ein gültiges Ziel — „null Allokationen pro Frame“ ist die stärkste Aussage, die ein Budget
treffen kann; der `ceiling` erlaubt trotzdem einen kleinen Spielraum.

## Warum ein eigener YAML-Parser

Die CI-Gates laufen mit dem System-Interpreter, und der hat kein PyYAML. Statt eine Abhängigkeit
nachzuziehen, parst `tools/bench/yaml_subset.py` genau die Teilmenge, die `budgets.yaml` benutzt
(Abbildungen, Listen, Flow-Collections, Kommentare) und **lehnt alles andere ab**, statt es zu
raten. `tools/bench/test_check_budgets.py` vergleicht das Ergebnis mit PyYAML aus der
Toolchain-Venv — beide Parser müssen auf der echten Datei dasselbe liefern.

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
  "frames_per_sample": 600,
  "counters": { "draw_calls": 41, "tris_submitted": 1048576, "vram_mb": 612,
                "pso_hits": 37, "pso_misses": 0, "evictions": 0,
                "heap_allocations_per_frame": 0 },
  "runs": [ { "p50": 15.1, "p95": 16.4, "max": 21.9, "frames": 600 }, "..." ]
}
```

Das Urteil (`PASS`/`WARN`/`FAIL`) steht bewusst **nicht** in der Datei: es ist das Ergebnis der
Prüfung gegen den Vertrag und wird von `check_budgets.py` berechnet. Eine gespeicherte
Selbstbewertung veraltet, sobald sich ein Budget ändert.

## Szenen-Korpus: Regeln

- Jede Szene hat **eine** Aussage (siehe `budgets.yaml`, Feld `scenes`). Keine „Alles-Szenen“.
- Szenen werden versioniert; Änderungen an einer Szene invalidieren ihre Baseline und müssen
  im PR begründet werden.
- Große Szenen liegen nicht im Git, sondern in einem gepinnten Objektspeicher mit Hash-Prüfung.
- Der Korpus enthält bewusst **keine** Assets mit unklarer Lizenz (nur eigene/generierte oder
  CC0).
