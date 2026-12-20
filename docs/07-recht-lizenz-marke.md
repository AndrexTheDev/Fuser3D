# 07 — Recht, Lizenz, Marke

> **Kein Rechtsrat.** Dieses Dokument ist eine technische Analyse mit Quellen und dient als
> Vorbereitung für die anwaltliche Prüfung (Gate **G1**, siehe Roadmap). Es ersetzt keine
> Rechtsberatung.

---

## 1. Die Lizenzlage von Blender

| Baustein | Lizenz | Konsequenz |
| --- | --- | --- |
| Blender-Quellcode (Default) | **GPL-2.0-or-later** | Copyleft; abgeleitete Werke müssen GPL-kompatibel sein |
| Ausgelieferte Blender-Binaries | **GPL-3.0-or-later** (alle Komponenten sind unter v3 kompatibel) | Distribution unter v3 |
| Cycles | **Apache-2.0** | permissiv, GPL-kompatibel → kein Zusatzrisiko |
| Name „Blender", Logo, Splash | **nicht** GPL; Marke/Urheberrecht der Blender Foundation | Fork darf sie **nicht** verwenden |
| Add-ons (Python, `import bpy`) | müssen GPL-kompatibel sein (Position der BF) | gilt für unser Ökosystem genauso |

Quellen: [blender.org/about/license](https://www.blender.org/about/license/),
[Trademark Policy](https://www.blender.org/about/trademark-policy/),
[Logo-Seite](https://www.blender.org/about/logo/).

**Wichtig:** Die GPL regelt den **Code**, nicht die **Marke**. Ein Fork ist erlaubt — ein Fork, der
„Blender" heißt und das Blender-Logo trägt, ist es nicht. Genau deshalb heißt das Produkt Sculper
und bekommt ein eigenes Logo.

## 2. Pflichten als GPL-Distributor (Checkliste)

Wer Sculper-Binaries verteilt (Download, Store, DVD, Bundle), muss:

1. **Quellcode bereitstellen** — vollständig, in der bevorzugten Form zur Bearbeitung
   (also nicht nur Patches, sondern der komplette Baum inkl. Build-Skripte).
2. **Auch für Dritte**, nicht nur für Kund:innen mit Vertrag (keine „Source on request"-Klausel
   für zahlende Kunden exklusiv).
3. **Lizenztexte und Copyright-Hinweise** unverändert mitliefern (`COPYING`, `LICENSE`,
   Datei-Header, `About`-Dialog).
4. **Keine zusätzlichen Einschränkungen** (kein EULA, das Reverse Engineering verbietet, keine
   Nutzungsbeschränkung, kein DRM auf dem Code).
5. **Build-Reproduzierbarkeit** ermöglichen: Toolchain-Versionen, gepinnte Dependencies,
   Build-Dokumentation.
6. **Patente:** keine Additional Restrictions; Codec-Hinweise (FFmpeg/H.264/AAC) wie bei Blender
   dokumentieren.
7. **Änderungen kennzeichnen** („modifizierte Version", Datum, Art der Änderung) — praktisch über
   `About`-Dialog, `--version`-Ausgabe und `git`-Historie.

Praktische Umsetzung im Repo (vollständig umgesetzt und maschinell geprüft):

```
LICENSE                       GPL-3.0-or-later, verweist auf die vendored Texte
licenses/GPL-3.0.txt          kanonischer GPL-3.0-Volltext  (35147 B, sha256 8ceb4b9e…)
licenses/Apache-2.0.txt       kanonischer Apache-2.0-Text   (11358 B, sha256 cfc7749b…)
licenses/licenses.lock.json   Herkunft (Repo, Tag, Commit, Blob-ID), Größe, Hash, Marker
NOTICE                        Herkunft, Upstream-Commit, Änderungsliste
provenance/                   DCO-Signatures, Herkunft jeder Datei, KI-Beiträge deklariert
```

**Beide vendorten Texte sind byte-identisch mit der kanonischen Veröffentlichung** (ihre
SHA-256 stimmen mit den von FSF bzw. ASF publizierten Dateien überein). `tools/legal/check_licenses.py`
prüft bei jedem Push: Datei vorhanden, Größe exakt, SHA-256 exakt, inhaltliche Marker vorhanden
(„GNU GENERAL PUBLIC LICENSE", „Version 3, 29 June 2007"), `LICENSE` nennt Produkt und
Lizenzpfad — und **lehnt jede Form von „wird später vendored" ab**. Ein Release-Paket muss
`licenses/` unverändert enthalten; das ist ein Gate, keine Notiz.

Woher die Texte stammen: `doc/license/GPL3-license.txt` und `doc/license/Apache2-license.txt`
aus dem gepinnten Upstream-Stand (Blender `v5.2.5`), abgerufen über die GitHub-API. Damit passen
Lizenztexte und Quellstand garantiert zusammen — kein Download von einer dritten Seite.

## 3. Was mit der GPL **nicht** geht — und die Umwege

| Wunsch | Möglich? | Weg |
| --- | --- | --- |
| Proprietäre Sculper-Version verkaufen | **Nein** | GPL verbietet es; Ausnahme wäre ein Clean-Room-Neubau |
| Proprietäre native Plugins (In-Process) | **Nein** | dynamisches Linken → abgeleitetes Werk |
| Proprietäres Plugin **out-of-process** | **Ja** | separater Prozess, Datenaustausch über definiertes Protokoll (FSF-FAQ zur Plugin-Grenze) |
| Proprietäre Add-ons in Python | **Nein** (nach BF-Position) | Add-ons bleiben GPL-kompatibel |
| Kommerzieller Vertrieb der Binaries | **Ja** | Preis frei wählbar, Quellcode muss mit |
| Bezahlter Support/Schulung/Hosting | **Ja** | klassisches Open-Source-Geschäftsmodell |
| Bundling mit Hardware | **Ja** | Quelle beilegen |
| App-Store-Vertrieb | **Ja, mit Prüfung** | Store-AGB vs. GPL (Source-Link, keine Zusatzbeschränkungen) — anwaltlich prüfen |

Die **Out-of-Process-Bridge** ist damit nicht nur Technik, sondern das zentrale
Geschäftsmodell-Element: Sie erlaubt kommerziellen Partner:innen (Renderfarmen, Asset-Dienste,
CAD-Konnektoren), ohne die GPL zu verletzen.

## 4. Marke: Name und Logo

### 4.1 Name

- „Sculper" ist ein eigener Name; die Kombination „Blender" darf **nicht** im Produktnamen,
  in Domains, Store-Einträgen oder Logo erscheinen.
- Zulässig ist die **beschreibende** Bezugnahme: „Sculper ist kompatibel mit Blender 5.2 LTS" oder
  „basiert auf Blender" — solange keine Verwechslung/Empfehlung impliziert wird. Sicherste
  Formulierung: *„Sculper ist ein unabhängiger Fork der Open-Source-3D-Suite Blender
  (GPL). Nicht mit der Blender Foundation verbunden."*
- **To-do (G1):** Markenrecherche in Nizza-Klasse 9 (Software) und 42 (SaaS/Entwicklung) in
  EUIPO, DPMA und USPTO. Was davon vorab geprüft wurde und was ausdrücklich **nicht**, steht in
  §4.1.1.

### 4.1.1 Vorprüfung des Namens „Sculper" (Stand 2026-11-30)

> **Was das ist:** eine offene Websuche nach existierenden Produkten und Marken. **Was das
> nicht ist:** eine Registerrecherche. Markenregister (EUIPO, DPMA, USPTO) und die
> Ähnlichkeitsprüfung durch eine Anwält:in ersetzen das nicht. Die frühere Notiz, „Sculper" sei
> „mehrfach belegt (u. a. ein Musikspiel)", ließ sich in dieser Prüfung **nicht** reproduzieren
> und wurde deshalb entfernt — unbelegte Warnungen sind genauso schädlich wie unbelegte
> Entwarnungen.

| Suche | Ergebnis |
| --- | --- |
| `"Sculper" trademark software` | Kein Software-/Markeneintrag zu „Sculper" gefunden. Treffer: „Sculp**ere**" (Wortmarke, Indien, Klasse 25 — Bekleidung) und ein EA namens „Equity Sculp**tor**" (Finanztool) |
| `"Sculper" 3D software company` | Kein Treffer zu „Sculper"; der 3D-Raum wird von „3D Sculptor" (Dassault), „Sculptris" (Pixologic), „Substance 3D Modeler" (Adobe) belegt |
| `"Sculper" app / software / company` | Kein Produkt namens „Sculper". Nächstliegende Software-Marken: „Sculptor" (Imbue, Coding-Agents), „Sculptor Ltd" (Entwicklungswerkzeug), „3D Sculptor" (Dassault) |

**Bewertung (vorläufig):**

- **Identität:** keine gefunden — weder Marke noch Produkt heißt „Sculper".
- **Nächstliegende Verwechslungsgefahr:** der Wortstamm `sculp-` in **Klasse 9/42**. Am nächsten
  liegt „3D Sculptor" (Dassault Systèmes, 3D-Modellierung) — gleiche Warengattung, ähnlicher
  Klang. „Sculper" endet auf `-er` und enthält kein `t`; eine Verwechslung ist damit nicht
  offensichtlich, aber auch nicht ausgeschlossen. Das ist der Punkt, den G1 bewerten muss.
- **Zusatzrisiko:** `sculp-` ist im 3D-Bereich beschreibend veranlagt („sculpting"). Ein Name, der
  überwiegend beschreibend verstanden wird, ist als Marke schwächer. Das Zeichen muss die
  Unterscheidungskraft tragen — genau dafür existiert das eigenständige Logo (Dokument 05,
  Logo-Spezifikation) und die Regel, den Namen nie ohne Zeichen zu führen.
- **Gesamteinschätzung:** geringes Risiko für eine identische Kollision, **mittleres** Risiko im
  Ähnlichkeitsumfeld `sculp*`/`*-sculptor` für Software. Kein Grund, den Namen zu wechseln —
  aber auch kein Grund, G1 zu überspringen.

#### 4.1.1.1 Verfügbarkeit der Kennung (geprüft 2026-11-30)

Ob ein Name frei ist, entscheidet sich nicht an einer Stelle, sondern an vieren — und drei davon
lassen sich prüfen, ohne jemanden zu fragen. [`tools/legal/check_names.py`](../tools/legal/check_names.py)
fragt PyPI, npm und GitHub ab und interpretiert konservativ: `404` = frei, `200` = vergeben,
alles andere (Rate-Limit, Timeout) = **unbekannt**, nie „frei" — eine falsche Entwarnung ist die
teure Antwort.

| Kandidat | PyPI | npm | GitHub (User) | GitHub (Org) |
| --- | --- | --- | --- | --- |
| `sculper` | frei | frei | **vergeben** (persönliches Konto, seit 2023-10-03, 0 Repos) | frei |
| `sculper3d` | frei | frei | frei | frei |

Domains (`sculper.com`, `.dev`, `.io`, `.app`, `sculper3d.com`) haben aktuell **keinen A-Record**.
Das ist ein Hinweis, kein Beweis: eine registrierte Domain ohne DNS-Eintrag sieht identisch aus.
Die Prüfung ist reproduzierbar (`python3 tools/legal/check_names.py`), ihr Ergebnis aber
tagesaktuell — Namen sind billig zu greifen und genau deshalb wird die Liste bei G1 wiederholt.

**Konsequenz:** Der Projektname `sculper` ist als GitHub-*Konto* blockiert; die Organisation muss
`sculper3d` heißen (oder eine Variante, die dann auch in `brand/brand.json` gehört). PyPI und npm
sind für beide Schreibweisen frei — dort gilt: **jetzt reservieren**, nicht bei der
Veröffentlichung. Ein Paketname, der einer fremden Person gehört, ist ein Lieferketten-Risiko,
kein Schönheitsfehler.

**Nächste Schritte für G1 (nicht durch Websuche ersetzbar):**

1. Registerrecherche in Klasse 9 und 42: EUIPO (eSearch/TMview), DPMA (DPMAregister), USPTO (TESS).
2. Ähnlichkeitsbewertung `Sculper` vs. `3D Sculptor` / `Sculptor` durch Anwält:in.
3. Verfügbarkeit von Domain, GitHub-Organisation, Microsoft-Store-Name und Steam-Appname prüfen
   und **sofort reservieren** (Reservierung ist billiger als Umbenennung). PyPI/npm/GitHub sind
   geprüft (§4.1.1.1); Store- und Steam-Namen brauchen ein Konto und bleiben offen.
4. Anmeldestrategie entscheiden: Wortmarke, Wort-Bild-Marke (mit dem Logo) oder beides; Klassen
   9 (Software), 42 (SaaS/Entwicklung), optional 41 (Schulung).
5. Falls G1 zur Ablehnung kommt: Alternativnamen vorbereiten (`Forge3D`, `Chisel3D`, `Meissel`) —
   Namen mit dem früheren Arbeitstitel-Stamm scheiden aus (siehe Dokument 11), weil der
   Rebranding-Gate sie zu Recht als Altlast meldet.

### 4.2 Logo: „im Stil von Blender" — was das rechtlich heißen darf

Das Blender-Logo (orange/grau-blaue, dreairmige 3D-Form mit blauem Punkt) ist urheberrechtlich
geschützt und **nicht** GPL. „Im selben Stil" ist erlaubt, solange kein **verwechselbar ähnliches**
Werk entsteht:

| Erlaubt (Stil) | Verboten (Nachahmung) |
| --- | --- |
| isometrische 3D-Anmutung, Verläufe, ein Akzentpunkt | gleiche Silhouette / gleiche Armanordnung |
| „App-Icon"-Format, abgerundete Ecken | Orange/Grau/Blau-Kombination des Originals |
| Vektor-Look, weiche Schattierung | Drehung/Spiegelung des Originals als „neues" Logo |

Unsere Logo-Richtung (siehe [`branding/logo-spezifikation.md`](../branding/logo-spezifikation.md)):
ein **behauener Block mit drei Meißelflächen** (Parallelogramm-Facetten) in Grün→Limette mit einem
gelben Kontaktpunkt an der vorderen Kante — gleiche *Gattung* (3D-Tool-Icon), klar andere *Form*.

### 4.3 KI-generierte Entwürfe

Der vorliegende Logo-Entwurf ist ein **Konzept** (KI-generiert). Für das finale Asset gilt:

1. Von einer Designer:in als **Vektor** neu zeichnen (SVG), auf Basis des Konzepts.
2. Urheberschaft und Freigabe dokumentieren (`provenance/logo.md`).
3. KI-generierte Raster nicht als Marke anmelden, ohne Rechteklärung.
4. Markenanmeldung erst nach Recherche (G1) — Klasse 9 + 42.

## 5. Herkunft und Beiträge (Provenance)

- **Upstream-Commit pinnen** und in `NOTICE` dokumentieren (welche Basis, welche Patches).
- **SPDX-Header** in jeder Datei: `SPDX-License-Identifier: GPL-3.0-or-later` (oder Apache-2.0
  für übernommene Cycles-Teile).
- **DCO** (`Signed-off-by`) statt CLA — senkt die Beitrittshürde und erhält die
  Lizenzklarheit.
- **KI-Beiträge deklarieren**, wenn Code ganz oder überwiegend generiert wurde — nicht wegen der
  GPL, sondern wegen Herkunftsklarheit gegenüber Nutzer:innen und Beitragenden.
- **Kein Code aus inkompatiblen Quellen.** Externe Snippets nur mit Lizenznachweis
  (MIT/BSD/Apache/GPL-kompatibel) und Eintrag in `provenance/third-party.md`.

### Die erste Komponente, die im Baum liegt: miniz (MIT)

Ein PNG ohne Kompression ist 1,6 MB groß, und ein Bild, das nicht durch Text passt, ist ein Bild, das
eine Agenten-Sandbox nicht sieht (siehe [13 — Ein Bild, das ein Agent lesen kann](13-agent-bilder.md)).
Deshalb liegt seit dem vierzigsten Schritt fremder Code im Repository: `vendor/miniz/` mit acht
Dateien aus `richgel999/miniz@3.1.2`, MIT.

Was daran GPL-konform ist, in drei Sätzen: MIT ist permissiv und mit GPL-3.0-or-later kompatibel; die
Lizenz **erlaubt** das Einbinden, verlangt aber, dass Copyright- und Erlaubnistext mitgeliefert werden
— das ist `licenses/MIT-miniz.txt`, byte-exakt, geprüft von `check_licenses.py`. Und weil fremder
Code nicht so aussieht wie unserer, steht er unter `vendor/` (kein SPDX-Header, keine
`-Werror`-Regeln) und ist in `vendor/miniz/MANIFEST.json` Datei für Datei mit Hash gepinnt; eine
einzige von uns stammende Zeile (`miniz_export.h`, drei Zeilen, die upstreams CMake selbst schreibt)
ist dort als `authored` ausgewiesen.

## 6. Geschäftsmodell, das zur GPL passt

| Erlösquelle | Warum GPL-konform | Potenzial |
| --- | --- | --- |
| Support-Verträge (Studios) | Dienstleistung | hoch |
| Schulung/Zertifizierung | Dienstleistung | mittel |
| Managed Rendering/Cloud | Serverbetrieb, Code bleibt offen | hoch |
| Hardware-Bundles (Laptops mit vorinstalliertem Sculper) | Distribution mit Quellcode | mittel |
| Spenden/Sponsoring/Förderung | klassisch | mittel |
| Bezahl-Add-ons (GPL) | erlaubt, Code offen | niedrig–mittel |
| „Pro"-Installer/Branding | nur wenn kein Code-Bestandteil eingeschränkt wird | niedrig |

**Nicht möglich:** „Sculper Pro" mit geschlossenen Funktionen. Wer das will, braucht einen
Clean-Room-Neubau (Option C) — mit den in Dokument 02 genannten Kosten.

## 7. Offene Punkte für G1 (Anwaltsprüfung)

1. Fork-Nutzung, GPL-Pflichten, Store-Distribution (Microsoft Store, Steam).
2. Markenrecherche und Anmeldestrategie „Sculper" (Klassen 9, 42) — Vorprüfung liegt vor
   (§4.1.1), Registerrecherche und Ähnlichkeitsbewertung offen.
3. Logo-Originalität (Abstand zum Blender-Logo) — Bewertung des finalen Vektors.
4. Zulässigkeit der Out-of-Process-Plugin-Bridge (Formulierung der Doku, keine
   Linker-Abhängigkeit).
5. Umgang mit Add-on-Lizenzaussagen in unserem Marketplace/Repository.
6. Datenschutz/Telemetrie (DSGVO, opt-in, Datenminimierung, Auftragsverarbeitung).
