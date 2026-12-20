# MSIX-Paket

Die Store-Verpackung von Sculper. Hier liegen die drei Dinge, die eine Windows-App-Identität
ausmachen, bevor irgendein Build läuft:

| Datei | Zweck |
| --- | --- |
| `identity.json` | eine Quelle für Name, Publisher, Version, Architektur, Kacheln, Dateizuordnung |
| `AppxManifest.xml` | das Manifest, das Windows liest — muss zu `identity.json` passen |
| `Assets/*.png` | sieben Kacheln in den von Microsoft geforderten Pixelmaßen |

## Package Family Name

```
python tools/packaging/msix.py
→ Package Family Name: Sculper.Sculper3D_3b0vg3mmeebj2
```

Die PFN ist `Name_Hash(Publisher)`. Der Hash ist SHA-256 über den Publisher-String in
UTF-16LE, davon die ersten 64 Bit, in einem 13-stelligen Base32-Alphabet, das `i`, `l`, `o`
und `u` auslässt, damit niemand die Kennung verliest.

**Warum das im Repo steht und nicht in der Build-Doku:** Die PFN ist die Identität des
Produkts für Windows. Ändert sich der Publisher — neue Zertifikatsstelle, Tippfehler im
Subject, anderer Firmenname —, ist das für Windows ein **anderes Produkt**: Es kann die
installierte App nicht aktualisieren und verliert deren Einstellungen. Die Kennung wird
deshalb berechnet und getestet (inklusive Microsofts eigenem Referenzwert
`Microsoft.WindowsCalculator_8wekyb3d8bbwe`), nicht abgeschrieben.

Wenn das Signaturzertifikat feststeht, ist die einzige Änderung der `publisher`-Wert in
`identity.json`; die PFN folgt automatisch. Bis dahin steht dort der geplante Subject
`CN=Sculper Contributors, O=Sculper, C=DE` — ein Platzhalter, aber ein *ehrlicher*: Er ist die
Zusage, unter welchem Namen signiert wird.

## Versionierung

`Major.Minor.Build.Revision`, vier 16-Bit-Felder.

- Die ersten drei folgen der Produktversion.
- Die Revision bleibt **0** im Repository. Der Store lehnt Uploads mit Revision ≠ 0 ab;
  Revisionen sind das Mittel für Sideload-Updates, nicht für Store-Einreichungen.
- `0.0.0.0` ist reserviert und wird vom Gate abgelehnt.

## Assets

```
python tools/packaging/render_assets.py          # sieben PNGs neu erzeugen
python tools/packaging/render_assets.py --check  # CI: Maße + Raster-Abweichung
```

Gerendert aus denselben Polygonen wie das Logo (`branding/logo/`), nicht von Hand exportiert.
StoreLogo 50×50, Square44×44, Square150×150, Wide310×150, Square310×310, Splash 620×300,
Lockscreen 24×24. Die Marke skaliert auf die **kurze** Kante der Kachel — auf der 310×150er
Kachel an der langen Kante würde sie den Rand berühren. Das Lockscreen-Logo behält
Transparenz, weil es auf dem Sperrbildschirmhintergrund des Nutzers liegt.

## Prüfen

```
python tools/packaging/msix.py --check
→ OK: MSIX identity consistent (Sculper.Sculper3D, 7 assets, PFN Sculper.Sculper3D_3b0vg3mmeebj2)
```

Das Gate vergleicht Manifest und `identity.json` Feld für Feld (Identity, Properties,
Application, TargetDeviceFamily), verlangt die `runFullTrust`-Capability (ohne sie startet
eine Win32-App in MSIX nicht), prüft die Dateizuordnung gegen die Produktzusage, dass
`.blend` `.blend` bleibt, und misst jede Kachel in Pixeln. Ein Manifest, das erst im Partner
Center scheitert, kostet Tage; dieser Check kostet Millisekunden.

## Was noch fehlt

- **Signatur.** Ohne Zertifikat kein Upload (siehe `docs/12-signierung.md`). Das Manifest ist
  signaturneutral — der Publisher-Wert ist die einzige Kopplung.
- **Bündel.** Ein `.msixbundle` für x64/ARM64 entsteht erst, wenn beide Architekturen bauen.
- **Windows App SDK-Abhängigkeit.** Sculper bringt seine Laufzeit mit; es gibt keine
  Framework-Abhängigkeit im Manifest.
- **Store-Logo in weiteren Skalierungen** (`scale-100/125/150/200`). Windows skaliert die
  50×50-Fassung heute selbst; eigene Varianten sind eine Politur, kein Blocker.
