# Add-on-Korpus — die Kompatibilität, die man messen kann

Sculper 0.x behauptet, dass die Add-ons, die Menschen schon installiert haben, weiter laufen.
Entweder wird das gemessen oder es ist Werbung. Hier wird es gemessen: **40 echte Add-ons**,
gepinnt, in einem echten `bpy` derselben Version, die das Projekt verfolgt.

| Was | Wie viele | Woher |
| --- | --- | --- |
| mitgelieferte Add-ons | 13 | `scripts/addons_core` des `bpy==5.2.5`-Wheels — nichts herunterzuladen |
| Dritt-Add-ons | 27 | GitHub-Repository, auf **einen Commit** und die **sha256 des Tarballs** gepinnt |

Ein Branch-Name ist kein Pin: ein Korpus, der sich still ändert, während die Korpusdatei
gleich bleibt, ist kein Beweis. Deshalb steht in jedem Dritt-Eintrag ein 40-stelliger Commit
und ein 64-stelliger Hash, und `fetch.py` prüft den Hash bei **jedem** Lauf — auch bei einem
Treffer im Cache. Genau eine gecachte Datei ist die, die zwischen zwei Läufen desselben Gates
auseinanderläuft.

## Die vier Klassen

`expect` in `corpus.json` ist eine Behauptung über einen gepinnten Commit. `run.py` ist das
Einzige, was ihr widersprechen darf — und dann ist der Job rot.

| Klasse | Bedeutung |
| --- | --- |
| `registers` | `addon_utils.enable()` **und** `disable()` laufen ohne Ausnahme durch |
| `partial` | das Add-on lädt, aber in `enable()`/`disable()` fliegt etwas (Grund Pflicht) |
| `known-failure` | der Commit lädt auf dieser Blender-Version gar nicht (Grund Pflicht) |
| `environment` | **nicht** als Erwartung erlaubt — der Messplatz fehlt etwas, das Add-on wird übersprungen |

Ein Korpus, in dem alles `registers` sagt, kann „die API ist intakt" nicht von „das Gate
schaut nicht hin" unterscheiden. Deshalb stehen die dokumentierten Ausnahmen drin, mit Grund:

- **`bgl` entfernt** (Sprytile, Power Sequencer) — die 2.8x-Zeichen-API ist seit Blender 4.0 weg.
- **Paket fehlt** (PCB2Blender → `error_helper`, PSK/PSA → `psk_psa_py`, import_3dm → `rhino3dm`):
  sauberes Environment, kein Netz, Abhängigkeit nicht da.
- **`pip install` beim Import** (Phobos): in einem Gate, das offline ist, ein Fehlschlag — und
  ein Add-on, das beim Import installiert, ist ohnehin ein Lieferkettenproblem.
- **`distutils`** (Embark): in Python 3.12 entfernt, der Commit ist älter als der Umzug.
- **`bpy.utils.register_module`** (mmd_tools) und **`EffectSequence`** (Mixer): 2.8x-API.

## Was als `environment` gilt — und was nicht

Die Regel ist absichtlich eng: nur ein `ModuleNotFoundError`, der ein Modul nennt, von dem
**wir wissen**, dass wir es nicht ausliefern.

- `_ssl`, `_ctypes`, `_sqlite3` … — das selbst gebaute CPython 3.13 in `.toolchain/` entsteht
  ohne OpenSSL-/libffi-/SQLite-Header. Ein Add-on, das `ssl` importiert, ist nicht inkompatibel,
  es wird von einem unvollständigen Interpreter gemessen.
- `bpy_types` — das `bpy`-Wheel liefert es nicht aus, Blenders eigener Interpreter schon.

**Nicht** als Environment gilt `bgl`: genau diese Verwechslung würde die wichtigste
Inkompatibilitätsklasse in einen Skip verwandeln. Dafür gibt es
`tests/addons/test_corpus.py::test_a_missing_api_is_a_known_failure_not_the_environment`.

## Benutzung

```sh
# 1) Die dreizehn mitgelieferten — kein Netz, das ist der CI-Job
.toolchain/python313/bin/python3.13 tests/addons/run.py --bundled-only

# 2) Dritt-Add-ons holen (gepinnt, hash-geprüft, ~250 MB in .cache/addons)
python3 tests/addons/fetch.py

# 3) Alles messen
.toolchain/python313/bin/python3.13 tests/addons/run.py --report /tmp/addons.json

# 4) Cache prüfen, ohne Netz
python3 tests/addons/fetch.py --verify
```

Exit 0 heißt: jede gemessene Zeile verhält sich wie deklariert. Übersprungene Zeilen sind
**keine** grünen Zeilen — sie stehen mit Grund im Bericht.

## Warum ein Prozess pro Add-on

Vierzig Add-ons in einem Interpreter würden `sys.modules`, registrierte Klassen und Handler
teilen: das zweite Add-on würde in einem Blender gemessen, das das erste schon verändert hat.
Ein Kompatibilitätstest, der von seiner Reihenfolge abhängt, ist keiner. Jeder Lauf startet
`bpy` neu (≈ 0,6 s), und `handle_error` wird mit einer Funktion belegt, die **neu wirft** —
`handle_error=None` bedeutet in `addon_utils` nämlich nicht „still", sondern „drucken und
`None` zurückgeben", und dann sieht jeder Fehler aus wie „dieses Add-on existiert nicht".

## Ein Add-on ergänzen

1. `python3 tests/addons/survey.py owner/repo` — löst den Tip-Commit auf, findet die Pakete,
   misst sie und schlägt einen Eintrag vor.
2. Eintrag **von Hand** in `corpus.json` übernehmen: `slug`, `package` (Python-Identifier,
   bei Bindestrich-Repos umbenannt), `package_path` (Pfad im Tarball, leer bei `root_layout`),
   `exercises` (welche API-Fläche), `expect`, bei Rot `reason`.
3. `python3 tests/addons/fetch.py` und `run.py` — stimmt die Klasse nicht, ist entweder der
   Eintrag falsch oder das Add-on hat sich geändert. Beides will gesehen werden.

Der Korpus ist handgepflegt, `survey.py` ist ausdrücklich **kein** Gate: ein automatisch
aktualisierter Korpus wäre kein gepinnter.
