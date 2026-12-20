# 06 — Kompatibilitätskontrakt

Dieses Dokument definiert, **was „1:1" konkret bedeutet**, und **wie es geprüft wird**. Es ist das
wichtigste Dokument des Projekts: Es verwandelt ein Versprechen in ausführbare Tests.

---

## 1. Der Kontrakt in einer Tabelle

| Bereich | Kontrakt | Prüfmethode | Gate |
| --- | --- | --- | --- |
| **`.blend` lesen** | Jede Datei, die Blender 5.2 LTS öffnet, öffnet Sculper identisch | Korpus aus 200+ Dateien (Blender-Demo-Files, Asset-Bundles, generierte Fälle) → Datenbank-Dump vergleichen | jeder Commit |
| **`.blend` schreiben** | Blender 5.2 LTS öffnet Sculper-Dateien ohne Warnung/Verlust | Roundtrip: Blender → Sculper → Blender, Deep-Compare | jeder Commit |
| **SDNA-Layout** | identisch zur Referenzversion | `sdna_hash`-Vergleich (siehe §2) | jeder Commit |
| **`bpy`-API** | identische Signaturen, Semantik, Fehler | Blenders `tests/python`-Suite + eigene Erweiterungen | jeder Commit |
| **`bpy`-Oberfläche** | keine Klasse, Property oder Operator verschwindet | API-Dump gegen `sdna/bpy-api-5.2.json` (`bpy_surface.py --check`) | jeder Commit |
| **Add-ons** | unverändert installierbar und lauffähig | Korpus: 40 populäre Add-ons, Smoke-Tests | wöchentlich |
| **Extensions** | `blender_manifest.toml` akzeptiert, Repo-Protokoll kompatibel | End-to-End gegen lokalen Testserver | wöchentlich |
| **RenderEngines** | `bpy.types.RenderEngine` unverändert (Sync/Draw/Pass) | Dummy-Engine + echte Engine (LuxCore-Blender) | pro Release |
| **Exporte** | glTF, FBX, USD, Alembic, OBJ, PLY, STL: gleiche Bytes (bis auf Zeitstempel/Metadaten) | Golden-File-Korpus, Hash-Vergleich | jeder Commit |
| **Bilder/Video** | gleiche Formate, gleiche Standardwerte, gleiche Farbpipeline | Render-Vergleich (SSIM ≥ 0,9999 für identische Seeds), Metrik: `tools/bench/compare_images.py` | pro Release |
| **CLI** | gleiche Argumente, gleiche Exit-Codes, gleiche Ausgabe-Semantik | CLI-Konformanzsuite | jeder Commit |
| **Keymaps** | identische Standard-Keymaps | der Diff läuft jetzt in **beide** Richtungen: `tools/compat/keymap_dump.py --check` prüft die Referenz gegen Blender, `gen_default_keymaps.py --check` prüft die generierte Tabelle gegen die Referenz, und `keymap_dump.py --cpp` vergleicht einen Dump, den die Shell aus ihren **eigenen** `Keymap`-Objekten geschrieben hat (`test_default_keymaps --dump`) — Ergebnis: 280 Keymaps / 3.095 Bindings identisch. `--coverage` prüft die 137 Tastennamen gegen das C++-Vokabular | jeder Commit |
| **Node-Systeme** | gleiche Node-IDs, Socket-Identifier, Versionierung | Laden der Node-Asset-Bundles + Geometrie-Nodes-Tests | pro Release |

**Regel:** Jede Zeile hat einen Owner, einen Test und ein Gate. Was nicht geprüft wird, ist nicht
im Kontrakt — und wird auch nicht beworben.

## 2. SDNA-Konformanz: der billigste, härteste Test

Der Upstream-Weg (`cmake --build … --target makesdna`) ist eine Sackgasse: `makesdna` ist ein
eigenes Executable, das gegen `guardedalloc` und `memutil` linkt, also den halben Blender-Baum
braucht. Die Referenz entsteht stattdessen aus dem **ausgelieferten `bpy`-Wheel** derselben
Version — derselbe Code, Minuten statt eines Blender-Builds (Rezept:
[`tools/compat/headless/`](../tools/compat/headless/README.md)).

```bash
# Referenz erzeugen (einmalig, aus dem gepinnten bpy-Wheel 5.2.5)
python3 tools/compat/headless/build_python.py            # CPython 3.13 + zlib nach .toolchain/
python3 tools/compat/headless/stub_libs.py --prepare     # Wheel, Stubs, Abhängigkeiten
eval "$(python3 tools/compat/headless/stub_libs.py --print-env)"
.toolchain/python313/bin/python3.13 tools/compat/make_reference.py   # schreibt sdna/ref-5.2*

# Sculper prüfen
python3 tools/compat/sdna_hash.py build/bin/sculper --expect sdna/ref-5.2.json
```

Der Hash wird **strukturell** gebildet (Typnamen, Feldreihenfolge, Feldtypen, Array-Größen,
Ausrichtung) — nicht über Roh-Bytes, damit Compiler-/Padding-Unterschiede zwischen MSVC und Clang
keine falschen Alarme erzeugen. Zusätzlich prüft ein zweiter Test die **berechneten
Struct-Größen** gegen die Referenz (das ist die eigentliche Gefahr: Padding/`#pragma pack`).

Begleitende Regeln:

1. **Kein neues Feld in einem DNA-Struct.** Neue persistente Daten nur in
   `IDProperty`/Custom-Properties oder in einem separaten Sculper-Datablock, der in Blender
   schlicht ignoriert wird (unbekannte Blöcke sind zulässig).
2. **Versionsnummer nie höher schreiben** als die Referenzversion — sonst verweigert Blender
   die Datei.
3. **Eigene Datei-Endung optional** (`.f3d` = `.blend` mit anderer Endung), aber `.blend` bleibt
   der Standard, damit Dateien austauschbar bleiben.

Der Prüfer liegt im Repo: [`tools/compat/sdna_hash.py`](../tools/compat/sdna_hash.py) inkl.
Unit-Test gegen ein synthetisches DNA-Blob. Die Referenz selbst ist eingecheckt
(`sdna/ref-5.2.json`, `sdna/ref-5.2.blend`, `sdna/ref-5.2-compressed.blend`) — 5.271 Namen,
1.137 Typen, 993 Structs, `structure_hash b6a57c27…`, `layout_hash 5dae3051…`. Ein
Upstream-Update heißt: Version im Rezept erhöhen, Referenz neu erzeugen, Diff ansehen, committen.

## 3. `bpy`-Parität in der Praxis

1. **RNA bleibt generiert.** `makesrna` erzeugt die API aus DNA + `rna_*.cc`. Wir ändern weder
   Generator noch Definitionen.
2. **Blenders eigene Python-Testsuite** wird unverändert ausgeführt (`tests/python/**`), plus
   `--python-exit-code 1`. Ziel: 100 % Pass-Rate. Abweichungen sind Bugreports, keine
   „Akzeptanz".
3. **API-Diff als Test:** `bpy`-Introspektion wird in JSON gedumpt und gegen die Referenz diffed.
   Genau das ist umgesetzt: [`tools/compat/bpy_surface.py`](../tools/compat/bpy_surface.py)
   erzeugt `sdna/bpy-api-5.2.json` — 46 Module, 4.171 Klassen, 18.601 Properties, 1.344 Enums,
   2.837 Funktionen/Operatoren, aufgezeichnet als *Form* (Namen, Property-Typen, Signaturen,
   Enum-Einträge, Typ von Konstanten; keine Docstrings, keine Werte). Zwei Feinheiten: RNA vererbt
   Properties auf jede Klasse — aufgezeichnet wird nur, was eine Klasse selbst deklariert, sonst
   wächst der Dump um ein Vielfaches; und `bpy.ops` wird separat gelaufen, weil `dir(bpy.ops)`
   nur Kategorien zeigt. `--check` schlägt fehl, sobald außerhalb von `sculper.*` etwas
   verschwindet oder seinen Typ ändert.
4. **Fehlerverhalten:** Exceptions, Meldungstexte und `bpy.ops`-Rückgaben werden mitgetestet;
   Add-ons verlassen sich darauf.
5. **Kontextsystem:** `bpy.context` (Area/Region/Edit-Objekt) muss sich identisch verhalten,
   inklusive `temp_override`.

**Neue Funktionen** kommen ausschließlich additiv:

```python
import sculper                      # neu, optional
sculper.perf.governor.set("balanced")
sculper.rhi.stats()                 # dict
bpy.app.sculper_version             # (0, 5, 0)
# bpy.app.version meldet weiterhin die kompatible Upstream-Version
```

## 4. Add-ons und Extensions

| Aspekt | Vorgehen |
| --- | --- |
| Installationspfad | `%APPDATA%\Sculper\<version>\scripts\addons` — Blender-Add-ons funktionieren nach Copy |
| Registrierung | `bpy.utils.register_class`, `addon_utils` unverändert |
| Manifest | `blender_manifest.toml` wird akzeptiert; optional `sculper_manifest.toml` für Zusatzfelder |
| Repositories | Kompatibles Protokoll; Standard-Repo zeigt auf Sculper-eigene Quelle (kein Zugriff auf blender.org-Infrastruktur) |
| Abhängigkeiten | `wheels`/`pip`-Mechanik der Extensions bleibt erhalten (Python 3.13, Windows-x64) |
| Lizenz | Add-ons bleiben GPL-kompatibel (Upstream-Regel, unverändert) |
| Namensraum | `__package__`, `bl_info`, Preferences-Keys bleiben kompatibel |

**Wichtig:** Wir betreiben **keinen** Fork der Extensions-Plattform und greifen nicht auf
Blender-Infrastruktur zu. Add-ons, die ihre Updates über blender.org beziehen, funktionieren
weiterhin, weil sie nur `bpy` nutzen.

## 5. Render-Engine-Schnittstelle

`bpy.types.RenderEngine` ist ein Vertrag mit Sync-/Draw-/Bake-Callbacks, Render-Passes, Shading-
Update und Viewport-Drawing. Er bleibt unverändert, weil er über RNA/DNA läuft. Zwei Konsequenzen:

1. Externe Engines (V-Ray, Octane, LuxCore, Redshift via Bridge) laufen prinzipiell unverändert.
2. Unsere neue Shading-Schicht (Sculper Shading) tritt **als zusätzliche Engine** auf
   (`SCULPER_EEVEE`-Nachfolger), nicht als Ersatz des `BLENDER_EEVEE`-Vertrags. Der Name der Engine
   im UI ändert sich, die API nicht.

Das erlaubt einen geordneten Übergang: In M3–M5 existieren beide Pfade; erst wenn der neue Pfad
alle Golden-Images besteht, wird er zum Standard.

## 6. Exporte: die harte Nummer

Ziel: **byte-identische Ausgaben** (bis auf Zeitstempel, Generator-Strings, Reihenfolge
nichtdeterministischer Maps — alles dokumentiert und normalisiert).

Vorgehen:

1. **Golden-Korpus:** Für jede Export-Art 20 Szenen (einfach, verschachtelt, mit Animation,
   Shape Keys, Materialien, mehreren UV-Sets, Custom Attributes, Sonderzeichen in Namen,
   große Meshes).
2. **Normalisierung:** Zeitstempel, Generator-Version, Pfade, Map-Reihenfolgen werden vor dem
   Hash-Vergleich kanonisiert — sonst rauscht der Test.
3. **Zwei Richtungen:** Import-Korpus (Fremddateien → Sculper → `.blend`-Dump) und Export-Korpus
   (`.blend` → Format).
4. **Fehlertoleranz = 0** bei Struktur; erlaubt sind nur die normalisierten Felder.
5. **Neue Formate** (z. B. ein moderneres glTF-Profil) nur additiv und nie als Standard.

| Format | Modul (Upstream) | Besonderheit |
| --- | --- | --- |
| glTF 2.0 | `io_scene_gltf2` (+ meshopt in 5.2) | Draco/meshopt-Kompression muss identisch sein |
| FBX | C++-Importer/Exporter (5.x) | Binärformat, Versions-Header, Achsenkonvention |
| USD | Hydra/USD-Anbindung | Layer-Struktur, Metadaten |
| Alembic | Ogawa/HDF5 | Cache-Semantik, Zeitbereiche |
| OBJ / PLY / STL | klassisch | Rundung, Normalen, Gruppen |
| Bilder | OpenImageIO | Farbmanagement, Bit-Tiefe, Metadaten |
| Video | FFmpeg | Codec-Presets, Container, Farb-Tags |

## 7. Verhalten bei Konflikt

Wenn ein Zielkonflikt entsteht (z. B. „schöneres Exportformat" vs. Parität), gilt:

1. **Parität gewinnt.** Immer.
2. Die Verbesserung wird als **Option** angeboten (Default: Blender-kompatibel).
3. Jede bewusste Abweichung braucht einen ADR-Eintrag, einen Test, der sie festhält, und einen
   Hinweis in den Release Notes.

## 8. Dokumentierte Ausnahmen (Startliste)

| Abweichung | Begründung | Auswirkung |
| --- | --- | --- |
| Produktname, Logo, Splash, Icons, Theme | Marke | sichtbar, sonst keine |
| `bpy.app.version` bleibt Upstream; `sculper_version` zusätzlich | Add-on-Kompatibilität | keine |
| Standard-Render-Engine heißt anders, API gleich | eigenes Shading | UI-Text |
| Default-Startdatei (Theme, Workspace-Farben) | Marke | Optik |
| Verzeichnisstruktur der Preferences | Marke | Pfad |
| Telemetrie (opt-in, aus per Default) | Produktentscheidung | keine, wenn aus |
| `sculper.*`-Namensraum | additive Features | keine |

Alles andere ist ein Bug.

## Theme-Bytes: das gemessene Layout

Der Feldkatalog (`sdna/btheme-5.2.json`) sagt, welche Theme-Felder existieren; das gemessene
Layout (`sdna/layout-theme-5.2.5-lp64.json`) sagt, an welchem Byte-Offset sie liegen — ermittelt
von gcc über den gepinnten Upstream-Header (`sizeof`/`offsetof` für 19 Strukturen und 405 Felder).
Ein Theme wird als rohe Bytes in `bTheme` geschrieben; ein falscher Offset ist kein Fehler,
sondern eine Farbe an der falschen Stelle. Jeder der 194 gemappten Token-Pfade wird gegen dieses
Layout aufgelöst, bevor irgendetwas geschrieben wird.

```bash
python tools/compat/sdna_layout.py --check
python tools/compat/sdna_layout.py --path tui.wcol_regular.outline
```

### `.blend`-Container: zwei Formate

Seit Blender 5.0 gibt es ein zweites Container-Format (`BLENDER17-01v0500`, 17-Byte-Header,
`LargeBHead8` mit 64-Bit-Blocklängen), und es ist der Standard — die gepinnte Version 5.2.5
schreibt ausschließlich so. `tools/compat/sdna_hash.py` liest beide Formen und meldet, welche
vorliegt; die Fingerprints sind formats-unabhängig. Wer einen eigenen `.blend`-Leser schreibt,
muss beide Header erkennen: ein reiner `BLENDER-v502`-Parser scheitert an jeder 5.x-Datei.
