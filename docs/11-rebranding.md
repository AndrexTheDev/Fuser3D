# 11 — Systematisches Rebranding auf „Sculper"

Dieses Dokument ist der Runbook für die Umbenennung **der gesamten Anwendung** — heute im
Dokumenten-Repo, später im vollständigen Blender-Baum. Es beschreibt Inventar, Reihenfolge,
Werkzeuge, Prüfungen und die bewussten Nicht-Änderungen.

> **Kontext:** „Fuser3D" war der Arbeitstitel. Es wurde nie öffentlich ausgeliefert; es gibt
> daher **keine Migrationslast** (keine Nutzerprofile, keine Store-Identität, keine
> Zertifikatshistorie). Der Schnitt ist sauber — genau deshalb jetzt, vor dem ersten Build.

---

## 1. Prinzip: eine Quelle, ein Werkzeug, ein Beweis

Ein Rebranding von Hand ist bei einem Blender-Fork nicht beherrschbar (~2 Mio. Zeilen, Assets,
Build-Dateien, Ressourcen, Übersetzungen). Deshalb:

| Baustein | Datei | Aufgabe |
| --- | --- | --- |
| **Wahrheit** | [`brand/brand.json`](../brand/brand.json) | Produktname, Slug, EXE, Namespace, Domains, Pfade, Regelwerk, Denylist, dokumentierte Ausnahmen |
| **Werkzeug** | [`tools/rebrand/rebrand.py`](../tools/rebrand/rebrand.py) | wendet das Regelwerk an, prüft Denylist, schreibt Audit-Report |
| **Test** | [`tools/rebrand/test_rebrand.py`](../tools/rebrand/test_rebrand.py) | 18 Tests: Regelreihenfolge, Wortgrenzen, Binärschutz, Ausnahmen |
| **Beweis** | `brand/rebrand-report.json` | welche Datei wie oft geändert wurde (generiert, eingecheckt) |
| **Gate** | CI: `rebrand.py --check --strict-binary` | Build bricht, wenn der Altname überlebt |

Aufruf:

```bash
python tools/rebrand/rebrand.py --list-rules        # Regelwerk ansehen
python tools/rebrand/rebrand.py --diff              # Was würde sich ändern?
python tools/rebrand/rebrand.py --apply             # anwenden (idempotent)
python tools/rebrand/rebrand.py --check --strict-binary   # CI-Gate
```

## 2. Inventar: was „gesamte Anwendung" umfasst

Zehn Identitätsklassen, jede mit eigener Fundstelle und Prüfung:

| # | Klasse | Beispiele (Alt → Neu) | Fundort | Prüfung |
| --- | --- | --- | --- | --- |
| 1 | Produktname (Prosa/UI) | Fuser3D → Sculper | Doku, UI-Strings, About-Dialog, Splash, Fenstertitel | Denylist-Scan |
| 2 | Slug / Dateinamen | `fuser3d.exe` → `sculper.exe`, `fuser3d_theme.xml` | Build, Installer, Ressourcen | Dateiliste + `strings` |
| 3 | C/C++-Identifier | `fuse_rhi.h` → `sculper_rhi.h`, `FUSER_EEVEE` → `SCULPER_EEVEE`, `namespace fuser` → `sculper` | Quellbaum, CMake-Targets | Compile + API-Diff |
| 4 | Python-Namespace | `bpy.app.fuser_version` → `bpy.app.sculper_version`, `import fuser` → `import sculper`, `fuser_manifest.toml` | `scripts/`, RNA, Extensions | bpy-API-Diff |
| 5 | Pfade / Registry | `%APPDATA%\Fuser3D` → `%APPDATA%\Sculper`, Installationsverzeichnis, Datei-Assoziation | Build-Konfiguration, Installer | Installations-Test auf frischer VM |
| 6 | Domains / URLs | `fuser3d.dev` → `sculper.dev` | Doku, Hilfe-Links, Update-Kanal | Link-Checker |
| 7 | Assets | Logo, App-Icon, Splash, Icons-Atlas, Theme | `branding/`, `release/datafiles/` | visuelle Abnahme, Golden Images |
| 8 | Übersetzungen | `.po`-Dateien enthalten UI-Strings mit Altnamen | `locale/` | `msgfmt`-Lauf, Stichprobe DE/EN |
| 9 | Diagnose / Telemetrie | Crash-Report-Pfad, Symbolserver, Event-Namen | Build, Release-Tooling | Report-End-to-End-Test |
| 10 | Distribution | EXE-Versionsinfo (CompanyName/ProductName), Installer, Store-Metadaten, Code-Signing-Subject | Ressourcen, CI | Signatur prüfen, Eigenschaften-Dialog |

## 3. Reihenfolge (verbindlich)

1. **Regelwerk einfrieren.** `brand.json` reviewen; jede Regel bekommt eine Notiz. Reihenfolge
   ist Teil der Spezifikation (längste/spezifischste zuerst).
2. **Text-Pass.** `--apply` über alle Textdateien. Danach `--check`.
3. **Identifiers-Pass.** Compiler meldet Reste: Build zweimal (Debug/Release) und jede
   Fehlermeldung, die einen Altnamen nennt, ist ein fehlender Treffer.
4. **Asset-Pass.** Logo/Icon/Splash neu erzeugen (Binärdateien werden **nie** automatisch
   verändert — siehe §5). Icons-Atlas neu rendern, `datatoc`-Lauf.
5. **Distribution-Pass.** Versionsressourcen, Installer, Update-URLs, Signatur.
6. **Verifikation.** Paritäts-Gate + Golden Images + frischer Installations-Test.
7. **Audit.** `rebrand-report.json` einchecken, ADR-013 auf „umgesetzt" setzen.

## 4. Verifikation (der Beweis, nicht das Gefühl)

```bash
# 1) Kein Altname in Textdateien, keiner in Binärdateien
python tools/rebrand/rebrand.py --check --strict-binary

# 2) Kein Altname in der gebauten Anwendung
strings build/bin/sculper.exe | grep -iE "fuser|fuse3d" | sort -u   # muss leer sein

# 3) Parität unverändert (die Umbenennung darf nichts Fachliches ändern)
python tools/compat/sdna_hash.py build/bin/sculper.blend --expect sdna/ref-5.2.json
python -m unittest discover -s tools -v

# 4) Frische Installation
#    - Start, Splash, About-Dialog: Name, Logo, Version
#    - %APPDATA%\Sculper existiert, %APPDATA%\Fuser3D nicht
#    - Datei-Assoziation .blend zeigt auf sculper.exe
```

Zusätzlich: Screenshot-Abgleich von Splash und About (SSIM ≥ 0,99 gegen die abgenommene
Referenz), damit „nur Farben geändert" auch stimmt.

## 5. Fallstricke (aus der Praxis, alle vermeidbar)

| Falle | Warum gefährlich | Umgang |
| --- | --- | --- |
| Naives Suchen/Ersetzen von `fuse` | „confuse", „refuse", „diffuse" werden zerstört | Werkzeug ersetzt nur `Fuse `, `Fuse-`, `fuse_`, `FUSE_` — mit Wortgrenzen; Test deckt es ab |
| Reihenfolge der Regeln | `fuser3d` würde sonst zu `sculper3d` | längste Regeln zuerst; Test `test_rule_order_longest_first` |
| Binärdateien (PNG/ICO/`.blend`) | Byte-Ersetzung zerstört Assets | Binärdateien werden übersprungen; eigener Asset-Pass |
| Git-Historie | History-Rewrite bricht Forks/CI | **kein** History-Rewrite; Umbenennung ist ein normaler Commit |
| Case-insensitive Windows-Dateisystem | `Fuser/` → `sculper/` kollidiert mit `Fuser/` | Umbenennung über zwei Schritte (temp-Name) im Baum |
| Code-Signing-Zertifikat (Subject/CN) | enthält Firmen-/Produktnamen | neues Zertifikat vor M7, SmartScreen-Reputation startet neu (30 Tage Vorlauf) |
| Store-App-Identität (Package Family Name) | nachträglich nicht änderbar | vor erster Store-Einreichung entscheiden — hier erledigt |
| `.blend`-interne absolute Pfade | verweisen auf alte Datenverzeichnisse | Datenverzeichnis-Umzug nur in M1, mit Testkorpus; relative Pfade sind unkritisch |
| Übersetzungen (`.po`) | Altname bleibt in UI sichtbar | `grep` über `locale/`, `msgfmt`-Prüfung im CI |
| Telemetrie-Eventnamen | Datenkontinuität bricht, Dashboards leer | Events umbenennen **und** Mapping-Phase dokumentieren (hier: kein Bestand, daher irrelevant) |
| Doku-Links | `fuser3d.dev` → tote Links | Link-Checker im CI (bereits vorhanden) |

## 6. Was ausdrücklich **nicht** umbenannt wird

| Nicht ändern | Grund |
| --- | --- |
| `.blend`-Dateiendung, DNA-Structs, SDNA | Paritäts-Invariante (Dokument 06) |
| `bpy`-API, `bpy.ops`, Node-IDs, Socket-Identifier | Add-on-Kompatibilität |
| Exporter-Optionen und -Formate | Parität der Ausgaben |
| Upstream-Copyrights, `NOTICE`, Cycles-Lizenz | Lizenzpflicht |
| Verweise auf Blender („basiert auf Blender", „kompatibel mit Blender 5.2 LTS") | beschreibende Bezugnahme, Markenrecht (Dokument 07) |
| Pfade innerhalb von `vendor/blender/**` | Compat Core, nur über Patches + ADR |
| `patches/**` | Patch-Serie muss den Upstream-Kontext byte-genau treffen |

## 7. Dokumentierte Ausnahmen der Denylist

Damit das CI-Gate scharf bleiben kann, sind Dateien, die den Altnamen **absichtlich** enthalten,
in `brand.json → legacy.allowed_references` mit Begründung aufgeführt:

| Datei | Begründung |
| --- | --- |
| `brand/brand.json` | ist die Regel-Tabelle selbst |
| `brand/rebrand-report.json` | Audit-Report |
| `tools/rebrand/test_rebrand.py` | Test-Fixtures des Renamers |
| `docs/11-rebranding.md` | dieser Runbook |

Jede weitere Datei auf dieser Liste ist eine Entscheidung, keine Bequemlichkeit — sie braucht
einen Eintrag mit Grund.

## 8. Rollback

Die Umbenennung ist ein einzelner Commit. Rücknahme = `git revert`. Die Regel-Tabelle ist
**nicht** automatisch umkehrbar (aus „Sculper" lässt sich „Fuser3D" nicht rekonstruieren, weil
das Zielwort an mehreren Stellen auch generisch vorkommen kann). Deshalb: vor `--apply` immer
`--diff` prüfen und den Commit klein halten.

## 9. CI-Einbindung

```yaml
# .github/workflows/parity.yml (Auszug, M2)
- name: Brand consistency
  run: python tools/rebrand/rebrand.py --check --strict-binary
- name: Renamer self-test
  run: python -m unittest discover -s tools/rebrand -v
```

Der Check läuft **vor** dem Build: ein falscher Produktname soll keinen Build kosten.
