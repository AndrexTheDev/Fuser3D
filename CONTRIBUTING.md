# Beitragen zu Sculper

Danke für Interesse. Dieses Projekt hat drei Regeln, die über allem stehen. Wer sie bricht,
wird nicht gemergt — unabhängig von der Qualität des Codes.

---

## Regel 1 — Der Kompatibilitätskern ist eingefroren

`vendor/blender/**` (DNA, RNA, `bpy`, Node-Systeme, Modifier, Operatoren, Exporter) wird
**nicht verbessert, nicht aufgeräumt, nicht reformatiert**. Änderungen dort sind nur als
nummerierter Patch unter `patches/` zulässig und brauchen:

1. einen ADR-Eintrag (`docs/03-architektur.md` oder eigene Datei),
2. eine Begründung, warum es ohne Patch nicht geht (Adapter reicht nicht),
3. einen Test, der den Patch absichert,
4. ein Update der Patch-Liste in `NOTICE`.

**Warum:** Jede Abweichung ist ein möglicher Paritätsverlust und ein dauerhafter Merge-Konflikt.
Siehe [`docs/02-strategie-optionen.md`](docs/02-strategie-optionen.md) §4.

## Regel 2 — Marke ist eine Variable, kein Literal

Der Produktname steht **nur** in [`brand/brand.json`](brand/brand.json). Keine neuen Literale
(„Sculper", „sculper", Pfade, Domains) in Quellcode oder Doku-Hardcoding, wo sie generiert werden
können — und niemals der alte Arbeitstitel. Prüfen:

```bash
python tools/rebrand/rebrand.py --check --strict-binary
```

Das Gate bricht den Build, wenn ein Altname in Text **oder** Binärdatei überlebt. Ausnahmen
brauchen einen Eintrag mit Begründung in `brand.json → legacy.allowed_references`
(siehe [docs/11-rebranding.md](docs/11-rebranding.md) §7).

## Regel 3 — Parität ist testbar, nicht behauptet

Jeder PR, der Dateiformate, `bpy`, Add-ons, Exporter oder die CLI berührt, muss die
Paritätstests laufen lassen:

```bash
python -m unittest discover -s tools/compat -v          # SDNA-Konformanz-Werkzeug
python tools/compat/sdna_hash.py <artefakt> --expect sdna/ref-5.2.json
```

Rote Parität = kein Merge. Ausnahmen werden im Kompatibilitätskontrakt
([`docs/06-kompatibilitaetskontrakt.md`](docs/06-kompatibilitaetskontrakt.md) §8) dokumentiert,
nicht im PR-Text.

## Regel 4 — Performance-PRs brauchen Zahlen

Ein PR, der einen Hot Path berührt, enthält:

- Vorher/Nachher-Tabelle (p95, nicht Mittelwert), auf welchem Tier gemessen,
- die Szene aus `bench/` und den Befehl zum Nachvollziehen,
- das Tracy-Capture (als Artefakt verlinkt),
- die Bestätigung, dass `bench/budgets.yaml` eingehalten wird.

„Fühlt sich schneller an" ist kein Nachweis.

---

## Lizenz und Herkunft

- Jede **Quelldatei** beginnt mit `SPDX-License-Identifier: GPL-3.0-or-later`
  (`.py`, `.cc`, `.h`, `.sh`, `.yml`, `.yaml`; Ausnahme: unveränderte Apache-2.0-Teile aus
  Cycles). Reine Datenformate (JSON) können keinen Kommentar tragen — für sie ist
  [`provenance/third-party.md`](provenance/third-party.md) die Angabe. Erzwungen wird beides von
  `tools/legal/check_licenses.py`, nicht von gutem Willen.
- Commits werden mit `git commit -s` signiert (DCO, `Signed-off-by`). Kein CLA nötig.
- Fremder Code nur mit Lizenznachweis + Eintrag in
  [`provenance/third-party.md`](provenance/third-party.md) (Pin + Hash, nicht nur ein Name).
- KI-generierter Code wird im PR als solcher gekennzeichnet (Herkunftsklarheit, nicht Misstrauen).
- Kein Code aus Quellen, die nicht GPL-kompatibel sind (auch keine kopierten Snippets aus
  Foren/Blogs ohne Lizenz).

## Code-Stil

| Bereich | Stil |
| --- | --- |
| C++ (Sculper-Schichten) | C++20, `sculper::`-Namespace, 100 Spalten, `clang-format` |
| C (Compat Core) | Upstream-Stil unverändert, 2 Leerzeichen, `clang-format` |
| Python | `ruff` + `black`-kompatibel (100 Spalten), Typannotationen |
| Namen | Englisch im Code, Deutsch in nutzerseitiger Doku |

Weitere Regeln:

- Keine Literalfarben in `sculper/shell/**` (Theme-Tokens, siehe `branding/theme/tokens.json`).
- Keine Allokationen im Interaktions-Hot-Path (Orbit/Transform/Sculpt).
- Jede Degradation (LOD, Fallback-Renderer) muss sichtbar und abschaltbar sein.

## Pull Request: Checkliste

- [ ] Betrifft nicht `vendor/blender/**` — oder Patch/ADR/Test liegen vor
- [ ] Brand-Gate grün (`rebrand.py --check --strict-binary`)
- [ ] Theme-Artefakte aktuell (`gen_theme.py --check`, falls Tokens berührt)
- [ ] Paritätstests grün
- [ ] Performance-Auswirkung gemessen (oder begründet „keine")
- [ ] Tests für neues Verhalten
- [ ] Doku aktualisiert (Nutzer-Doku **und** Entwickler-Doku)
- [ ] SPDX-Header, DCO-Signatur
- [ ] Keine generierten Artefakte/Binaries eingecheckt

## Melden von Fehlern

- **Paritätsfehler** (Datei/Export/Add-on weicht ab): sofort P0, mit Datei und Schritten.
- **Performance-Regression**: mit Szene, Tier, Messwerten.
- **Sicherheitslücke**: nicht öffentlich, sondern an das im Repo hinterlegte
  Security-Kontakt (wird in M1 eingerichtet).
