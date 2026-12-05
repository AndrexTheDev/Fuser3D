# Typen

`mypy` über `tools/` — als Gate, nicht als Empfehlung.

```bash
python3 tools/quality/mypy_gate.py --check      # was CI fährt: Exit 1 nur bei Regressionen
python3 tools/quality/mypy_gate.py --summary    # Fehler je Datei, absteigend
python3 tools/quality/mypy_gate.py --write      # Baseline nach einer Verbesserung neu einfrieren
python3 tools/quality/mypy_gate.py --tight      # auch eine zu lockere Baseline ist rot
```

## Warum ein Gate und nicht „einmal grün machen"

Der erste Lauf über `tools/` fand **328 Fehler in 33 Dateien**. Alles in einem Commit zu reparieren
wäre ein Diff gewesen, den niemand liest — und ein Check, der rot startet, ist ein Check, den alle
ignorieren. Also zwei Klassen mit unterschiedlicher Regel:

| Klasse | Regel |
| --- | --- |
| **Produktionsmodule** (alles unter `tools/`, dessen Dateiname nicht mit `test_` beginnt) | müssen bei **0** Fehlern stehen. Kein Budget, keine Ausnahme. |
| **Testmodule** | dürfen Schulden tragen, aber nur die in `mypy_baseline.json` eingefrorene Menge. Weniger ist immer erlaubt, mehr ist rot. |

Beide stehen heute bei null: 328 → 0, mit derselben Baseline-Datei als Sicherung für den nächsten
bewussten Aufschub (ein Stub, der lügt; ein Modul, das noch nicht typisierbar ist). Der Unterschied
zu `# type: ignore` ist, dass ein Eintrag in der Baseline eine Zahl und ein Datum hat und bei
`--tight` als „zu locker" auffällt.

`--write` friert **nur** Test-Schulden ein. Ein Fehler in einem Produktionsmodul lässt `--write`
mit Exit 1 enden — ein grüner Stand lässt sich nicht in eine Datei schreiben.

## Was die 328 waren — und was die Muster sind

Davon 27 im Produktionscode und 301 in Tests. Die Muster wiederholen sich, deshalb stehen sie hier:

* **`cls.x` aus `setUpClass`** (254 Fehler, fast alle `attr-defined`). Die Attribute werden erst zur
  Laufzeit gesetzt; mypy sieht nur die Klasse. Fix: im Klassenkörper deklarieren —
  `image: ClassVar[bytes]`, `fields: ClassVar[dict[str, dict]]`. Das ist keine Beschwichtigung,
  sondern die fehlende Information: der Typ steht jetzt dort, wo ein Leser ihn sucht.
* **`Optional`-Werte, die der Test schon prüft** (`union-attr`, `index`, `arg-type`).
  `assertIsNotNone(state)` sagt mypy nichts, `assert state is not None` schon — also beides, in
  dieser Reihenfolge: die Zusicherung für den Leser und die Verengung für den Prüfer.
* **`except … as error` und danach `error` benutzen** (PEP 3110 löscht den Namen am Blockende).
  Anderer Name, oder die Meldung im `except`-Block in eine Zeichenkette verwandeln.
* **`os.environ` ist `_Environ`, nicht `dict`.** Parameter als `Mapping[str, str]` typisieren.
* **`ElementTree.getroot()` ist `Element | None`, `Element.find()` auch.** Nach dem `getroot()`
  einmal prüfen (oder den Rückgabetyp von `load_manifest` als `ElementTree[Element[str]]`
  deklarieren), und den wiederholten `find(...)`-Aufruf in einen Helfer mit `assert`.
* **Ein Name, der zwei Typen trägt** (`tmp` einmal `Path`, einmal `str`; `match` einmal
  `Match[str]`, einmal `Match[str] | None`) — eigener Name pro Verwendung.
* **Ein `all(...)` um einen Generator statt um die Bedingung**: `all(x) for x in xs` ist immer wahr.
  Das war ein echter Testfehler, den erst der Typchecker zeigte.

## Wo der Gate läuft

CI fährt ihn im `provenance`-Job (der einzige, der Pakete installiert), als eigenen Schritt mit
`--summary`, und die Suite `tools/quality` läuft in der Selbsttest-Matrix mit. Die Live-Tests dort
rufen `mypy` wirklich auf und verlangen Schweigen; ohne installiertes `mypy` werden sie
übersprungen statt rot zu werden — die Aussage „nichts gefunden" braucht einen Lauf, nicht einen
Import.
