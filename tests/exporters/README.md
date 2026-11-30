# Exporter-Golden-Files — „byte-identisch bis auf …", ausführbar gemacht

Dokument 06 §6 verlangt byte-identische Exporte, *bis auf* Zeitstempel, Generator-Strings,
Pfade und die Reihenfolge nichtdeterministischer Maps — „alles dokumentiert und normalisiert".
Dieses Verzeichnis ist dieser Satz als Werkzeug: der Szenen-Korpus, die Kanonisierung je
Format, und ein Gate, das jede Abweichung benennt.

```sh
tests/exporters/run.py --list      # welche Szene was abdeckt, ohne Blender
tests/exporters/run.py             # das Gate
tests/exporters/run.py --write     # golden.json neu erzeugen (absichtlich, nicht nebenbei)
```

## Der Korpus

Neun Szenen, jede wegen *einer* Eigenschaft, die ein Format falsch machen kann — nicht zwanzig
Varianten desselben Würfels. `--list` druckt die Begründung, und dieselbe Begründung steht in
`golden.json` neben den Hashes:

| Szene | Prüft |
| --- | --- |
| `simple` | Geometrie, ein Material — der kleinste Export, der noch etwas bedeutet |
| `nested` | Hierarchietiefe und Transformationskomposition |
| `animated` | Keyframes und Interpolation |
| `shape-keys` | Shape Keys und ob das Format sie überhaupt kennt |
| `materials` | mehrere Materialien auf einem Mesh, pro Face zugewiesen |
| `uv-sets` | mehr als ein UV-Layer |
| `attributes` | eigene Attribute und Custom Properties |
| `unicode` | Nicht-ASCII-Namen an jeder Stelle, an der ein Name auftaucht |
| `dense` | Puffer größer als ein Chunk, Indextypen, Vertex-Reihenfolge |

## Was normalisiert wird — und was nicht

| Format | entfernt / kanonisiert | bleibt unangetastet |
| --- | --- | --- |
| OBJ | `#`-Kommentare (Blender schreibt seine Version hinein), CRLF, Zahlen auf 6 signifikante Stellen | Vertex-/Face-Reihenfolge, `f`-Indizes inkl. `1//1` vs. `1/1/1` |
| STL (binär) | die 80 Byte Header (Name/Version des Exporters), auf Null gesetzt | alles danach — 50-Byte-Sätze sind die Tessellierung |
| STL (ASCII) | `solid <name>`-Name, Zahlenformat | Facettenstruktur |
| PLY | `comment`/`obj_info`-Zeilen im Header | der Body byte für byte; bei ASCII die Zahlen |
| glTF | `asset.generator`, Buffer-`uri` → `buffer<N>.bin`, Bild-`uri` → Dateiname, JSON-Schlüssel sortiert, Floats auf 6 Dezimalen | Accessoren, Pufferbytes, Reihenfolge der Knoten |
| GLB | dasselbe JSON, plus 4-Byte-Padding der Chunks (Teil des Containers) | der BIN-Chunk |

Jede Kanonisierung wird **notiert**. Die Notizliste ist Teil des Vertrags: ändert sie sich,
ändert sich, was als „derselbe Export" gilt — und das Gate meldet genau das, statt es
stillschweigend zu schlucken.

Zwei Details, die beim Bauen aufgefallen sind und die man sonst für einen Testfehler hält:

- Blender 5.2 schreibt einen **leeren** STL-Header. Die Notiz sagt deshalb „header already
  zero" — das Fehlen einer Notiz würde wie eine vergessene Regel aussehen.
- Ab Blender 5.0 ist eine Action **geschichtet und geslottet**: `action.fcurves` gibt es nicht
  mehr, Keyframes liegen in `action.layers[..].strips[..].channelbags[..].fcurves`. Jedes
  Add-on, das Animationsdaten anfasst, läuft da hinein — Grund genug, die Szene im Korpus zu
  haben.

## Warum glTF hier „pending" sein darf

Der glTF-Exporter importiert beim Start `ctypes` (für Draco, das keine dieser Szenen nutzt).
Das CPython, das dieses Repository in `.toolchain/` selbst baut, entsteht ohne libffi-Header
und hat deshalb kein `_ctypes`. Das ist eine Eigenschaft des Interpreters, nicht des Formats.

`run.py` überspringt glTF/GLB dort **mit Grund** und schreibt beim `--write` die vorher
bekannten Hashes weiter — es löscht sie nicht. Der CI-Job hat ein vollständiges CPython und
erzeugt sie; ein lokales `--write` würde sie sonst entfernen, und der nächste CI-Lauf würde das
als „nicht in der Golden-Datei" melden. Die Golden-Datei würde in Richtung „was die zuletzt
gelaufene Maschine konnte" verrotten.

## Eine Abweichung lesen

Das Gate druckt pro Szene und Format, was nicht stimmt — pro Datei (glTF hat ein JSON-Dokument
*und* einen Binärpuffer; „die .bin hat sich geändert" ist ein anderer Bug als „der
Generator-String hat sich geändert"), mit beiden Byte-Größen und beiden Zähler-Diktionaren:

```
FAIL   dense
       ply/scene.ply: sha256 3f2a… != 9c11… (24592 vs 24584 bytes;
       counts {'faces': 1024, 'vertices': 1089} vs {'faces': 1024, 'vertices': 1089})
```

Das heißt: gleiche Zähler, andere Bytes — also Pufferlayout oder Rundung, nicht Topologie.
Genau diese Unterscheidung ist der Grund, warum die Zähler neben dem Hash stehen.

`--keep DIR` behält Rohexporte und kanonisierte Fassungen; dann lässt sich `diff` benutzen,
was die eigentliche Antwort auf „was hat sich geändert" ist.
