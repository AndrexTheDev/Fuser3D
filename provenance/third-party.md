# Fremde Bytes in diesem Repository

Jede Zeile ist eine Datei, die nicht von uns stammt, mit dem Pin, unter dem sie geholt wurde, und
dem Hash des Bytes, das hier liegt. Geändert wird an diesen Dateien nichts — sie werden gelesen
(DNA-Header, Schrift) oder unverändert mitgeliefert (Lizenztexte).

Der Gate: `tools/legal/check_licenses.py` prüft Größe und SHA-256 jeder Lizenzdatei gegen
`licenses/licenses.lock.json`; `tools/legal/test_check_licenses.py` prüft, dass **jede** dort
gepinnte Datei und jede im Upstream-Manifest gepinnte Datei in dieser Tabelle auftaucht. Eine
Zeile, die hier fehlt, ist ein roter Test, keine Nachlässigkeit.

## Lizenztexte

| Datei | Lizenz | Bytes | SHA-256 (Anfang) | Herkunft |
| --- | --- | --- | --- | --- |
| `licenses/GPL-3.0.txt` | GPL-3.0-or-later | 35 147 | `8ceb4b9ee5adedde` | `blender/blender@v5.2.5:doc/license/GPL3-license.txt`; byte-identisch mit der FSF-Veröffentlichung |
| `licenses/Apache-2.0.txt` | Apache-2.0 | 11 358 | `cfc7749b96f63bd3` | `blender/blender@v5.2.5:doc/license/Apache2-license.txt`; byte-identisch mit der ASF-Veröffentlichung |
| `licenses/OFL-1.1-Inter.txt` | OFL-1.1 | 4 477 | `3b0a5fca3d17942c` | `@fontsource/inter@5.3.0:LICENSE`, die Lizenz der mitgelieferten Schrift |

Warum die Texte aus dem gepinnten Blender-Baum und nicht von der FSF-Website: derselbe Grund wie
überall sonst in diesem Projekt — ein Abruf von `gnu.org` liefert je nach Datum und Spiegel ein
anderes Byte, ein Abruf aus einem gepinnten Commit nicht. Dass die Kopie *trotzdem* die kanonische
ist, steht als `canonical_sha256` im Manifest und wird verglichen.

## Gelesene Upstream-Quellen

| Datei | Projekt / Pin | Lizenz | Bytes | SHA-256 (Anfang) | Wofür |
| --- | --- | --- | --- | --- | --- |
| `sdna/upstream/DNA_theme_types.h` | `blender/blender@v5.2.5` (`5f2fd03c…`) | GPL-2.0-or-later (Upstream) | 16 758 | `91092d705cfa0a00` | die Wahrheit über `bTheme`: welche Felder existieren. Geparst von `tools/theme/extract_btheme.py`; die Offsets kommen aus einem Compiler-Lauf, nicht aus Raten |

Der Header wird gelesen, nicht kompiliert: `tools/compat/sdna_layout.py` erzeugt daraus das
Layout-Referenz-JSON, und `test_btheme_offsets` vergleicht die daraus generierten Konstanten mit
den echten Structs. Deshalb steht im Manifest der Blob-Hash und nicht nur der Tag: der Tag kann
verschoben werden, der Blob nicht.

## Schriften

| Datei | Quelle | Lizenz | Bytes | SHA-256 (Anfang) | Wofür |
| --- | --- | --- | --- | --- | --- |
| `branding/wordmark/fonts/inter-latin-600-normal.woff2` | `@fontsource/inter@5.3.0`, Subset „latin", Gewicht 600 | OFL-1.1 | 24 452 | `f9a06e79cd3a2a20` | die Konturen der Wortmarke, extrahiert von `tools/branding/extract_wordmark_glyphs.py` |
| `branding/wordmark/fonts/inter-latin-600-normal.ttf` | abgeleitet aus der Zeile darüber von `tools/branding/woff2_to_ttf.py` | OFL-1.1 | 66 800 | `de8a61379f046648` | die Schrift, die der Renderer liest: `sfnt` statt `woff2`, weil `ttf_font.cc` kein Brotli hat |

Die `.ttf` ist kein zweiter Font, sondern dieselbe Datei nach dem Auspacken: WOFF2 ist ein
Brotli-Container über denselben Tabellen. Sie ist abgeleitet, nicht geändert — `woff2_to_ttf.py
`setzt `recalcTimestamp=False`, damit die Bytes eine Funktion der Eingabe sind; `--check`
erzeugt sie im Speicher neu und vergleicht. Dieselbe Lizenz, derselbe Rechteinhaber.

Die Schrift liegt hier, damit die Extraktion offline wiederholbar ist und der Pin in
`branding/wordmark/glyphs.json` auf eine Datei zeigt, die es gibt — nicht auf eine Registry, die
sich bewegt hat. Die OFL verlangt, dass der Lizenztext mitgeliefert wird; er liegt als
`licenses/OFL-1.1-Inter.txt` daneben und wird bei jeder Änderung an der Schrift mitgeprüft.

## Was hier bewusst *nicht* steht

- **Kein Blender-Code.** Das Projekt ist ein Fork, aber dieser Baum enthält bisher nur
  Deklarationen (DNA), die gelesen werden — keinen übersetzten Upstream-Code. Sobald der Fork
  Upstream-Quellen kompiliert, gehört das hierher, mit Commit und Dateiliste.
- **Keine Dritt-Add-ons.** Die 27 gepinnten Add-ons aus `tests/addons/corpus.json` werden zur
  Testzeit geholt und **nicht** eingecheckt; ihre Hashes stehen im Korpus, ihre Lizenzen in
  `expect`/`license` je Eintrag. Damit sind sie Testeingabe, kein Bestandteil des Werks.
- **Keine generierten Artefakte.** `branding/theme/dist/btheme.bin` und die Glyph-Konturen sind
  aus den oben genannten Quellen erzeugt; ihre Herkunft steht in `branding/theme/dist/btheme.json`
  bzw. `branding/wordmark/glyphs.json`.

## Kompression (`vendor/miniz/`, gepinnt in `vendor/miniz/MANIFEST.json`)

Acht Dateien aus `richgel999/miniz@3.1.2` (Commit `77d0dce8…`, MIT, Lizenztext in
[`licenses/MIT-miniz.txt`](../licenses/MIT-miniz.txt)). Sie werden **kompiliert**, nicht gelesen: der
PNG-Writer braucht Deflate, um aus 1,6 MB Fenster 26 KiB zu machen, und der Test braucht den
Gegenweg, um zu beweisen, dass die Pixel heil ankommen.

| Datei | Bytes | SHA-256 (Anfang) | Wofür |
| --- | --- | --- | --- |
| `vendor/miniz/miniz.c` | 25 991 | `f23204efee2bfaff` | `mz_crc32`, `mz_adler32`, `mz_free`, Standard-Allokatoren |
| `vendor/miniz/miniz.h` | 28 290 | `f0b67217bdd8e45b` | die Deklarationen aller Teile |
| `vendor/miniz/miniz_common.h` | 2 529 | `f1ba29821c8caef8` | Typen, Fehler-Codes, Allokator-Schnittstelle |
| `vendor/miniz/miniz_tdef.c` | 75 526 | `85b93205232d51d0` | der Kompressor (`tdefl_*`) |
| `vendor/miniz/miniz_tdef.h` | 10 733 | `d62da02953c3834d` | Kompressor-Deklarationen |
| `vendor/miniz/miniz_tinfl.c` | 40 637 | `2296ebd21ef9af5e` | der Dekompressor (`tinfl_*`), die Gegenprobe im Test |
| `vendor/miniz/miniz_tinfl.h` | 8 695 | `da4850920fdf09f8` | Dekompressor-Deklarationen |
| `vendor/miniz/miniz_zip.h` | 26 742 | `b062a5def545445c` | nur Deklarationen; `miniz.h` zieht den Header nach |

Nicht vendort: `miniz_zip.c` (ZIP wird nicht gebraucht), die Beispiele und die Build-Skripte. Die
Bytes sind unverändert; kompiliert werden sie mit ausgeschalteten Warnungen (`-w`), weil fremder Code
nicht an unseren `-Werror`-Regeln scheitern darf — und weil eine Warnung, die man wegpatcht, eine
Warnung ist, die man nicht mehr sieht.

Eine Datei in diesem Verzeichnis stammt von uns: `vendor/miniz/miniz_export.h` (49 B, drei Zeilen).
Upstreams CMake schreibt genau diese Zeile beim Amalgamieren in den Code; ohne sie kompiliert keiner
der Header, und ein CMake-Lauf in der CI ist keine Voraussetzung, die ein Makefile-Build erfüllen
kann. Sie steht deshalb auch im Manifest, aber unter `authored`, nicht unter `files`.
