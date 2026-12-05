# Blenders Python-Testsuite — der Teil, der ohne die Anwendung läuft

M2 verlangt „Blenders Python-Testsuite im CI". Die Suite ist ein Verzeichnis von Skripten, die
die **Anwendung** erwarten: die meisten brauchen ein Fenster, eine GPU, einen Testdaten-Baum
oder den CMake-Runner, der ihnen `--testdir` übergibt. Alle davon gegen ein `bpy`-Modul laufen
zu lassen wäre grün für nichts.

Deshalb ist die eigentliche Datei der **`manifest.json`**: welche Upstream-Datei, gepinnt auf
*einen* Git-Blob, mit welcher Erwartung — und für alles, was nicht läuft, **warum**. Ein Skip
mit Begründung ist ein Befund; eine Suite, die stillschweigend nicht läuft, ist keiner.

```sh
python3 tests/python/fetch.py                              # gepinnte Blobs in .cache/blender-tests
.toolchain/python313/bin/python3.13 tests/python/run.py    # das Gate
python3 tests/python/fetch.py --verify                     # Cache prüfen, ohne Netz
```

Der Download läuft über die öffentliche GitHub-API (kein `gh` nötig: ein CI-Runner hat keine
angemeldete CLI, und 23 Dateien passen in die 60 Anfragen pro Stunde). Ein `GITHUB_TOKEN` im
Environment hebt das Limit, wenn es da ist.

## Der Pin

`upstream.commit` ist der Commit des Tags **v5.2.5** (`5f2fd03c…`), und jede Datei trägt den
Git-Blob-Hash ihres Inhalts: `sha1("blob <len>\0" + bytes)` — dieselbe Identität, die `git
hash-object` liefert, geprüft in `test_manifest.BlobHashTest`. Damit braucht es keinen
erfundenen zweiten Hash, und eine Proxy-Zeile, die Zeilenenden „normalisiert", fällt sofort auf,
statt später als rätselhafter Testfehler.

## Die fünf Klassen

| Klasse | Bedeutung | Prüfung |
| --- | --- | --- |
| `passes` | Exit 0, und die Ausgabe behauptet nichts anderes | gemessen |
| `reports` | Exit 0, aber die Datei meldet selbst Probleme — **mit dem exakten Marker** als Baseline | gemessen |
| `fails` | Exit ≠ 0, mit einem Grund, den das Manifest nennt | gemessen |
| `environment` | nicht die Schuld der Datei: dieser Interpreter hat ein Modul nicht | übergangen, im CI gemessen |
| `needs-harness` | wird **nie** gestartet: braucht `--testdir`/`--src-testdir`/`--oiiotool` und den Blender-Quellbaum | deklariert |

Was das Ergebnis konkret heißt (Stand heute, 18 Dateien):

- **9 × `passes`** — `bl_pyapi_prop`, `bl_pyapi_prop_array`, `bl_pyapi_text`, `bl_rna_accessors`,
  `bl_rna_paths`, `bl_id_management`, `bl_keymap_validate`, `bl_keymap_completeness`,
  `bl_pyapi_bpy_utils_units`.
- **1 × `reports`: `bl_rna_defaults` mit „Error (total): 285"** — und das ist der interessanteste
  Befund des ganzen Verzeichnisses. Blenders eigener Test meldet auf dem **Referenz-Build
  selbst** 285 Abweichungen: 50 × `session_uid` (Laufzeitfeld, erwartet 0), 49 × `id_type`
  (die Tabelle unterstellt jedem ID-Typ den Enum von `Action`), und der Rest veraltete
  Erwartungen wie `CurveMapping.clip_max_x` = 1.0 gegen 0.0 in der Tabelle. Wer Upstream-Tests
  als Gate behandelt, ohne sie zu lesen, jagt 285 Gespenster. Die Zahl ist als Baseline
  festgeschrieben: 286 heißt, dass sich die Defaults geändert haben.
- **1 × `fails`: `rna_array`** — braucht `bpy.data.test`, einen Datenblock, den es in 5.2 nicht
  mehr gibt. Die Datei ist für ein älteres RNA-Array-Layout geschrieben und lief nie auf 5.x.
- **1 × `environment`** — `bl_load_addons` scheitert hier an `ui_translate`, das `_ctypes`
  braucht; der CI-Läufer hat es und die Datei läuft dort durch (gemessen, nicht gehofft).
- **6 × `needs-harness`** — `bl_global_undo`, `io_gltf_export_test`, `bl_imbuf_load`,
  `bl_blendfile_header`, `bl_rna_manual_reference` und `bl_bundled_modules`. Die letzte ist die
  lehrreichste: sie importiert die *mitgelieferte Python-Distribution* (bz2, ssl, certifi,
  fastjsonschema, docutils, `pxr`, MaterialX, OpenImageIO). Ein `bpy`-Wheel ist ein anderes
  Bündel — es bringt numpy, requests und cattrs mit, aber keine VFX-Module. Das ist kein Fehler
  der Datei und keiner des Forks, sondern eine andere Frage.

## Was der Harness nachbaut — und warum das keine Bequemlichkeit ist

Blenders `--python`-Runner tut drei Dinge, bevor eine Testdatei ihre erste Zeile sieht; ein
`bpy` als Bibliothek tut keines davon (`run_test.py` holt alle drei nach):

1. `bpy` importieren.
2. `scripts/modules` auf `sys.path` legen — dort liegen `bpy_types`, `bl_keymap_utils`,
   `_bpy_path`. Ohne das scheitert `bl_keymap_completeness` mit
   `ModuleNotFoundError: bl_keymap_utils`, und man hält einen Build für kaputt, der es nicht ist.
3. `bpy` im Namensraum des Skripts lassen — die Upstream-Datei `rna_array` benutzt
   `bpy.data.test` **ohne Import**.

Ein Prozess pro Datei: diese Tests legen Datenblöcke an und löschen sie, speichern Dateien und
registrieren Operatoren. Ein gemeinsamer Interpreter würde jedes Ergebnis von den Dateien
davor abhängig machen.

## Eine neue Datei aufnehmen

1. Blob-Hash holen: `gh api repos/blender/blender/contents/tests/python/<datei>?ref=<commit>`.
2. Eintrag mit `path`, `kind`, `blob`, `bytes`, `covers` und — nach dem ersten Lauf —
   `expect` in `manifest.json` schreiben.
3. `fetch.py`, dann `run.py`: stimmt die Klasse nicht, ist entweder die Erwartung falsch oder
   der Build hat sich geändert. Beides will gesehen werden, keines darf stillschweigend
   verschwinden.
