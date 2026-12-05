# 12 — Signierung und Vertrauen

Code-Signing ist kein Verpackungsschritt, sondern der Moment, in dem Windows entscheidet, ob
Sculper ein Programm ist oder eine Warnung. Dieses Runbook beschreibt, was zu beschaffen ist,
in welcher Reihenfolge, und was danach schiefgehen kann.

## 1. Die Kette verstehen

```
Zertifikat (Subject) ──> MSIX-Identity.Publisher ──> Package Family Name ──> Produktidentität
        │                                                                          │
        └──> Authenticode-Signatur ──> SmartScreen-Reputation ──> Vertrauen des Nutzers
```

Zwei Dinge hängen am Zertifikat, und beide sind teuer, wenn sie sich später ändern:

- **Der Publisher-String im Manifest muss zeichengenau dem Zertifikats-Subject entsprechen.**
  Sonst verweigert `signtool` die MSIX-Signatur (Fehler 0x800B0109) beziehungsweise Windows
  installiert das Paket nicht.
- **Die Package Family Name folgt aus dem Publisher.** Ein neues Zertifikat mit anderem
  Subject ist für Windows ein anderes Produkt: keine Updates über die bestehende Installation,
  Einstellungen der Nutzer bleiben im alten Container liegen. `tools/packaging/msix.py`
  berechnet die PFN deshalb aus genau dem String, der im Manifest steht.

## 2. Zertifikatstypen

| Typ | Prüfung | Ausstellung | SmartScreen |
| --- | --- | --- | --- |
| **OV** (Organization Validation) | Gewerbenachweis, Telefonverifizierung | 3–10 Tage | Reputation startet bei null, wächst mit Downloads |
| **EV** (Extended Validation) | zusätzlich Hardware-Token, strengere Identitätsprüfung | 1–3 Wochen, oft mit Token-Versand | sofortiges Vertrauen (Microsoft pflegt eine Allowlist der EV-Subjects) |
| **Azure Trusted Signing** | Microsoft-Konto, Identitätsprüfung, kein Token | 1–3 Tage, aber Verfügbarkeit nach Land/EU eingeschränkt | kein EV-Vorteil, dafür kein Token-Handling |

**Empfehlung:** EV, wenn Budget und Zeit es zulassen (≈ 400–700 €/Jahr, 1–3 Wochen), weil es
das einzige ist, das die SmartScreen-Warnung sofort vermeidet. Sonst OV plus geplanter
Reputationsaufbau: Die Warnung verschwindet erst nach einigen hundert bis tausenden Downloads
ohne Negativsignale — bei einer 3D-Suite mit 300-MB-Download ist das ein realer Marketingposten,
kein Fußnotenthema. Azure Trusted Signing ist die günstigste Option, aber die
Länderverfügbarkeit und die Abhängigkeit von einem Cloud-Dienst müssen zur
Datenschutz-Position passen (die Signatur selbst enthält keine Nutzerdaten).

**Was nicht funktioniert:** selbstsignierte Zertifikate für Endnutzer. Sie sind für
Entwicklung und Tests richtig, für Auslieferung wertlos — Windows zeigt dieselbe Warnung,
nur mit schlechterem Ruf.

## 3. Beschaffung, in dieser Reihenfolge

1. **Rechtsträger klären.** Auf wen läuft das Zertifikat? Verein, Firma, Einzelperson? Das
   Subject landet in der PFN, also in der Produktidentität — es muss zum Namen passen, unter
   dem Sculper auftritt, und es ist die letzte Station, an der man das noch kostenlos ändern
   kann.
2. **Subject festlegen** und in `packaging/msix/identity.json` eintragen. Format wie von der
   CA geliefert (`CN=…, O=…, C=…`), keine eigene Umsortierung: Die Zeichenkette muss
   byte-gleich sein.
3. **Zertifikat beantragen**, inklusive:
   - Export als `.pfx` **oder** Hardware-Token (bei EV seit 2022 Pflicht),
   - Passwort/Token-PIN,
   - Zwischenzertifikate (die CA liefert sie als `.p7b`/`.cer`-Kette).
4. **Zeitstempel-Dienst wählen** (`http://timestamp.digicert.com`,
   `http://timestamp.sectigo.com`). Ohne Zeitstempel wird die Signatur ungültig, sobald das
   Zertifikat abläuft — mit Zeitstempel bleibt sie gültig, solange der Zeitpunkt im
   Gültigkeitsfenster lag.

## 4. Signieren

Die Befehle werden nicht abgetippt, sondern erzeugt — `sign.py --emit` kennt die Dateien, den
Zeitstempel-Dienst und die Variablennamen, und `--emit powershell` übersetzt `%PFX_PASSWORD%`
korrekt nach `$env:PFX_PASSWORD` (in einem `.ps1` ergäbe die cmd-Schreibweise ein stilles leeres
Passwort):

```bash
# Was würde signiert, mit welchen Argumenten? (ohne Zertifikat, ohne Netz)
python tools/packaging/sign.py --emit powershell
python tools/packaging/sign.py --emit bash --tool osslsigncode
```

Von Hand sieht der Ablauf so aus (cmd-Schreibweise, `^` ist Zeilenfortsetzung):

```bat
# Binärdateien zuerst (auch wenn MSIX sie enthält: signtool signiert das Paket, nicht dessen Inhalt)
signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 ^
  /f cert.pfx /p "$env:PFX_PASSWORD" build\bin\sculper.exe build\bin\sculper-launcher.exe

# Dann das Paket
signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 ^
  /f cert.pfx /p "$env:PFX_PASSWORD" build\Sculper.msix

# Prüfen, nicht hoffen
signtool verify /pa /v build\Sculper.msix
```

Bei EV-Token ersetzt ein Zertifikats-Store-Verweis den `/f`-Pfad
(`/sha1 <Thumbprint> /sm` bzw. `/n "Sculper"`), und die PIN wird interaktiv oder über einen
HSM-Anbieter abgefragt — das ist der Grund, warum EV-Signierung in CI entweder einen
HSM-Dienst oder einen selbstgehosteten Runner mit Token braucht.

## 5. CI-Anbindung

- **Secrets niemals im Repository.** `.pfx` und Passwort als CI-Secret, Zugriff auf
  Release-Jobs beschränkt.
- **Signieren nur auf Tags**, nicht auf jedem Push: Ein Zertifikat ist eine Zusage, und jede
  signierte Datei ist eine Aussage über den Code darin.
- **Reproduzierbarkeit:** Der Build muss vor der Signatur reproduzierbar sein, sonst ist nicht
  nachvollziehbar, was signiert wurde. Das ist der eigentliche Grund für die gepinnten
  Dependencies (siehe `licenses/licenses.lock.json`).
- **Gate:** `python tools/packaging/msix.py --check` und `signtool verify /pa` laufen im
  Release-Job; ein unsigniertes oder falsch signiertes Paket darf den Job nicht verlassen.

Der Job steht: [`.github/workflows/release.yml`](../.github/workflows/release.yml), ausgelöst durch
Tags (`v*`) oder manuell. Er hat zwei Stufen:

1. **`preflight`** (Linux) — prüft, was *vor* dem Signieren stimmen muss: Manifest gegen Identität,
   Publisher parst und die PFN ist stabil, Lizenztexte vollständig, Release-Checkliste. Danach
   `tools/packaging/release.py --check`, das die Artefakte und das Zertifikat prüft und dabei
   **zwei verschiedene Exit-Codes** benutzt: `1` = „noch nichts gebaut", `2` = „gebaut, aber kein
   Zertifikat". Ein einzelner Fehlercode hätte im Log so ausgesehen wie ein kaputter Build.
2. **`sign`** (Windows) — schreibt das Zertifikat aus dem Secret in das Temp-Verzeichnis des
   Runners, vergleicht das Subject mit dem Publisher, signiert erst die Binärdateien und dann das
   Paket, verifiziert mit `signtool verify /pa` und lädt das signierte Paket hoch. Ohne Secret
   bricht der Job mit einer Erklärung ab, statt ein unsigniertes Paket zu veröffentlichen.

Das Zertifikat ist **nie** eine Datei im Repository: Secret → base64 → Temp-Datei → am Ende
gelöscht. Die Workflow-Datei selbst wird getestet (`tools/packaging/test_release.py`): Trigger nur
auf Tags, `preflight` vor `sign`, `verify` vorhanden, keine Zertifikatsdaten im Klartext, und jeder
referenzierte Skriptpfad existiert.

## 6. Was nach der ersten Auslieferung passiert

- **SmartScreen-Reputation** ist an das Zertifikat und die Datei-Hashes gebunden. Neue
  Releases starten nicht bei null, aber große Sprünge (neuer Installer-Typ, neuer Name)
  setzen sie zurück.
- **Ablauf:** Das Zertifikat läuft nach 1–3 Jahren ab. Verlängerung beim selben Subject
  erhält die PFN. **Neues Subject = neue PFN** — deshalb steht der Subject-Wert an genau einer
  Stelle im Repository.
- **Widerruf:** Bei Kompromittierung bleibt nur Widerruf plus Neuausstellung; bereits
  installierte Versionen funktionieren weiter, neue Signaturen brauchen das neue Zertifikat.

## 7. Stand im Repository

| Baustein | Status |
| --- | --- |
| MSIX-Manifest, Identität, Kacheln | vorhanden, geprüft (`msix.py --check`) |
| PFN-Berechnung + Microsoft-Referenztest | vorhanden |
| Signatur-Runbook (dieses Dokument) | vorhanden |
| Werkzeug für die Kette ohne Zertifikat | vorhanden (`sign.py --check`): Publisher parst, ist kanonisch, PFN stabil |
| Zertifikatsabgleich | vorhanden (`sign.py --cert release.pfx`): liest das Subject über OpenSSL, vergleicht mit dem Publisher, nennt bei Abweichung beide Zeichenketten und die 0x800B0109-Folge |
| Befehlsplan für den Release-Job | vorhanden (`sign.py --emit {powershell,bash,json}`), inkl. Zeitstempel und `verify` |
| Kosten eines Subject-Wechsels | abschätzbar (`sign.py --what-if "CN=…"` zeigt die neue PFN) |
| Zertifikat beschafft | **offen** — Rechtsträger-Entscheidung nötig |
| Subject in `identity.json` final | **offen** — folgt aus dem Zertifikat |
| Signierschritt in CI | **vorhanden** (`release.yml`, `preflight` + `sign`, per Test geprüft) — aktiv, sobald Zertifikat als Secret liegt |
| Release-Preflight | **vorhanden** (`release.py --check`): Artefakte und Zertifikat, mit unterscheidbaren Exit-Codes |

Die Reihenfolge ist bewusst so: Alles, was ohne Zertifikat entscheidbar ist, ist entschieden;
was übrig bleibt, ist eine Beschaffung, kein Entwicklungsproblem.

## Der Update-Pfad

Ein signierter Installer, den niemand aktualisieren kann, ist eine einmalige Lieferung. Der Weg
danach ist in `tools/packaging/updater.py` entschieden — und die vier Regeln sind Absicht, nicht
Geschmack:

1. **Ein Kanal ist ein Versprechen.** Eine `stable`-Installation wird niemals auf beta oder nightly
   gezogen, auch wenn dort eine höhere Versionsnummer steht; eine `nightly` darf nach oben. Wer
   Stabilität gewählt hat, verliert sie nicht an einen Freitagabend-Build. Der Wechsel nach *oben*
   vergleicht die Basisversion (Major.Minor.Patch), nicht das Prerelease-Label: semver ordnet `beta`
   vor `nightly`, als Release-Reihenfolge ist das falsch.
2. **Ohne die angekündigte Prüfsumme wird nichts installiert.** Der Download läuft in `<datei>.part`,
   wird beim Empfang gehasht und erst umbenannt, wenn Größe und SHA-256 zum Manifest passen. `http`
   wird verworfen — eine Signatur über etwas, das über http kam, ist eine Signatur über das, was das
   Netz ausgeliefert hat.
3. **Die Signatur wird geprüft, nicht angenommen.** `signtool verify /pa` läuft auf dem Download,
   **bevor** er den Namen bekommt, unter dem der Installer gestartet wird: `stage` reicht die `.part`
   an die Prüfung und benennt erst danach um, ein Verweigerungsschluss lässt also weder Paket noch
   Teil zurück. `updater stage --verify-signature` führt das aus; ohne den Schalter druckt die CLI den
   Befehl und sagt dazu, dass er nicht lief — ein nicht gelaufener Befehl darf nicht wie ein
   gelungener aussehen. Drei Ausgänge, drei Gründe: `signature` (das Werkzeug hat verweigert),
   `signature-missing` (das Werkzeug gibt es hier nicht, also wurde **nichts** geprüft — das ist eine
   Aussage über die Maschine, nicht über die Datei) und `signature-timeout`. Welcher Grund gilt, ist
   im Test nachweisbar, weil der Prozessstart die Naht ist — und seit dem letzten Schritt auch mit dem
   echten Werkzeug: der Windows-Job signiert den Installer, den er gerade gebaut hat, mit einem
   Wegwerf-Zertifikat (nur für diesen Lauf, nur im Maschinen-Root-Store) und lässt drei Fälle durch
   dieselbe Codebahn laufen: signiert und unverändert wird angenommen, ein Byte hinter der Signatur
   wird verweigert, nie signiert wird verweigert. Der
   Installer selbst signiert sich beim Bauen (`SignTool` in `setup.iss`, derselbe Zeitstempeldienst
   wie oben), und der Release-Job verifiziert danach die Pakete.
4. **Ein laufender Editor wird nicht ersetzt**, und ein Update ist umkehrbar: `install.json` hält
   Version, Kanal, Zeitstempel und die Vorversion; der First-Start-Marker sagt der Anwendung, dass
   dieser Start der erste nach einem Update ist — die Stelle, an der sie „diese Version stürzt"
   melden und die Vorversion anbieten kann, statt es zu verschweigen.

Was **nicht** existiert und deshalb nicht behauptet wird: ein Durchlauf auf einer Maschine, die diesem
Repository nicht gehört (fremder Rechner, fremdes Konto, echte Virenschutz-Software). Was sehr wohl
existiert: der Durchlauf auf einem **frischen Windows-Runner** — stilles Installieren in ein leeres
Verzeichnis, Prüfung jeder Zusage (Dateien, Startmenü, Uninstall-Eintrag, `sculper://`, „Open with"
für `.blend` — und ausdrücklich **nicht** der Standardhandler), stilles Deinstallieren, und danach die
Gegenprobe: alles Installierte ist weg, `%APPDATA%\Sculper` und die Kanalwahl sind es nicht. Der
Uninstaller läuft in `%TEMP%`, deshalb wartet die Prüfung auf die Arbeit statt auf den Prozess.

Zwei echte Fehler hat dieser Lauf gefunden, beide im Skript behoben: `InstallDir` und `Version` in
`HKCU\Software\Sculper\Install` **überlebten die Deinstallation** und zeigten danach auf ein gelöschtes
Verzeichnis (jetzt `uninsdeletevalue`; der Kanal bleibt, weil er eine Wahl des Nutzers ist), und der
„Open with"-Eintrag existierte als **Name ohne Wert** (`ValueType: none`) — Windows listet dann nichts,
die Zusage war also nur auf Papier wahr. Jetzt steht dort ein leerer `REG_SZ`, wie die Shell ihn
erwartet. Der Job
`installer` beweist, dass das Skript mit dem echten Inno-Setup-Compiler baut; er beweist nicht, dass
die Installation auf einem fremden Rechner sauber ist.

### Update-Pakete in Stücken

Ein Installer ist 80–160 MB, und zwischen zwei Releases derselben Serie sind die meisten Bytes
dieselben. `tools/packaging/delta.py` schickt nur die Unterschiede — und die vier Regeln, nach denen
das passiert, sind die eigentliche Arbeit:

1. **Verifiziert wird das Ergebnis, nie der Patch.** Ein Patch ist eine Anweisung von einem Server.
   Angewendet wird er nur, weil das *Resultat* auf den Digest passen muss, den das signierte Manifest
   für das vollständige Paket veröffentlicht hat. Ein Patch für die falsche Basis, ein manipulierter
   Patch, ein Patch für eine andere Version — alle drei enden im selben Fehler, und keiner davon
   installiert etwas.
2. **Das Format ist absichtlich langweilig.** Header mit Größen und Zieldigest, dann eine flache
   Liste aus zwei Operationen: einen Bereich aus der alten Datei kopieren, oder neue Bytes
   mitbringen. Keine Kompression, keine Rückverweise, keine Offsets in den Patch hinein. Ein Dekoder,
   den man in einem Durchgang lesen kann, ist einer, dessen Fehlermeldungen man glauben kann — jeder
   kaputte Patch nennt seinen Grund (`format`, `truncated`, `bounds`, `size`, `digest`, `trailing`).
3. **Deterministisch.** Dieselben zwei Dateien ergeben denselben Patch, byte für byte. Ein
   Release-Prozess, der bei jedem Lauf einen anderen Patch erzeugt, kann weder cachen noch
   vergleichen.
4. **Ein Delta, das nicht kleiner ist, wird nicht benutzt.** Der Updater nimmt ein Patch-Angebot nur
   an, wenn es kleiner als das volle Paket ist; schlägt das Anwenden fehl, wird das vollständige
   Paket geladen und der Grund protokolliert. Ein kaputter Patch kostet damit ein langsames Update,
   kein fehlgeschlagenes.

### Ketten: zwei Versionen hinterher ist kein Sonderfall

Wer 0.8.0 installiert hat und 0.9.0 bekommt, hat selten den direkten Patch: zwischen beiden liegen
Releases, und für jede Zwischenversion einen Patch zum Ziel zu bauen ist Quadratik in der
Release-Historie. Deshalb kennt das Manifest jetzt **Sprünge**: ein `deltas`-Eintrag trägt `from` und
optional `to` (ohne `to` ist das Ziel die Version des Manifests selbst), und der Updater sucht den
**kürzesten** Weg von der installierten Version zum Ziel.

Die eine Regel, die die Kette nicht zur Lücke macht: **jeder Sprung deklariert sein Ergebnis**. Für den
letzten Sprung ist das ohnehin der Digest des Manifests; für einen Sprung in der Mitte muss der
Eintrag `to_sha256`/`to_size` mitbringen — sonst wäre genau der Zwischenstand das eine, was niemand
prüft, und aus dem Zwischenstand baut der nächste Patch. Ein Eintrag ohne deklariertes Ergebnis wird
beim Laden des Manifests verworfen, einer, der dem Manifest für das Ziel widerspricht, ebenso; der
Rest wird **nach jedem Sprung** geprüft, und ein Fehlschlag nennt den Sprung (`hop 2: ...`), nicht das
Paket. Eine Kette, die nicht zusammenhängt, vor dem Download verweigert wird geprüft, und eine Kette,
die in Summe mehr Bytes kostet als das Paket, wird gar nicht erst versucht.

Gebaut wird sie von `tools/packaging/delta_set.py`: es liest ein Verzeichnis versionierter Installer,
schreibt pro Nachbar-Release einen Patch (`--mode chain`), auf Wunsch zusätzlich einen direkten von
jeder Basis (`--mode both`, Dubletten werden zusammengelegt) und trägt die Einträge in ein Manifest
ein. Ohne `--url-prefix` zeigt jeder Eintrag auf die Datei, wie sie geschrieben wurde — ein Manifest
mit nackten Dateinamen lehnt der Updater ab, und zwar zu Recht.

Was **nicht** existiert: ein Delta vom allerersten Release (dort gibt es keine Basis) und Streaming —
gepatcht wird im Speicher, ein 150-MB-Installer braucht also kurzzeitig rund 300 MB. Für einen
Installer ist das in Ordnung, für ein 4-GB-Asset-Paket nicht, und deshalb steht es hier statt in einer
Fußnote.
