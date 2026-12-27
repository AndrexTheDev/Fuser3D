# Sculper core (`sculper/`)

Produktunabhängiger Kern, der **ohne** den Blender-Upstream-Baum baut und getestet wird.
Hier liegt zuerst das, was über „läuft auf meinem Laptop" entscheidet: der Adaptive Quality
Governor.

| Pfad | Inhalt |
| --- | --- |
| `core/quality_governor.h/.cc` | Regelkreis, der die Viewport-Qualität im Frame-Budget hält |
| `tests/test_quality_governor.cc` | 99 Checks: Leiter-Invarianten, Hysterese, Cooldowns, Budget, VRAM-Vorrang, Determinismus |
| `tests/governor_sim.cc` | Szenario-Simulation mit Gate (schlägt fehl, wenn der Regler pumpt) |
| `tests/Makefile` | Schnellpfad ohne CMake |
| `CMakeLists.txt` | Standalone-CMake-Projekt (CTest) |

## Bauen und testen

```bash
make -C sculper/tests test      # Unit-Tests (g++ >= 12, kein CMake nötig)
make -C sculper/tests sim       # Simulation + Gate, druckt die Szenario-Tabelle
# oder
cmake -S sculper -B build-core && cmake --build build-core && ctest --test-dir build-core
```

## Design in einem Satz

Sechs kohärente Qualitätsstufen statt fünf unabhängiger Regler, Rohwert-Zähler gegen Spikes,
asymmetrische Cooldowns (500 ms runter, 2500 ms hoch), ein Änderungsbudget von 4 pro 10 s und
ein harter VRAM-Vorrang — der Viewport wird adaptiv, das **Ergebnis** nie.

Begründung, Tabellen und Messwerte: [`docs/04-performance-playbook.md`](../docs/04-performance-playbook.md) §4.
