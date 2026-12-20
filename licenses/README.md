# Lizenztexte (vendored)

Hier liegen die vollständigen Lizenztexte, die Sculper ausliefert — byte-exakt, mit Herkunft und
Hash in [`licenses.lock.json`](licenses.lock.json). `python tools/legal/check_licenses.py` prüft
bei jedem Push Datei, Größe, SHA-256 und inhaltliche Marker und lehnt jede Form von „wird später
ergänzt" ab.

| Datei | Umfang | Wofür |
| --- | --- | --- |
| [`GPL-3.0.txt`](GPL-3.0.txt) | GNU GPL v3, 35.147 B | Sculper als Ganzes, der geforkte Upstream-Code und alle First-Party-Quellen |
| [`Apache-2.0.txt`](Apache-2.0.txt) | Apache License 2.0, 11.358 B | Cycles, unverändert übernommen |
| [`OFL-1.1-Inter.txt`](OFL-1.1-Inter.txt) | SIL OFL 1.1, 4.477 B | Inter — als Umrisse in der Wortmarke eingebettet |
| [`MIT-miniz.txt`](MIT-miniz.txt) | MIT, 1.184 B | miniz — der Deflate-Kompressor, mit dem die PNGs klein werden |

## Herkunft

`GPL-3.0.txt` und `Apache-2.0.txt` stammen aus dem gepinnten Upstream-Baum
(`doc/license/GPL3-license.txt`, `doc/license/Apache2-license.txt` bei Blender `v5.2.5`,
Commit `5f2fd03c…`), abgerufen über die GitHub-API. Damit passen Lizenztext und Quellstand
garantiert zusammen.

`OFL-1.1-Inter.txt` stammt aus dem npm-Paket `@fontsource/inter@5.3.0` (`package/LICENSE`), also
aus genau dem Build, aus dem die Wortmarken-Umrisse extrahiert wurden.

`MIT-miniz.txt` ist die `LICENSE` aus `richgel999/miniz@3.1.2` (Commit `77d0dce8…`), byte-identisch
mit Zeilenenden, wie upstream sie pflegt. MIT hat keinen kanonischen Text — die Copyright-Zeile ist
Teil der Lizenz —, deshalb steht hier `canonical_sha256: null` und der Pin ist der Tag mit Commit.
Die vendorten Dateien selbst liegen in [`vendor/miniz/`](../vendor/miniz/) und sind dort in
[`MANIFEST.json`](../vendor/miniz/MANIFEST.json) einzeln mit Hash verzeichnet.

## Was ein Release-Paket enthalten muss

`licenses/` **unverändert** und `NOTICE`. `tools/legal/check_licenses.py` ist das Gate; ein Paket
ohne diese Dateien ist kein Release.

## Warum die Hashes wichtig sind

Ein Lizenztext ist eine rechtliche Zusicherung, kein Dokument. Ein abgeschnittener, umformulierter
oder „modernisierter" Text ist nicht mehr die Lizenz, auf die man sich beruft — und das fällt
niemandem auf, weil die Datei existiert. Deshalb: Größe, Hash und Marker, bei jedem Commit.
