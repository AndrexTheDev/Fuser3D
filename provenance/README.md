# Provenance

Herkunft, Rechte und Freigaben — als Datei, nicht als Erinnerung.

Dieses Verzeichnis beantwortet drei Fragen, die ein GPL-Projekt nicht „irgendwann" beantworten
darf, sondern bevor es veröffentlicht:

1. **Woher stammt jeder fremde Byte in diesem Repository?** → [`third-party.md`](third-party.md)
2. **Wer hat den Code geschrieben, und unter welcher Lizenz?** → SPDX-Header in jeder Quelldatei,
   geprüft von `tools/legal/check_licenses.py`.
3. **Was ist noch offen?** → die Zeilen mit Status „offen" in den Registern, zum Beispiel
   [`logo.md`](logo.md).

## Warum das nicht in `docs/` liegt

`docs/` beschreibt, *was gebaut wird*. Dieses Verzeichnis beschreibt, *was daran fremd ist und was
das rechtlich bedeutet*. Die Trennung ist praktisch: `docs/` wird umgeschrieben, wenn sich der Plan
ändert; Herkunftsnachweise werden nur ergänzt — ein Register, das bei jeder Umformulierung
mitwandert, ist kein Nachweis mehr.

## Die Regel

- Fremder Code, fremde Daten und fremde Schriften kommen nur mit Lizenztext (in `licenses/`) und
  einer Zeile im Register herein.
- Jede Zeile im Register nennt den **Pin** (Commit oder Version) und den **Hash** des Bytes, das
  hier liegt — sonst ist „das ist Blender 5.2.5" eine Behauptung über eine Datei, die man nicht
  mehr prüfen kann.
- Dateien, die kommentarfähig sind, tragen den SPDX-Header selbst. Reine Datenformate (JSON)
  können keinen tragen; für sie ist das Register die Angabe.
- Der Gate dazu ist maschinell: `tools/legal/check_licenses.py` prüft die Lizenztexte, die
  SPDX-Header und — über `tools/legal/test_check_licenses.py` — dass jede im Manifest gepinnte
  Datei im Register steht.

## Stand

| Datei | Inhalt | Geprüft von |
| --- | --- | --- |
| `third-party.md` | jeder fremde Byte mit Pin, Hash und Lizenz | `check_licenses.py`, `test_check_licenses.py` |
| `logo.md` | Rechte am Logo und an der Wortmarke | von Hand, Status dort dokumentiert |
