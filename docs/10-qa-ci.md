# 10 — QA & CI

Qualität ist hier kein Testteam, sondern eine **Pipeline**. Dieses Dokument beschreibt, was
automatisch geprüft wird, auf welcher Hardware, und was als Release gilt.

---

## 1. Testpyramide

| Ebene | Umfang | Laufzeit | Gate |
| --- | --- | --- | --- |
| Unit-Tests (C++, gtest) | Sculper-Module, Algorithmen, Parser | < 3 min | jeder Commit |
| Python-Tests | Blenders `tests/python` + `bpy`-API-Diff | 10–25 min | jeder Commit |
| Paritätstests | SDNA-Hash, Datei-Roundtrips, Exporter-Golden-Files | 30–60 min | jeder Commit |
| Golden Images | alle Editoren, SSIM-Vergleich (`bench/golden.yaml`, 10 Referenzen) | 20 min (GPU-Runner) | jeder Commit |
| Performance-Vertrag | `bench/budgets.yaml` gegen `check_budgets.py` (ohne Hardware) | < 1 s | jeder Commit |
| Performance-SLOs (Messung) | Szenen × Tier auf Referenzhardware | 25 min (T0-Runner) | nächtlich + pro Release-PR |
| Soak/Stabilität | 8-h-Session, Leck-/Crash-Prüfung | nächtlich | wöchentlich bewertet |
| Fuzzing | `.blend`, glTF, FBX, OBJ-Parser | kontinuierlich | Findings = Bug |
| Manuell/Explorativ | Bedienfluss, Usability | pro Release | Release-Gate |

## 2. Build-Matrix

| Dimension | Werte |
| --- | --- |
| OS | Windows 11 x64 (primär), Windows 10 22H2 (Support-Prüfung) |
| Compiler | MSVC 2022 (Release), clang-cl (Warnungen/Sanitizer) |
| Konfiguration | Release, RelWithDebInfo, Debug, ASAN/UBSAN (clang-cl) |
| RHI-Backend | Vulkan, D3D12, GL (Fallback) |
| Python | 3.13 (Upstream-Stand), eingebettet + frozen modules |
| GPU | Intel (UHD 620 + Iris Xe), NVIDIA, AMD — je ein Gerät im Lab |

Jeder Commit läuft durch: Build (MSVC, Ninja, sccache) → Unit → Python → Parität → Golden Images →
Perf-Kurzlauf. Nächtlich: Soak, Fuzzing, vollständige Perf-Matrix, Vulkan-Validierungsschicht.

**Add-on-Korpus** (`tests/addons/`): Die Behauptung „bestehende Add-ons laufen weiter" ist
entweder gemessen oder Marketing. Vierzig echte Add-ons, jeder auf einen Commit *und* die
sha256 seines Tarballs gepinnt, werden einzeln — ein Prozess pro Add-on, damit das zweite nicht
im veränderten Blender des ersten gemessen wird — über `addon_utils.enable()` geladen und wieder
abgeschaltet. `expect` in `tests/addons/corpus.json` ist die Behauptung; `run.py` ist das Einzige,
was ihr widersprechen darf. Rot ist erlaubt, aber nur deklariert und begründet: `bgl` (seit 4.0
entfernt), fehlende Pakete (`rhino3dm`, `psk_psa_py`), `distutils` (in Python 3.12 entfernt),
`pip install` beim Import. Was als „environment" übersprungen wird, ist eng definiert — ein
`ModuleNotFoundError` für ein Modul, von dem das Projekt weiß, dass es es nicht ausliefert; ein
pauschales „jeder ImportError ist die Umgebung" würde die wichtigste Inkompatibilitätsklasse in
einen Skip verwandeln.

**Bereits aktiv in Phase 0** (`.github/workflows/quality.yml`, ohne Build-Abhängigkeit):

| Job | Prüft | Werkzeug |
| --- | --- | --- |
| Tool self-tests | 758 Python-Tests der Werkzeuge (elf Verzeichnisse, als CI-Matrix je Verzeichnis) | `unittest discover` |
| Keymap-Referenz | 280 Keymaps / 3.095 Bindings: frisch aus den Keymap-Daten des gepinnten `bpy`-Wheels gebaut und gegen `sdna/keymap-5.2.json` verglichen | `tools/compat/keymap_dump.py --check` |
| Key-Vokabular | jeder der 137 Tastennamen aus Blenders Factory-Keymap hat eine Entsprechung im C++-Enum (Tabellenabgleich gegen `keymap.cc`) | `tools/compat/keymap_dump.py --coverage` |
| Add-on-Korpus | 13 mitgelieferte Add-ons laden in `bpy==5.2.5` (nachts: 40, davon 27 gepinnte Dritt-Add-ons mit Tarball-sha256) | `tests/addons/run.py` |
| Blenders Python-Testsuite | 18 Dateien aus `blender/blender@v5.2.5`, jede auf ihren Git-Blob gepinnt: 9 grün, 1 mit fester Baseline (285 RNA-Default-Abweichungen), 1 dokumentiert rot, 6 `needs-harness`, 1 lokal übergangen und im CI gemessen | `tests/python/run.py` |
| Szenen-Korpus | 8 Szenen aus `bench/budgets.yaml` werden gebaut und gegen Plan + `reference.json` geprüft (Dreiecke, Objekte, Materialien, Lichter, Knochen, Keyframes, Bilddaten, Dateigröße); 2 davon mit Grund bei 1 % (3 GB RAM hier) | `bench/scenes/run.py` |
| Exporter-Golden-Files | 9 Szenen × 5 Formate: kanonisierte Hashes der Referenz-Exporte, Abweichung mit Datei, Byte-Größe und Zählern; der glTF-Export läuft lokal mit `ctypes`-Shim, im CI ohne — dieselben Hashes, sonst rot | `tests/exporters/run.py` |
| Umgebungsrezept | venv, CPython 3.13 (mit zlib), `bpy`-Wheel + Abhängigkeiten vorhanden und importierbar | `restore.py --check` |
| Fortschrittsschätzung | Gewichte == Wochen × Team der Roadmap, jede Zeile an vorhandene Artefakte gebunden, **und** die §1.1-Tabelle ist genau das, was ein frischer Lauf misst (`--write` schreibt sie) | `progress.py --check` / `--write` |
| Namensverfügbarkeit | PyPI/npm/GitHub: frei/vergeben/unbekannt je Kandidat (Netz, nicht im CI-Gate) | `check_names.py` |
| Release-Preflight | Artefakte vorhanden, Zertifikat konfiguriert, Checkliste vollständig (Tag-Job) | `release.py --check` / `--plan` |
| Release-Workflow | Trigger nur auf Tags, `preflight` vor `sign`, `verify` vorhanden, keine Zertifikate im Klartext | `test_release.WorkflowTest` |
| Golden-Image-Metrik | SSIM-Definition (Luma, Gauß-Fenster 7, σ 1,5), Toleranzen aus `bench/golden.yaml`, „pending" ≠ grün | `compare_images.py` / `test_compare_images` |
| Brand consistency | kein Altname in Text/Binärdateien | `rebrand.py --check --strict-binary` |
| Theme artifacts | Header/JSON == Tokens | `gen_theme.py --check` |
| Presets | `CMakePresets.json` == Brand + Lock | `bootstrap.py --write-presets` + `diff` |
| Doku-Links | relative Links auflösbar | `check_links.py` |
| SPDX | Header in allen Quelldateien (`.py`, `.cc`, `.h`, `.sh`, `.yml`/`.yaml`, inkl. `tests/` und `.github/workflows/`), 282 Dateien | `tools/legal/check_licenses.py` |
| Herkunft | jede in einem Manifest gepinnte fremde Datei steht mit Pin + Hash im Register | `check_licenses.py` (`check_provenance`) |
| Zahlen | die dokumentierten Check-Zahlen == das, was die Binaries ausgeben | `tools/docs/check_counts.py --check` |
| Python-Richtigkeit | Pyflakes-Klasse (unbenutzte Namen, Neudefinitionen, Tippfehler in Namen) plus die Fehlerregeln B/PLE/PLW (verschluckter Exit-Status, überschriebene Schleifenvariable, stilles `zip`-Kürzen, `raise` ohne Ursache) — analog `-Werror`, weiterhin ohne Stilregeln | `ruff check --select F,E9,B,PLE,PLW` |
| Typen | mypy über `tools/` (70 Module): Produktionsmodule müssen bei **0** Fehlern stehen, Testmodule dürfen nur Schulden tragen, die in `tools/quality/mypy_baseline.json` eingefroren sind — jede Erhöhung ist rot. Der Bestand fiel damit von 328 auf 0: 27 Fehler im Produktionscode (Instanzattribute, `Optional`-Werte, falsche Signaturen) und 301 in Tests, meist `cls.x`, das nur `setUpClass` setzt | `tools/quality/mypy_gate.py --check` |
| Sanitizer | die C++-Suite unter ASan+UBSan+LSan, keine UB, kein Leck | `make -C sculper/tests test` mit `-fsanitize=address,undefined` |
| Zweiter Compiler | dieselbe Suite mit `clang++` statt `g++`, dieselben Zahlen | `make -C sculper/tests test CXX=clang++` |
| C++-Kern | 43.687 Checks (Governor 99, Geometrie/Mesh 378, Geometrie/Pipeline 542, Geometrie/Cluster 5.307, Geometrie/LOD 1.966, Shading/Material 6.913, Plugins/Host 374, Plugins/Pipe 68, Plugins/Watchdog 440, Plugins/Sandbox 59, Plugins/Isolation 63, Geräteklassifikation 43, Residency 60, PSO-Cache 76, Headless-Gerät 78, Frame-Graph 62, Barrieren 113, Transienten 151, Submission 114, Scheduling 88, Frame-Pipeline 126, Overlay 83, GPU-Timing 99, Draw-Layer 186, Text 146, Eingabe/Keymaps 465, Eingabe/Gesten 93, Skalierung 1.397, Skalierung/Reflow 148, Skalierung/Editor-Layout 511, Outliner 2.773, Properties 4.050, Viewport 680, Nodes 4.936, Timeline 2.740, TrueType 915, Text/Font-Adapter 248, Text/SDF 1.365, Eingabe/Plattform 324, Eingabe/IME 523, Eingabe/Tablet 111, Eingabe/3D-Maus 46, Eingabe/Standard-Keymaps 1.208, Theme-Zuordnung 1.168, Theme-Writer 1.373, Update-Oberfläche 124, Upscaling 38, Dreiecksindex 33, Plugin-Profil 281, Datei-Broker 144, Plugin-Start 24, Plugin-Sitzung 52, Plugin-Prüfung 79, Plugin-Deskriptor 155, Selbstprüfung 49) | `make -C sculper/tests test` |
| Barrieren | Read-after-read kostenlos, Write-after-write synchronisiert, erster Gebrauch ohne Barriere, Zustand pro Ressource | `test_barriers` |
| Frame-Graph | Abhängigkeitsreihenfolge unabhängig von der Deklaration, transitives Culling, Zyklus/Doppelschreiber/fehlende Ausgabe abgelehnt | `test_frame_graph` |
| Headless-Gerät | Handles werden bei Eviction tot statt baumelnd, Pinning führt zur Ablehnung mit Grund, Budget aus der Geräteklasse, deterministische Statistik | `test_null_device` |
| PSO-Cache | Treffer nur für fertige Pipelines, LRU ohne laufende Kompilierung, Blob deterministisch und versioniert | `test_pso_cache` |
| Residency | LRU/Priorität/Größe in dieser Reihenfolge, Pinning, Ablehnung vor jeder Eviction, feste Tabelle, Determinismus | `test_residency` |
| Geräteklassen | die vier Laborgeräte aus Dokument 04 §5.1 fallen in T0/T1/T2 wie dokumentiert; Safe Mode für OpenGL-only, < 512 MB und Quirk-Treiber | `test_device_profile` |
| Transienten | zwei Ziele ohne gemeinsame Lebenszeit teilen eine Textur, gleicher Zustand wird nur bei passender Größe geteilt, eine Ablehnung ist ein ungültiges Handle statt einer kleineren Textur | `test_transients` |
| Submission | Barrieren nur für laufende Pässe, Access-Deklaration muss zur Graph-Kante passen, ein abgelehnter Pass bekommt weder Body noch `end_pass` | `test_submit` |
| Scheduling | Pflicht-Pässe laufen auch über Budget (Overrun wird gemeldet), optionale nach Priorität, nie ein Verbraucher ohne Erzeuger, Ergebnis in Graph-Reihenfolge | `test_schedule` |
| Frame-Pipeline | Vorstellung in `begin`-Reihenfolge, ein gescheiterter Recording-Lauf gibt den Slot zurück, jeder Frame geht an genau einen Worker | `test_async_frame` |
| Update-Oberfläche | Das Panel als **View-Modell**: es zeigt, was der Updater entschieden hat, und entscheidet nicht selbst — mit zwei Ausnahmen, die ein Aufruferfehler nicht auf den Bildschirm bringen darf: ein Angebot, das nicht neuer als die laufende Version ist, wird verweigert, und „fertig zum Installieren" gibt es nur mit **verifizierter Signatur**. Der Fortschritt läuft nur vorwärts (rückwärts wird ignoriert und gezählt, über das Ziel geklemmt), ein vorzeitiges Ende ist ein `size`-Fehler, „Installieren und neu starten" wird bei laufender Anwendung verweigert (mit Satz statt Klick, der nichts tut), „diese Version überspringen" gilt nur für diese Version in dieser Sitzung, und ein Patch, der mindestens so viel kostet wie das Paket, wird nicht als Ersparnis gezeigt — dieselbe Regel wie im Updater | `test_update_surface` |
| Upscaling | Die **CPU-Referenz** des Filters, gegen eine analytische Wahrheit statt gegen ein Gefühl: eine konstante Fläche bleibt unter beiden Pfaden bit-genau konstant, 1:1 gibt die Quelle unverändert zurück, `sharpness = 0` ist ein bit-exakter No-Op, und über eine harte 2×-Kante bleibt der größte Nachbar-Sprung bei **1,000** (bilinear 0,500) — die Kante bleibt eine Kante. Der Kernel ist **Catmull-Rom mit Klemmung auf die 4-Nachbar-Range**, nicht Lanczos: Lanczos schoß ohne Clamp bis −0,25 unter den dunklen Wert, also ein dunkler Hof statt einer schärferen Kante; mit dem Clamp ist Ringing **unmöglich**, nicht bloß unwahrscheinlich, und das prüft der Test an jedem Pixel der Szene. Gegen die box-gefilterte Wahrheit (256×192 → 128×96 → zurück) liegt der mittlere Fehler bei **0,00903 (bilinear) vs. 0,00811 (kantenadaptiv)**, also 1,11× besser; der RMS desselben Laufs steht als Note daneben (0,04036 / 0,04716), weil er die Kantenfehler quadriert und deshalb den Filter belohnt, der am meisten weichzeichnet — er ist bewusst **nicht** das Kriterium. Dazu: 1,5×-Faktor (1280×720 → 1920×1080), Determinismus, und die Fehlermetriken verweigern einen Größen-Mismatch mit einem negativen Wert statt mit einer Zahl, die gut aussieht | `test_fsr` |
| Dreiecksindex | Der BVH unter der LOD-Fehlermessung, und die einzige Zusage, die zählt: **dieselbe** Distanz, nicht eine ähnliche. 1.500 Proben gegen eine Brute-Force-Schleife über 7.200 Dreiecke, Gleichheit **bit für bit** statt Toleranz — ein Index, der „nah genug" liegt, wäre ein zweiter Algorithmus unter dem Namen des ersten. Die Kürzung darf nichts verlieren: gekürzt wird nur, wenn die Box schon weiter weg ist als der beste Treffer (strikt größer, damit ein Punkt **auf** der Box noch besucht wird — sonst fiele genau das Dreieck weg, das die Distanz 0 erzeugt), und alle 800 Gitterecken antworten exakt 0. Dazu: derselbe Mesh baut zweimal **denselben** Baum (Vergleich von Knoten, Grenzen, Reihenfolge — Median-Split mit Tie-Break über den Originalindex statt `nth_element`, das je nach Standardbibliothek anders partitioniert und damit Timings unvergleichbar macht), jedes Dreieck liegt in genau einem Blatt, ein Blattbudget von 1 und von 64 antworten gleich, entartete (flächenlose) Dreiecke sind Geometrie und kein Sonderfall, ein Soup mit Länge ≠ 3·n verliert den Rest statt über das Ende zu lesen, und die Arbeit wird **gezählt statt gemessen**: 0,66 % der Dreiecke pro Probe bei 7.200, **0,027 %** bei 250.632 (3.675× weniger) — eine Zeitangabe würde die Maschine prüfen, auf der die Suite gerade läuft | `test_tri_index` |
| Plugin-Profil | Die Policy, die ein Plugin **verdient** — abgeleitet aus seinem Manifest statt eine für alle. Vier Regeln, jede einzeln prüfbar: (1) **schmal, und beweisbar schmaler** — das Profil startet beim gemeinsamen Default und *nimmt weg*; die Suite prüft die Teilmengen-Eigenschaft über **alle 31** vergebbaren Capability-Kombinationen, nicht über drei Beispiele; (2) **mehr deklarieren heißt nie weniger Zugriff** (monoton über alle Teilmengen-Paare) — sonst wäre der billigste Weg zu mehr Rechten eine überflüssige Angabe, und Autoren würden lernen zu übertreiben; (3) **was nicht vergeben werden kann, wird verweigert statt still gestrichen**: `kNetwork` existiert im Protokoll, dieser Build hat keinen Socket-Broker, also gibt es ein Nein mit Satz — ein Plugin, das glaubt, es dürfe, und dann am Kernel scheitert, sieht aus wie ein Host-Fehler; (4) **ein Plugin, das nichts darf, startet nicht** („no capabilities declared" ist die Zeile, die der Autor lesen soll). Nur Capabilities, die einen Cache erzeugen (`kGeometry`, `kShading`), bekommen das Scratch-Verzeichnis; Scene-Read/Write und Panel rechnen mit dem, was der Host reicht. Ein leeres Scratch-Verzeichnis ist kein Fehler, nur ein Cache, den es nicht gibt, und `deny_network` + `require` sind in **jedem** vergebenen Profil an. Die **Montage** (`plan_launch`) macht daraus die Startentscheidung: Profil + Grants → Policy, und bei einer Ablehnung eine **leere** Policy statt einer Default-Policy — ein Aufrufer, der `ok` ignoriert und nur `reason` liest, kann dann trotzdem nicht starten | `test_plugin_profile` |
| Datei-Broker | Der **eine Durchgang** durch eine Allowlist, und warum der Host den Dialog besitzt: ein Dialog im Plugin ist ein Dialog, der sich skripten lässt. Fünf Regeln, jede mit eigenem Test: (1) eine Anfrage, die einen Pfad **nennt**, wird **ungelesen** verweigert — der Broker `stat`et ihn nicht und zeigt ihn nicht, denn „existiert diese Datei" ist bereits die Beobachtung, die die Allowlist verhindern soll; der Dialog wird nachweislich null Mal gerufen; (2) ein **Abbruch** ist eine Ablehnung und kein leerer Pfad, und ein Broker ohne UI vergibt nichts statt etwas Plausibles; (3) ein Grant ist **eine Datei mit Verbrauch** — ein falscher Zugriffsmodus wird abgelehnt, *ohne* das Budget zu verbrauchen (sonst: „einmal ging es, dann fragt es wieder"); (4) der gespeicherte Pfad ist der **aufgelöste**, zum Zeitpunkt der Vergabe: ein danach umgehängter Symlink kann das Grant nicht umleiten — der Grant nennt die Datei, die der Nutzer gesehen hat, nicht den Link, den er geklickt hat; (5) das Plugin erfährt den Pfad **nie** — nur Handle und Anzeigename, und ein Handle wird nie wiederverwendet. (6) die Bytes fließen über einen **Stream**, den der Broker öffnet: das Plugin nennt Handle und Offset, nie eine Datei — ein Offset weit hinter dem Ende ist eine kurze Lesung und kein Fehler, ein Schreib-Stream zählt seine Bytes (nicht seine Offsets) gegen ein Limit, damit „einmal 64 MiB" nicht durch Umsetzen auf Offset 0 beliebig oft geht, und ein **widerrufenes Grant schließt seine Ströme** (ein Strom, der sein Grant überlebt, wäre ein Dateihandle, das die Policy nicht mehr deckt). Dazu: `policy_with_grants` legt die vergebenen Pfade zur Policy (nur hinzufügen, nie doppelt, `deny_network`/`require` unberührt), ein erschöpftes Grant verlängert nichts, und `revoke_all` hinterlässt eine Policy wie vorher | `test_file_broker` |
| Plugin-Start | Die eine Zeile zwischen Entscheidung und Prozess, und warum sie eine Funktion und keine Host-Zeile ist: die drei Zeilen im Host hätten einen Aufrufer, der `plan.ok` an vier Stellen prüft und an einer vergisst. `launch_plugin` prüft selbst: (1) ein **abgelehnter Plan erreicht `spawn` nie** — das Programm wird nicht einmal angesehen, damit eine Ablehnung im Log nicht wie ein fehlgeschlagenes `exec` aussieht (geprüft mit einem Programm, das es nicht gibt: wäre `spawn` gerufen worden, stünde „no such file" im Feld); (2) ein handgebauter Plan mit `ok = true` und **leerer Policy** wird abgelehnt — das ist die Form eines Bypasses, und er bekommt denselben Satz wie ein Plugin ohne Capabilities, weil dieselbe Situation: nichts entschieden; (3) ein Startfehler wird **in den Worten des Betriebssystems** gemeldet statt in einer eigenen Floskel, weil „konnte nicht starten" den einzigen Satz wegwirft, der sagt warum. Und der Gegenbeweis läuft: `plugin_echo` startet unter der abgeleiteten Policy, und der Isolationsbericht des Kindes wird gegen `isolation_available()` geprüft — ohne Isolation gibt es eine Notiz statt einer Behauptung. Auf macOS gilt dieselbe benannte Ausnahme wie in der Sitzung: stirbt das Kind kurz nach dem `exec` an SIGABRT, ist das eine Notiz und kein Fehler — dieselbe Erkennung, dieselbe Beweislage (M7); auf jeder anderen Plattform bleibt ein totes Kind an dieser Stelle ein echter Fehler | `test_launcher` |
| Selbstprüfung | Das erste, was in diesem Baum ein **Programm** ist statt einer Bibliothek — und was es über sich selbst beweisen kann, ohne Fenster. `sculper --self-check` lädt das Theme, mit dem die Anwendung starten würde, und prüft es gegen die generierten Tabellen; die stärkste Zeile ist „bytes identical to this build's writer": eine Tokens-Änderung, die nicht nach `btheme.bin` regeneriert wurde, scheitert **hier** statt als ein Panel in der falschen Farbe einen Monat später. Der **Leser** ist das Gegenstück zum Writer und lehnt ab statt zu raten: ein zu kurzes Bild wird verweigert (nicht aufgefüllt — sonst liest jedes Feld hinter dem Ende, was der Allokator dagelassen hat), ein 64-Byte-Name ohne Terminator ist ein Befund (sonst zeigt der `string_view` in die nächsten 4 KB), ein Offset außerhalb des Bildes wird gezählt statt gelesen, und ein **Verzeichnis** ist ein Fehler mit Satz statt einer Ausnahme (libstdc++ wirft aus `underflow`; ein Selbsttest, der dort abstürzt, meldet gar nichts). Jeder der sechs Befunde hat einen eigenen Test, inklusive „ein geändertes Byte wird gefunden und **benannt**" (Offset 2248) und „ein fremdes Theme wird als fremd erkannt". Dazu: 194 Zuordnungen gehen durch den Leser und wieder heraus, ohne eine Abweichung | `test_app` |
| Overlay | Perzentil als tatsächlich gemessener Wert (Nearest-Rank), kein Alloc pro Zeile, zu lange Zahl wird abgeschnitten statt zu überlaufen | `test_overlay` |
| GPU-Timing | Ergebnisse kommen später, ein verlorener Slot wird gezählt, rückwärts laufende Zeitstempel werden abgelehnt | `test_gpu_timing` |
| Regler-Simulation | kein Pumpen in 7 Szenarien + Pendel-Gate | `make -C sculper/tests sim` |
| Standalone-Build | `sculper/` baut ohne Upstream-Baum | `cmake -S sculper` + `ctest` |
| Plugin-Sitzung | Die Startsequenz einmal statt fünfmal. `test_pipe`, `test_launcher` und `test_supervisor` bauen jeweils von Hand nach, was ein Host tut: Prozess starten, HELLO lesen, Handshake führen, dann erst rufen. `PluginSession` ist genau das als ein Objekt, und der Test prüft die Zusagen, die nur *über* der Sequenz existieren: (1) **ein abgelehnter Plan startet keinen Prozess** und ein Call danach sagt `kNotReady` statt zu hängen; (2) ein echter `plugin_echo` wird gestartet, meldet sich, verhandelt, und 64 Bytes gehen durch den Prozess und kommen inkrementiert zurück — die Session kennt seine fünf Capabilities, weil sie sein HELLO gelesen hat; (3) ein zu großer Payload wird **vor dem Senden** abgelehnt, und der Aufrufer erfährt *welche* Ablehnung es war (`kTooLarge`, nicht „noch offen" — der Host kann für einen Call ohne Id nicht antworten, also liest die Session den Zähler, der sich bewegt hat), die Session bleibt danach benutzbar; (4) ein stummes `plugin_echo` (`mute`) läuft in die Call-Deadline (`kTimeout`, als Fehler gezählt) statt in einen Hänger; (5) ein Prozess, der stirbt, bevor er sich meldet, wird in Millisekunden als **gestorben** gemeldet, ein Prozess, der lebt und schweigt (`/bin/cat`), nach der HELLO-Deadline als **Deadline** — die beiden Sätze sind der Unterschied zwischen „kein Plugin" und „hängt", und beide werden gemessen, nicht behauptet; (6) zwei Sessions auf dasselbe Programm sind zwei Prozesse, und das Schließen der einen lässt die andere weiterrufen; `close()` zweimal ist kein Fehler, weil der Destruktor es auch tut — und es ist auch keine *zweite* Antwort: der beobachtete Exit-Code bleibt derselbe. Was dabei ausdrücklich **nicht** behauptet wird, ist `exit_code == 0`: unter einem Sanitizer scheitert die Leak-Prüfung *im Kind* und das Kind endet mit seinem eigenen Code, was ein echter Exit-Code ist. Der Plan ist dabei die **Erlaubnis** und die Ankündigung nur eine Behauptung: `Host::require_capabilities` bekommt die Menge aus dem Plan, und ein HELLO, das mehr ankündigt, wird abgelehnt, bevor ein Call möglich ist (`unrequested_capabilities` zählt, wie viele es waren; `capabilities()` bleibt leer, `ready` bleibt falsch). Ohne diese Zeile entscheidet das Plugin selbst, welche Anfragen der Host für es ausführt - die Policy regelt Dateien und Sockets, nicht die Capability-Maske. Ein Test: Deskriptor sagt „geometrie", Plugin meldet fünf → `open` scheitert mit dem Satz und **vier** nicht gewährten Rechten, und der Call danach ist `kNotReady`. Geprüft wird, dass der Prozess weg ist und die Antwort stabil bleibt. **Auf macOS** werden die Startfälle namentlich übersprungen, solange ein Plugin unter `sandbox_init` im Loader mit SIGABRT stirbt (Befund und Beweislage in [08 — Roadmap](08-roadmap.md), M7); der Grund steht in der Ausgabe, die Zahl der Checks ist auf macOS kleiner | `test_session` |
| Plugin-Deskriptor | Die Datei, die ein Plugin-Autor schreibt, und **jede** Art, sie abzulehnen: das Grammatik-Teilmenge (ein Objekt, flache Schlüssel, Strings, ganze Zahlen, Arrays von Strings) mit einer Grenze pro Konstrukt — verschachtelte Objekte, Fließkomma, `true`/`false`/`null`, Kommentare, einfache Anführungszeichen, Komma am Ende, BOM, Steuerzeichen im String, Unicode-Surrogate als Escape, Text nach dem Objekt, doppelter Schlüssel. Dazu die Semantik mit eigenem Satz pro Verstoß: `schema` als Zahl und nur 1, `id` (klein, 1..128, erlaubte Zeichen, **eigener Satz für Großbuchstaben**), `name` (1..64 druckbar, keine Randleerzeichen), `version` (drei Zahlgruppen), `capabilities` (nicht leer, bekannt, nicht doppelt). **Ein Tippfehler wird benannt, nicht geschluckt**: `"capabilties"` bekäme sonst „keine Capabilities“ und damit ein Plugin ohne Rechte, `"scene_read"` still weniger Rechte als gemeint — beide mit Vorschlag über die Editierdistanz. Und die Grenze zwischen Deklaration und Gewährung: `network` darf in der Datei stehen, der Plan verweigert es trotzdem. Die Prüfung läuft gegen den echten Dateiweg (`read_descriptor`), nicht nur gegen Bytes | `test_descriptor` |
| Plugin-Prüfung | Der Weg vom Kommandozeilenargument (oder der `plugin.json` daneben) zum laufenden Plugin, und die vier Antworten, auf die ein Skript verzweigt: **0** angenommen (gestartet, angekündigt, verhandelt, ein Call wirklich beantwortet, gestoppt), **1** das Plugin hat sich danebenbenommen (spricht nicht, antwortet nicht), **2** nichts ist gelaufen (Plan verweigert, Plugin behauptet mehr als gewährt, Pfad fehlt, Argument falsch). Die Unterscheidung 1/2 ist die, die dem Autor hilft: 2 heißt „Deskriptor und Programm sind sich uneinig“, 1 heißt „das Plugin ist da und innen kaputt“. Geprüft wird die Vokabel (sechs Namen, jeder einzeln zurückgelesen, ein Tippfehler wird **benannt** statt still zu weniger Rechten zu führen, eine leere Liste ist nicht „alles“) und jede der vier Antworten end-to-end gegen `plugin_echo`; der Fall „mehr behauptet als gewährt“ liefert den Satz der Sitzung mit der Zahl der nicht gewährten Rechte. Im CI ruft der Job das **Binary** auf, nicht den Test: fünf `--capability`-Aufrufe und vier über die Datei daneben, jede Antwort einmal provoziert. Zwei Deklarationen, die sich widersprechen, werden abgelehnt („a declaration has one source“) statt still eine zu wählen | `test_plugin_check` |
| Das Programm selbst | `sculper` wird gebaut und **ausgeführt**, mit den Rückgabecodes, auf die ein Skript verzweigt: 0 für die Selbstprüfung, 0 für `--version`, 2 für „kein Fenster in diesem Build", 2 für ein unbekanntes Argument, 1 für ein Theme, das nicht das Theme ist, und dazu der zweite Modus ohne Fenster: `--plugin-check PATH --capability LIST` startet ein Plugin unter seinem Plan, verhandelt, ruft es einmal und stoppt es (0/1/2 wie oben). Ein Argumentparser, den niemand startet, ist ein Parser, der irgendwann nicht mehr läuft | `make -C sculper/tests app` + elf Aufrufe |

**Zwei weitere Fehlerklassen, die nur im CI existieren — beide im November 2026 gefunden, beide
jetzt zu:**

1. **Fehlende Systemwerkzeuge.** Der MSIX-Gate fragte ImageMagick nach den Pixelmaßen der
   Kacheln; auf `ubuntu-latest` ist ImageMagick nicht installiert, also hieß es „asset StoreLogo is
   not a readable PNG" — obwohl die sieben Dateien in Ordnung waren. Die Maße stehen in acht Bytes
   im PNG-Kopf und werden jetzt dort gelesen. Ein Gate, das ein externes Programm zum Lesen eines
   Headers braucht, prüft den Runner, nicht das Artefakt.
2. **MSVC-Deprecations unter `/WX`.** `std::fopen` ist bei MSVC `C4996`, und mit Warnungen als
   Fehler ist das ein Buildfehler — auf Linux und macOS nicht. Die beiden Theme-Tests lesen ihre
   Referenz jetzt mit `std::ifstream`. `_CRT_SECURE_NO_WARNINGS` wäre die Abkürzung gewesen und
   hätte genau die Warnungsklasse abgeschaltet, die den Fehler gefunden hat.

**Und die Lehre daraus für die Sichtbarkeit:** Eine Job-Bezeichnung, die „Tool self-tests" heißt,
verschweigt, welches der elf Verzeichnisse gebrochen ist. Die Selbsttests laufen deshalb als
Matrix (ein Job je Verzeichnis), und fehlgeschlagene Tests sowie Compilerfehler werden als
GitHub-Annotationen erneut ausgegeben (`::error title=…::…`) — die Antwort steht dann am Pull
Request statt in einem Log.

**Eine Fehlerklasse, die nur im CI existiert:** Tests, die grün sind, solange die Arbeitsumgebung
existiert. `cross_compile.py` gab für einen falsch geschriebenen Zielnamen `1` („installiere die
Toolchain") statt `2` („unbekanntes Ziel") zurück — auf jedem Entwicklerrechner steht `.toolchain/`,
im `gates`-Job nicht, also schlug der Test genau dort fehl. Gegenprobe ist jetzt ein **frischer
Clone** (`git clone` nach `/tmp`, `unittest discover` je Verzeichnis), nicht der eigene Arbeitsbaum;
der Regressionstest versteckt `zig` Absicht.
| Lizenztexte | GPL/Apache byte-exakt, Hashes + Marker, kein „später" | `check_licenses.py` |
| SPDX-Header | First-Party-Quellen deklarieren Lizenz + Copyright | `check_licenses.py` |
| Logo-Artefakte | SVG-Text == Generator (Farbe + Mono), Raster-Abweichung ≤ 1 % | `render_logo.py --check` |
| Wortmarke | SVG == Generator, Glyphen-Herkunft gepinnt, Abweichung ≤ 1 % | `render_wordmark.py --check` |
| MSIX-Identität | Manifest == `identity.json`, `runFullTrust`, `.blend`, 7 Kacheln in Sollmaßen | `msix.py --check` |
| MSIX-Kacheln | Maße exakt, Raster-Abweichung ≤ 1 % | `render_assets.py --check` |
| Installer-Skript | 20 Eigenschaften, die ein Installer jahrelang falsch machen kann, ohne dass es jemand merkt: die **AppId** ist die aus `packaging/installer/identity.json` (eine neue AppId macht aus jedem Update eine zweite Installation), **keine Adminrechte** im Standard (`PrivilegesRequired=lowest`, Wahl per Dialog), 64 Bit, Mindest-Windows == Identität, Uninstall-Eintrag mit Icon und Version, `CloseApplications=yes`, Signierwerkzeug == Identität und derselbe Zeitstempeldienst wie `sign.py`, die Version kommt aus `SCULPER_VERSION` (keine festgeschriebene Zahl), die **`.blend`-Zuordnung wird angeboten und nicht genommen** (OpenWithProgids + unmarkierte Aufgabe), die Deinstallation fasst `{userappdata}` nicht an, die Dateiliste ist generiert, Icon und Lizenz existieren, zwei Sprachen, und die MSIX-Warnung steht im Code. Jede Regel ist per Mutation getestet: Skript kaputtmachen, Regel muss anschlagen | `installer.py --check`, `test_installer.py` |
| Installieren und Deinstallieren | Drei Schritte auf einem frischen Windows-Runner, mit den Stub-Binaries des Jobs: `/VERYSILENT` in ein leeres Verzeichnis, dann jede Zusage des Skripts geprüft (Dateien, Startmenü-Verknüpfung, Uninstall-Eintrag, `sculper://`-Schema, „Open with" für `.blend` — und **nicht** der Standardhandler, weil die Zuordnung nur angeboten wird), dann deinstalliert und geprüft, was **weg** sein muss (Dateien, Verknüpfung, Uninstall-Eintrag, Klassen-Keys, `InstallDir`/`Version`) und was **bleiben** muss (`%APPDATA%\Sculper` und der Kanal). Der Uninstaller läuft aus `%TEMP%`, deshalb wird auf die *Arbeit* gewartet und nicht auf den Prozess | Job `installer` |
| Signaturprüfung läuft | echter `signtool`, echtes `verify /pa`: der Windows-Job signiert den Installer, den er selbst gebaut hat, mit einem **Wegwerf-Zertifikat** und lässt ihn verifizieren. Danach prüft `signature_probe.py` dieselben drei Fälle durch die Codebahn des Updaters (signed → angenommen und bereitgestellt; Bytes hinter der Signatur → verweigert; nie signiert → verweigert), und **nichts Unverifiziertes bleibt liegen**. Das Zertifikat lebt nur für den Lauf und nur im Maschinen-Store: der Benutzer-Root-Store wartet auf einen Dialog, den ein Runner nicht hat | Job `installer` |
| Installer baut | echter Inno-Setup-Compiler (`ISCC`) auf einem Windows-Runner, mit Stub-Binaries und `/DSkipSigning` — dass die Regeln stimmen, sagt der Prüfer; dass das Skript **compiliert**, kann nur der Compiler sagen | Job `installer` |
| Updater: Kanäle | Eine **stable**-Installation wird nie auf beta/nightly gezogen (nur mit ausdrücklichem Opt-in), eine nightly darf nach beta und stable, eine beta nicht nach nightly, und ein Kanalwechsel nach oben vergleicht die **Basisversion**, nicht das Prerelease-Label (semver ordnet `beta` vor `nightly` — als Release-Reihenfolge ist das falsch) | `test_updater.DecideTest` |
| Updater: Versionen | `0.9.0-beta.2` < `0.9.0-beta.10` < `0.9.0`, Zahlen vor Wörtern, kürzere Prerelease älter, Build-Metadaten ordnen nicht — und Gleichheit folgt derselben Ordnung, sonst installiert der Updater denselben Build ewig neu | `test_updater.VersionTest` |
| Updater: Download | Prüfsumme **über den ganzen Strom**, Größe == Ankündigung, `http` wird verworfen (nur `https`/`file`), und bei jedem Fehlschlag bleibt weder Zieldatei noch `.part` zurück | `test_updater.StageTest` |
| Delta-Format | Ein Patch ist entfernte Eingabe: der Test baut ihn **von Hand** byte für byte, damit ein kaputter Dekoder nicht gegen einen ebenso kaputten Enkoder prüft. Rundläufe auf dem, was ein Release tatsächlich ändert (geändertes Fenster in der Mitte, Anhang, Kürzung, eine Datei aus einem einzigen Byte, leer, 1 MiB mit 4 KiB Änderung → unter 2 % Patch), und für jeden Fehler ein eigener Grund: falsche Magic, abgeschnittener Header, Formatversion aus der Zukunft, Operationsliste zu kurz, unbekannte Operation, Kopie über das Basisende hinaus, Add über das Patchende hinaus, Bytes nach der letzten Operation, falsche Basisgröße, zu wenige/zu viele Bytes, manipulierter Nutzlast (Digest). Deterministisch: derselbe Patch zweimal erzeugt ist byte-identisch. Dateiebene: eine kaputte Datei hinterlässt **keine** Ausgabe und keine `.part` | `test_delta` |
| Delta im Updater | Ein Patch ist nur ein schnellerer Weg zu denselben Bytes: das Manifest trägt `deltas` mit Basisversion, URL, Digest und Größe (nur `https`/`file`, doppelte Basis = Fehler), der Updater wählt **nur** den Patch zur exakt installierten Version, prüft erst den Patch-Digest und dann das **Ergebnis** gegen den Digest des vollen Pakets. Die falsche Basis wird verweigert (kein Ziel, keine `.part`, kein Patch übrig), ein Patch, der nicht kleiner als das Paket ist, ebenso — und wenn ein Patch nicht passt, lädt die CLI das volle Paket und nennt den Grund, statt das Update scheitern zu lassen | `test_updater.StageDeltaTest` |
| Delta-Ketten | Der Updater findet den **kürzesten** Weg von der installierten Version zum Ziel (BFS über die Sprünge, deterministisch sortiert), ein direkter Patch gewinnt gegen zwei Sprünge, und jeder Zwischenstand wird gegen das **vom Sprung deklarierte** Ergebnis geprüft — der Fehlschlag nennt den Sprung, nicht das Paket. Ein Sprung ohne `to_sha256`/`to_size` wird beim Laden des Manifests verworfen, ein Sprung, der dem Manifest für das Ziel widerspricht, ebenso, zwei Sprünge aus derselben Version ebenfalls. Zerbrochene, leere und zu teure Ketten werden **vor** dem ersten Download verweigert; eine fehlende Zwischenversion lässt die CLI auf das volle Paket zurückfallen. Der Erzeuger (`delta_set.py`) und der Updater werden gegeneinander getestet: builds → Patches → Manifest → Kette → byte-identisches Ziel | `test_updater.ChainTest`, `test_delta_set` |
| Updater: Signaturprüfung | Die Prüfung läuft als Prozess und hat drei unterscheidbare Ausgänge: `signature` (Exit ≠ 0, der Grund ist die **letzte** Zeile der Werkzeugausgabe, nicht der Banner), `signature-missing` (`FileNotFoundError` — dann wurde nichts geprüft, und das steht so in der Meldung) und Erfolg. Sie sieht die **`.part`**, nicht das fertige Paket: der Test hält fest, dass das Ziel noch nicht existiert, während die Prüfung läuft, und dass eine Verweigerung weder Paket noch `.part` hinterlässt — für das volle Paket und für das aus einem Patch gebaute. Was hier nicht geprüft werden kann, ist ein echtes `signtool` gegen ein echtes Zertifikat | `test_updater.SignatureTest` |
| Updater: Zustand | `install.json` mit Version/Kanal/Zeitstempel/Vorgänger, Rollback-Ziel lesbar, Install bei laufender App **verweigert**, kaputte Zustandsdatei blockiert kein Update, First-Start-Marker wird genau einmal konsumiert | `test_updater.StateTest` |
| SDNA-Container | beide `.blend`-Formate (12-Byte/`SmallBHead8` und 17-Byte/`LargeBHead8`), gleiche Fingerprints | `test_sdna_hash.TestContainerFormat` |
| SDNA-Referenz | `sdna/ref-5.2.json` == Dump aus der von Blender 5.2.5 selbst geschriebenen Datei (993 Structs, 5.271 Namen) | `test_reference_blend` |
| zstd-Container | komprimierte und nackte Datei ergeben denselben Fingerprint; mehrere Frames werden vollständig entpackt | `test_reference_blend.CompressedReferenceTest` |
| Layout vs. Blender | alle 18 serialisierten Theme-Structs haben in Blenders SDNA exakt die gcc-gemessene Größe (`bTheme` 15.576) | `test_reference_blend.ReferenceFileTest` |
| Headless-Referenz | Wheel-Pin (`bpy` 5.2.5, sha256), Symbol-Auswahl der Stubs, Shell-Umgebung | `test_stub_libs` |
| bpy-API-Oberfläche | Dump aus dem gepinnten `bpy` == `sdna/bpy-api-5.2.json` (4.171 Klassen, 18.601 Properties, 2.837 Operatoren) | `bpy_surface.py --check` |
| API-Diff-Regel | Zuwachs nur unter `sculper.*`; verschwundene Properties/Operatoren werden benannt | `test_bpy_surface` |
| Wortmarken-Herkunft | `glyphs.json` == Neu-Extraktion aus der vendorten Inter-Datei | `extract_wordmark_glyphs.py --check` |
| Toolchain | Pins == installierte Versionen, `cmake` bleibt 3.x | Job `provenance` + `test_toolchain.py` |
| Theme-Layout | `layout-theme-…json` == frischer gcc-Probe (`sizeof`/`offsetof`), 19 Strukturen, 405 Felder | `sdna_layout.py --check` |
| Theme-Mapping | jeder der 194 Pfade löst im gemessenen Layout auf | `test_sdna_layout.PathTest` |
| Theme-Bytes | `btheme.bin` == Generator (15.576 B), Rücklesen ergibt die Token-Farben | `write_btheme.py --check` / `--verify` |
| Theme-Offsets (C++) | 195 `static_assert`s gegen `offsetof()` auf der echten DNA | `test_btheme_offsets` |
| Offset-Header | `btheme_offsets*.h` == Generator | `gen_offsets.py --check` |
| Theme-Writer (C++) | `btheme_writer` erzeugt byte-identisch zu `btheme.bin` (15.576 B, 194 Felder) | `test_btheme_writer` |
| Core-Build | `cmake` + `ctest` auf Linux, Windows und macOS; alle `test_*.cc` registriert | Matrix-Job `core` |
| Core-Build (offline) | `make -C sculper/tests test` ohne CMake | Job `cpp-core-make` |
| Cross-Build | Windows x64 + ARM64 als PE32+ aus Linux gebaut und geprüft (Maschinentyp, Subsystem) — **zwei** Programme je Ziel: der Kern und die Plugin-Bridge. Die zweite ist der Grund, warum das mehr ist als eine Formsache: der POSIX-Transport definiert unter `_WIN32` kein einziges Symbol, ein Windows-Build ohne `named_pipe.cc` scheitert also beim Linken statt beim ersten Plugin auf einem Benutzerrechner | `cross_compile.py --check` |
| Performance-Vertrag | `budgets.yaml` ist gültiges YAML, 15 Budgets mit eindeutigen IDs, existierenden Szenen/Tiers, `ceiling > budget`, Toleranz in [0, 50] | `check_budgets.py --check` |
| Budget-Parser | eigener YAML-Teilparser liefert dasselbe wie PyYAML auf der echten Datei | `test_check_budgets.PyyamlAgreementTest` |
| Doku-Befehle | jeder Befehl in den Handbüchern zeigt auf ein existierendes Programm; geplante Pfade stehen mit Meilenstein und Begründung in `docs/planned-paths.txt`, erledigte Einträge sind ein Fehler | `check_paths.py` |
| Bench-Harness | Frame-Protokoll, Nearest-Rank-Perzentile, Median-p95-Auswahl, Absturz/Timeout, Ende-zu-Ende bis zum Gate — gegen eine Stub-Anwendung | `test_run_bench` |
| bTheme-Katalog | Felder == gepinnte Upstream-DNA | `extract_btheme.py --check` |
| Theme-Mapping | jeder Pfad existiert, `required` vollständig, Header aktuell | `map_btheme.py --check` |
| Editor-Layout | fünf Editoren × sieben Skalen: `Toolbar + Inhalt + Sidebar` ist die Außenbreite **exakt** (keine Naht zwischen Nachbarn), ein Ausflug über alle sieben Stufen und zurück ergibt dieselben Pixel — die inkrementelle Variante driftet nachweislich 33 → 40 statt 39 —, Seitenleiste fällt vor der Toolbar, die Haarlinie bleibt ≥ 1 px, und ein zweiter Relayout-Lauf mit denselben Argumenten erzeugt **keinen** Schaden | `test_editor_layout` |
| TrueType | Der Test schreibt seine eigene Schrift (`sculper/tests/ttf_builder.h`): Tabellenverzeichnis, `cmap` als Format 4 **und** 12 (inkl. `idRangeOffset`-Segmenten), kurze und lange `loca`, kurze und lange Deltas, Flag-Wiederholung, Komposite mit 2×2-Transform und Verschachtelung bis zur Grenze. Geprüft wird gegen nachrechenbare Flächen: ein Quadrat deckt seine Fläche **exakt** (bei jeder Sub-Sample-Zahl, weil horizontale Coverage exakt und die Mittelpunktregel für lineare Kanten exakt ist), ein Dreieck die Hälfte seines Kastens, die Fläche unter einer Quadratik zwei Drittel, ein Loch bleibt leer und zwei gleichsinnige Konturen füllen es (Nicht-Null-Regel). Dazu: kaputte Dateien werden benannt statt halb gelesen, ein fehlender Scratch-Puffer und mehr als 512 Kanten pro Scanline werden gemeldet statt geschrieben, und Glyphen außerhalb des Bitmaps werden geklippt | `test_raster` |
| Text/Font-Adapter | Eine Schriftdatei wird zu einem `Font`: ein 1000-Einheiten-em bei 100 px ergibt Aufstieg 80, Abstieg 20, Zeilenlücke 9; ein 100×100-Quadrat ist 10×10 Pixel mit `bearing_y` 10. Die Region im Atlas ist genau 10×10 und **alle 100 Pixel darin sind voll deckend** (255), weil das Quadrat ganze Pixel bedeckt — der Test prüft den Atlas, nicht nur die Metriken. Dazu: ein Glyph wird **einmal** rasterisiert, auch wenn Metriken und Region abwechselnd gefragt werden (`rasterised()` zählt mit); ein Leerzeichen hat einen Vorschub und kein Bitmap (kein Fehler); ein Glyph über der Größengrenze, ein voller Atlas und ein voller Cache werden verweigert, **behalten aber den Vorschub**, damit die Zeile ein Loch in der richtigen Breite hat, und die Ablehnung wird gecacht statt pro Bild neu versucht; das letzte Bitmap im vollen Atlas verdrängt keins; `emit()` schreibt einen Quad pro Glyph in die Display-Liste | `test_ttf_font` |
| Text/SDF | Der Test baut Felder, deren Wahrheit er ausrechnen kann: eine gerade Kante ist **exakt** (die Pixelmitte daneben liegt genau eine halbe Pixelbreite entfernt, jede Spalte, jede Zeile, auf beiden Seiten der Kante), ein volles Feld sättigt auf 255 und ein leeres auf 0, und ein Quadrat liegt an **jeder** der 256 Pixeln innerhalb einer halben Pixelbreite der wahren Distanz zum Rand, mit **null** Vorzeichenfehlern. Dazu: `encode`/`decode` sind zueinander invers (Rückweg exakt, Hinweg innerhalb eines halben Schritts, monoton), die Schwelle, aus der das Feld gebaut wurde, entscheidet über drinnen/draußen (200 gegen 100 Coverage bei Schwelle 150), der Rand wird aus derselben Transformation geschrieben (ohne ihn läse ein Sampler neben dem Glyph eine Null), der bilineare Sampler ist zwischen zwei Mitten linear und klemmt am Seitenrand statt zu wickeln, und kaputte Argumente (Größe 0, Spread 0, zu kleiner Scratch, Feld ragt aus der Seite) werden benannt statt geraten | `test_sdf` |
| Properties | Ein Eigenschafts-Blatt ist ein Stapel Panels, und der Test prüft die Geometrie, nicht das Bild: Zeilen teilen ihre Kanten, Panels sind durch genau `panel_gap` getrennt, und der Inhalt ist die Unterkante der letzten Zeile. Zwei Spalten sind ein Fluss **ganzer** Panels: bei 500 px Breite landen zwei Panels in jeder Spalte, die Spalten füllen die Region exakt (keine Naht, kein Überhang), und beim Verengen auf eine Spalte bleibt die Anzahl der Einträge gleich, nur die Höhe wächst. Zeichenlauf und Treffertest rufen **dieselbe** Layout-Funktion: der Mittelpunkt jedes gezeichneten Streifens trifft diesen Streifen, bei jedem Scroll-Offset; die Mitte von Label, Feld, Checkbox, Pfeil und Farbfeld liefert das jeweilige Teil samt Id, die Lücke zwischen zwei Panels und alles außerhalb der Region liefert nichts. Jedes Widget liegt in seiner Zeile — auf sieben Skalen —, ein zu schmales Feld hat gar keins, und Zahlwerte sind rechtsbündig (letzter Glyph am rechten Feldrand), Text linksbündig. Dazu der Scrollbalken (proportional, Mindestgröße, an beiden Enden am Anschlag, `scroll_from_thumb` als Umkehrung), ein voller Display-List zählt seine Verweigerung statt Zeilen zu verschlucken, und ein Scroll über das Ende wird geklemmt | `test_properties` |
| Viewport | Der dritte Editor-Code legt seine Ausstattung **über** ein Bild statt es zu ersetzen, und der Test prüft die Aufteilung: Kopfzeile und Bild teilen die Region exakt (`header.h + image.h == region.h`), eine zu flache Region bekommt gar keine Kopfzeile, und das Bild behält seine Höhe. Die drei Achsen-Bälle sitzen auf einer festen Orbit (Abstand und 120°-Winkel nachgerechnet, nie überlappend, immer im Bild und nie in der Kopfzeile); unterhalb von `2·(Orbit + Ball)` gibt es **kein** Gizmo statt eines, das Klicks frisst. Der Cursor ist quadratisch, in alle vier Richtungen geklemmt und bei 50 % Skalierung nie kleiner als 2 px; Handles entscheiden über ihr Zentrum (Mitte draußen ⇒ weg, nicht halb da), ihre Box wird am Bild geklippt, und ein verborgenes Objekt ist weder gezeichnet noch klickbar. Die Trefferreihenfolge ist die Zeichenreihenfolge rückwärts — Gizmo vor Cursor vor Handles (letzter zuerst) vor Bild —, `handles + culled` ist die Anzahl der Eingaben (nichts verschwindet still), und ein voller Display-List zählt seine Verweigerung | `test_viewport` |
| Nodes | Der vierte Editor-Code ist der erste mit einer **Kamera**, und der Test prüft die Projektion statt ein Bild: `canvas_to_screen` und `screen_to_canvas` sind ein Rundweg (Toleranz in Pixeln, nicht in Canvas-Einheiten — bei 10 % Zoom ist ein Pixel zwanzig Einheiten), ein Punkt auf Canvas 0 bleibt bei jedem Zoom derselbe Pixel, und der Zoom ist auf [0,1; 4] geklemmt, wobei NaN auf 1:1 fällt und unendlich klemmt. Ein Knoten ist Kopfzeile plus Zeilen (`header.h + body.h == box.h`, Körper = `2·Padding + Zeilen·row_height`), ein zugeklappter hat gar keinen Körper und damit **keine** Sockets. Sockets sitzen auf den Kanten (Eingänge links, Ausgänge rechts), gleichmäßig eine Zeile tiefer je Index, und ihr Punkt schrumpft nie unter 2 px. Verbindungen beginnen und enden auf den Dots, verlassen ihren Socket waagerecht, laufen vorwärts monoton und sind rückwärts ein S statt einer Schleife; ihre Bounds kommen aus dem Kontrollpolygon und enthalten jeden Sample. Gezeichnet wird in der Reihenfolge Raster → Kurven → Kästen → Sockets → Text, getroffen wird rückwärts (Socket vor Kopfzeile vor Körper vor Canvas), ein versteckter Socket lässt den Klick durchfallen, und `nodes + culled + hidden` ist die Anzahl der Eingaben. Ein Raster unter 6 px Abstand oder über 4.096 Punkten wird nicht gezeichnet, und jedes Raster-Dot liegt auf einem Vielfachen der Rasterweite | `test_nodes` |
| Timeline | Die zweite Kamera der Shell, aber eine andere als im Node-Editor: **eine Dimension Zeit**. `frame_to_x` und `x_to_frame` sind eine Projektion und ihre Umkehrung (Toleranz ein Pixel, ausgedrückt in Frames), `frame_at` rundet auf ganze Frames — 12,4 ist 12, 12,6 ist 13 — und nie unter 0, und ein Zoom von 0 px/Frame dividiert weder durch null noch läuft er in eine Endlosschleife aus Ticks. Die Tick-Leiter (1, 2, 5, 10, 25, 50, …) wählt die erste Stufe mit mindestens 56 px Abstand, ist monoton und liefert bei jeder Skalierung runde Zahlen; jeder Tick liegt im Lineal und rechts der Namensspalte. Zeilen teilen ihre Kanten (`row(n).bottom == row(n+1).y`), die Namensspalte endet, wo die Spur beginnt, und das Scrollen verschiebt das Fenster statt der Zeilen. Das **Zentrum** eines Keys ist sein Frame (bei 2, 8 und 32 px/Frame nachgerechnet), seine Größe hat eine 3-px-Untergrenze, und ein Key außerhalb der Spur wird über sein Zentrum verworfen. Der Playhead ist in die Spur geklemmt (auch bei Frame −500 und 10⁶), gewinnt den Treffertest gegen Key, Zeile und Lineal und ist das **letzte** Item des Passes; `rows + rows_culled + channels_hidden` und `keys + keys_culled` sind die Eingaben, und ein voller Display-List zählt seine Verweigerung | `test_timeline` |
| Geometrie/Mesh | Der bearbeitbare Mesh in Blenders Layout (Positionen, n-Ecke als Schleifenläufe, Loops als Ecken) — und der Test prüft die **Topologie**, nicht ein Bild. Kanten werden genau einmal abgeleitet (offene Adressierung über `(min,max)`): ein Würfel hat 12 statt 24, ein 40×40-Gitter 3.280 Kanten mit 160 Grenzkanten und Euler-Charakteristik 1, und zwei Polygone, die eine Kante teilen, bekommen dieselbe Kante — sonst meldet jede Grenzflächenzählung jede Innenkante. Schlechte Eingabe wird gezählt statt geglaubt: Eckindex hinter dem Ende, Polygon mit zwei Ecken, Face-Tabelle gegen Eckenliste, NaN-Vertex — jedes mit eigenem Zähler, das Polygon existiert im Ergebnis nicht; non-manifold (drei Nutzungen) ist erlaubt und gemeldet. Normalen sind Newell (nicht das Kreuzprodukt zweier Ecken — bei nicht-planaren n-Ecken ist das eine falsche Richtung), Vertex-Normalen flächengewichtet, und die Würfel-Ecken zeigen exakt diagonal. Volumen über den Divergenzsatz: geschlossener Würfel 1, invertiert −1, offene Fläche ohne Absturz | `test_mesh` |
| Geometrie/Pipeline | Vom n-Eck zum Dreieck und vom Mesh zum GPU-Puffer. **Ear-Clipping statt Fächer**: ein Fächer ist nur bei konvexen Polygonen richtig und erzeugt bei konkaven Dreiecke außerhalb der Fläche — der Test an einem L-Sechseck und einem Zehn-Zack-Stern prüft, dass jedes Dreieck die Orientierung seiner Fläche hat, dass die Summe der Dreiecksflächen exakt die Flächenfläche ist und kein Schwerpunkt in der Kerbe liegt. Projiziert wird auf die eigene Ebene (Achse der Newell-Normale), und eine umgekehrte Windung wird zurückgedreht, damit Dreiecks- und Flächennormale immer übereinstimmen. Eine Ecke auf einer Diagonale blockiert das Ohr (T-Junction), kollineare Ecken fallen gezählt heraus, ein selbstschneidendes Polygon und eines über 512 Ecken werden **verweigert statt geraten**. Der Render-Mesh hat zwei Shading-Modi mit einem Buffer-Layout (smooth 8/12 beim Würfel, flat 24/12), jeder Index liegt im Puffer, kein Dreieck nennt einen Vertex zweimal, und `bytes()` ist die Zahl fürs Budget | `test_pipeline` |
| Geometrie/Cluster | Vom Mesh zu dem, was die GPU einzeln verwerfen kann. Der Clusterizer wächst über **gemeinsame Kanten** (gehashtes Vertex-Paar, also sind Polygondiagonalen und Mesh-Kanten derselbe Fall) und nicht über Nähe — zwei Dreiecke, die sich nur in einer Ecke berühren, liegen an einer Falte weit auseinander. Ein Cluster besitzt seine Vertices: die Indizes sind **lokal**, also kann er allein resident sein, gezeichnet oder verworfen werden; der Preis ist ein Vertex pro Cluster an der Grenze, und `vertices` zählt ihn neben `distinct_vertices`. Der Test prüft: Würfel = 1 Cluster (8 V/12 T smooth, 24 V flat), `max_vertices = 3` gibt zwölf Cluster aus je einem Dreieck mit exaktem Kegel, `max_vertices = 4` gibt sechs (auch über Faltkanten — die Grenze hält, die Form ist nicht vorgeschrieben), zwei getrennte Würfel werden nie ein Cluster, jeder Index liegt im lokalen Bereich, kein Dreieck nennt einen Vertex zweimal, jede Kugel enthält ihre Vertices, und die Fläche aller Cluster ist die Fläche des Meshes (smooth und flat). Jede Vertex-Grenze von 3 bis 256 deckt alle 200 Dreiecke des Gitters; Grenzen außerhalb 3…256 bzw. 1…1024 werden verweigert, ein Bowtie-Polygon gezählt. **Streaming**: der Cut ist die Frontier einer Pixelfehlerschwelle (100/1.000/20.000 Einheiten ⇒ Blätter/Kinder/Wurzel), keine Seite liegt mit ihrem Vorfahren im Cut, die **Hysterese** hält eine residente Stufe bis 125 % der Schwelle, das Budget lässt die Seiten mit den wenigsten Pixeln zuerst fallen, die feinste Seite wird auch dann gezeichnet, wenn sie zu grob ist (`coarse`), und ein zu kleiner Puffer oder fehlender Scratch-Bereich wird gezählt statt geraten. Die Slot-Tabelle ist ein LRU fester Größe: sie hält, was der Cut will, evictet das Älteste, was er nicht will, und lässt eine Seite ohne Slot `pending` warten, statt eine gebrauchte zu verdrängen | `test_cluster` |
| Geometrie/LOD | Die Kette, für die der Streaming-Cut geschrieben wurde. Geschnitten wird per Vertex-Clustering (Gitterzelle → Mittelpunkt der Zelle in double), zusammengefallene und doppelte Flächen fallen gezählt heraus, Ecken ohne Dreieck werden kompaktiert. Der Fehler jeder Stufe ist **gemessen**: er startet als `√3 · Zelle` und wird auf die größte Abweichung zwischen Original und Stufe angehoben (`bound_raised` zählt die Ausnahmen), und der Test misst ihn unabhängig über die Dreiecke der Stufe nach — für jede Ecke des Originals. Dazu: Punkt-Dreieck-Abstand als geschlossene Form (innen, Kante, Ecke, entartetes Dreieck), Zelle 0 ist der Mesh selbst, eine Stufe, die nichts entfernt, wird nicht ausgegeben, die Kette stoppt vor `min_triangles`, Stufen sind streng monoton in Fehler und absteigend in Vertices und Bytes, doppelte Flächen werden eine, und die Seiten sind parents-first (parent < kind, die feinste Stufe sind die Blätter). Der Integrationstest fährt `choose_cut` über die Kette: 30/300/3.000/30.000 Einheiten ⇒ Stufe 0/1/2/…, nie eine Seite mit ihrem Vorfahren, und ein Budget für genau eine Seite behält genau eine | `test_lod` |
| Shading/Material | Das Materialmodell und die BRDF, auf der CPU, weil eine falsche Normierung in der Gleichung falsch ist und nicht im Treiber. **sRGB** mit der echten Transferfunktion (0,5 → 0,2140, Rundweg über 101 Stützstellen, monoton), **F0 aus dem IOR** (1,5 → 0,04, Hin- und Rückweg für fünf IORs, Blenders Specular 0,5 → 1,5), **Rauhigkeit → GGX-Steigung** (0,5 → 0,25, Untergrenze bei 0) und **jedes kaputte Feld gezählt und geklemmt** (NaN wird zum Vorgabewert, nicht zu null und nicht zu NaN; zwölf Reparaturen in einem Material sind zwölf Zähler). Der Uniform-Block ist 64 Byte in vier `float4`, jeder Offset per `static_assert`, die Texturmaske bit-genau in einer Float-Lane, und die Flags (emissiv, texturiert, transparent) stimmen für vier Materialien. Die BRDF: GGX integriert zu 1,000 (fünf Rauhigkeiten), der Sichtbarkeitsterm ist symmetrisch und bei senkrechtem Blick ¼, Fresnel geht von F0 bis 1, `f(v,l) == f(l,v)` auf 1e-6, die Basis um jede Normale ist orthonormiert und rechtshändig, und die Energie stimmt: `specular_albedo` (Importance-Sampling) liefert 1,000 / 0,916 / 0,307 für Rauhigkeit 0,05 / 0,5 / 1,0, liegt nie über dem Fresnel des Blickwinkels, und der Furnace-Integrator stimmt mit ihm auf 3 % überein — inklusive der dokumentierten 3 % Energiegewinns bei Streiflicht, die aus der reziproken diffusen Näherung folgen | `test_shading` |
| Plugins/Host | Das Plugin-Protokoll und die Call-Tabelle — der Teil des Plugin-Hosts, der Bytes und Arithmetik ist. Die Prozessgrenze selbst (echte Pipe, Watchdog, Sandbox) ist **nicht** gebaut und zählt auch nicht. **Frame**: 16 Byte Header plus Payload, little-endian, Feld für Feld geprüft (Magic liest sich als „SCLP", Typ, Flags, Id, Länge), der Dekoder verweigert alles unter 16 Byte statt dahinter zu lesen, der Enkoder verweigert einen zu kleinen Puffer, und jeder Header wird **vor** dem Glauben geprüft (falsche Magic, unbekannter Typ, Länge über dem Limit); alle sechs Typen des Protokolls gehen durch, ein unbekannter Anfragetyp wird abgelehnt. **Version wird nur nach unten verhandelt**: 1.0/1.2/1.3 werden mit genau dieser Version angenommen, 1.4 wird mit `version_skew` abgelehnt statt still auf 1.3 gesetzt, 2.0 ist `major_mismatch`; nach einer Ablehnung ist der Host dauerhaft nicht bereit — jeder weitere Call wird gezählt verweigert, ohne dass ein Byte das Gerät verlässt. **Capability vor dem Senden**: die Zuordnung Anfragetyp → Capability existiert in genau einer Funktion; ein Call ohne deklarierte Capability kostet null Bytes und keinen Prozess-Weckruf. **Call-Ids werden nie wiederverwendet** (`generation << 8 | slot`): nach vier Runden auf demselben Slot ist jede Id größer als die vorige, und die Antwort auf einen abgelaufenen Call wird als `stale` gezählt und **nicht** an den nächsten Besitzer des Slots zugestellt — der Fehler, bei dem ein Plugin einem Objekt das Ergebnis eines anderen liefert. **Die Zeit kommt vom Aufrufer**: bei 100 ms Timeout ist der Call nach `poll(100)` noch offen und nach `poll(101)` abgelaufen, ohne Uhr im Host. Eine volle Tabelle verweigert (`kRefusedFull`, keine Bytes) statt zu wachsen; ein toter Transport lässt alle offenen Calls mit `kPluginGone` scheitern (auch wenn das Rohr innerhalb von `call` zugeht — der Sink erfährt es beim nächsten `poll`), und ein Call nach dem Tod wird vor dem Schreiben verweigert. Ein halb angekommener Frame bleibt im Puffer und wird Byte für Byte zusammengesetzt; ein kaputter Strom (falsche Magic, 128 KiB Längenbehauptung) wird gezählt und **überlebt** — der nächste Call geht durch; ein Heartbeat ist keine Antwort; das Byte-Budget begrenzt einen `poll` auf genau einen Frame; und dasselbe Skript zweimal liefert dieselben Zähler (2 gesendet, 1 fertig, 1 Timeout, 1 stale, 1 verweigert). **Das Manifest auf der Leitung**: die HELLO-Nutzlast ist exakt 12 Byte (Version, Plugin-Id, Capability-Maske) — zu kurz, zu lang, Id 0 und ein unbekanntes Berechtigungsbit werden **einzeln unterschieden** (`kTooShort`/`kTooLong`/`kBadPluginId`/`kUnknownCapability`, mit den unbekannten Bits als Zahl), und der Host nimmt seinen Handshake aus genau diesen Bytes (`handshake_from_hello`) samt Zähler `rejected_manifests`; die 8-Byte-Antwort trägt den Grund als Nummer, und eine Statusnummer, die es nicht gibt, wird abgelehnt statt geraten | `test_plugins` |
| Plugins/Pipe | Die Prozessgrenze, **mit echtem Kindprozess und echter Pipe** — kein Mock, weil hier das Betriebssystem die Behauptung ist. `plugin_echo` ist ein Zwanzig-Zeilen-Plugin (meldet sich mit HELLO, antwortet auf jeden Call mit Payload+1, beendet sich bei EOF); der Test startet es per `fork`+`exec`, liest das HELLO, dekodiert das Manifest mit derselben Funktion wie der Host und verhandelt auf 1.1. Dann: ein Call geht durch das Rohr und kommt **um genau eins erhöht** zurück (gleiche Längen, Bytes in beiden Richtungen gezählt), das Byte-Budget von 5 Byte erzwingt Dutzende Teil-Lesungen und 200 Byte kommen trotzdem in der richtigen Reihenfolge an, ein per `SIGKILL` getötetes Plugin lässt seinen offenen Call mit `kPluginGone` scheitern (nicht mit Timeout) und ein Call nach dem Tod wird ohne Schreiben verweigert. **Startfehler sind synchron**: eine dritte Pipe mit `FD_CLOEXEC` sagt dem Elternprozess, ob `exec` geklappt hat — ein Programm, das es nicht gibt, ist ein `spawn`-Fehler und kein toter Prozess, der erst beim nächsten `poll` auffällt; `SIGPIPE` wird ignoriert, damit ein sterbendes Plugin nicht den Editor mitnimmt. **Gemessen statt behauptet**: die Median-Call-Kosten über das echte Rohr liegen bei ~16–18 µs (50 Calls, nach einem Aufwärm-Call) — die M7-Marke von 2 ms/Call wird um zwei Größenordnungen unterboten; geprüft wird trotzdem nur < 2 ms, weil die Zahl von der Maschine abhängt. Auf Windows läuft **dieselbe Suite** gegen denselben `plugin_echo` über die Named-Pipe-Bridge (`CreateProcessW`, zwei anonyme Rohre, explizite Handle-Liste): der Startfehler kommt dort synchron von `CreateProcessW` statt über die Status-Pipe, `receive` fragt per `PeekNamedPipe`, und getötet wird mit `TerminateProcess` statt `SIGKILL` — zwei Betriebssysteme, eine Behauptung | `test_pipe` |
| Plugins/Watchdog | Was mit einem Plugin geschieht, das **lebt und schweigt** — der Fall, den die Pipe allein nicht sieht. Zwei Hälften: die Entscheidungen als Zustandsmaschine gegen einen geskripteten Link (jeder Millisekundenwert steht im Test), und dieselbe Maschine gegen einen echten Kindprozess, der mit `SIGSTOP` anhält. **Stille wird gemessen**: ein Hang liegt vor, wenn seit dem letzten vollständigen Frame mehr als `silence_ms` vergangen sind — bei 200 ms ist der Tick bei 200 noch ruhig und bei 201 ein Hang, und ein Ping ist eine Frage, keine Antwort (er zählt nicht als Lebenszeichen). **Ein beschäftigtes Plugin ist nicht stumm**: 20 s mit offenem Call ergeben weder Ping noch Hang, weil erst die Frist des Calls es wieder unbeschäftigt macht. **Neustarts sind rationiert**: 100 → 200 → 400 → 400 ms Backoff, mehr als `max_restarts` im Fenster ist Quarantäne (und die ist endgültig, bis ein Operator sie aufhebt), und ein Plugin, das `stable_ms` überlebt, bekommt sein Budget zurück. **Ein gewollter Stopp ist kein Absturz**, ein fehlgeschlagener Start ist kein Absturz (aber er backofft genauso, damit ein kaputter Programmpfad keine Fork-Bombe wird), und dasselbe Skript zweimal ergibt dieselben Zahlen. Am echten Prozess: Call → Antwort, `SIGSTOP` → Hang erkannt (nicht als Absturz), Kind per `SIGKILL` beendet, nach dem Backoff **neuer Prozess mit neuer PID**, nächster Call kommt wieder durch; ein Plugin mit fremder Plugin-Id wird beim Start verweigert | `test_supervisor` |
| Plugins/Isolation | Was ein Plugin **erreichen** darf — die zweite Hälfte der Sandbox. Auch hier ist das Betriebssystem die Behauptung: der Elternprozess öffnet dieselben Dinge zuerst **ungefangen** (Kontrollfall: die Datei existiert, das Socket geht), dann forkt der Test, setzt die Policy im Kind und tut dasselbe. Unter **Landlock** (ABI zur Laufzeit abgefragt) ist `/etc/passwd` `EACCES`, eine Datei im Scratch-Verzeichnis entsteht, eine daneben nicht, und der Lesepfad in der Allowlist funktioniert weiter — über eine kleine Bindung: das `exec` braucht `EXECUTE` auf dem Programm, deshalb ergänzt `spawn` das Verzeichnis des Plugins selbst, und ein echtes, dynamisch gelinktes `plugin_echo` **startet** unter der Vorgabe-Policy (der Grund, warum `/lib`, `/usr/lib` und `ld.so.cache` in der Liste stehen: fehlt sie, stirbt der Start im Loader — genau das prüft ein eigener Fall mit „Permission denied"). Ein **seccomp-Filter** verweigert `socket`/`socketpair`/`connect`/`bind`/`listen`/`accept` mit `EACCES`, und mit `deny_network = false` geht dasselbe Socket wieder auf — der Gegenbeweis, dass die Verweigerung der Filter ist und keine Maschine ohne Netz. Eine Policy, die einen Pfad nennt, den es nicht gibt, lässt das Kind **vor** dem `exec` mit dessen Namen scheitern; ein Start ohne Policy meldet `mechanism = "none requested"` statt „isoliert". Auf **Windows** läuft dieselbe Suite gegen einen **AppContainer**, und dort prüft sie die zwei Dinge, die ein Elternprozess nicht behaupten kann: das Kind fragt sein eigenes Token (`TokenIsAppContainer` → 47) und es versucht eine Datei zu öffnen, die der Benutzer lesen darf (`deny` → `ERROR_ACCESS_DENIED` → 47), mit denselben zwei Aufrufen **ohne** Policy als Kontrolle (0 und 0) — dazu das Scratch-Verzeichnis, das die Policy gewährt und das deshalb aufgeht. Eine Policy, die einen Pfad nennt, den es nicht gibt, scheitert beim Anlegen der ACLs, und das Plugin startet nicht. Auf **macOS läuft dieselbe Suite** gegen ein `sandbox_init`-Profil (SBPL: `deny default`, die Pfade der Policy per `realpath` **und** in der Schreibweise des Aufrufers — die Dateioperation prüft der Kernel am aufgelösten vnode, den Weg dorthin am Text, deshalb stehen beide im Profil samt `file-read-metadata` für die Elternverzeichnisse; `(allow network*)` nur, wenn die Policy das Netz erlaubt): dieselben sechs Probes, dieselbe Kontrolle im Elternprozess — und ein Pfad, den es nicht gibt, lässt die Policy scheitern, statt still weniger zu erlauben. Zwei Probes messen dabei das, was auf beiden Systemen dieselbe Bedeutung hat: die Netz-Probe prüft das **Erreichen** (`connect`), weil macOS den Deskriptor anlegt und erst den Verbindungsversuch verweigert, und ein fehlgeschlagener Fall gibt das angewandte Profil einzeilig als `note:` aus — eine Regel, die nicht greift, hat dort keine Fehlermeldung, nur eine Verweigerung an anderer Stelle. Die **Check-Zahl hängt nicht vom Kernel ab**: statt „übersprungen" prüft jeder Fall dann die andere wahre Aussage („die Policy wurde vor dem Start verweigert"), damit die dokumentierte Zahl auf einem Runner ohne Landlock nicht wandert — der `note:`-Text sagt, welche der beiden beobachtet wurde | `test_isolation` |
| Plugins/Sandbox | Was ein Plugin **kosten** darf — der Teil, den der Watchdog nicht abdeckt: ein Plugin, das weiter redet und dabei die Maschine frisst. Getestet gegen ein echtes Programm `plugin_greedy`, das wirklich alloziert, wirklich schreibt, wirklich spinnt und wirklich Deskriptoren öffnet; die Ausstiegscodes sind die Behauptung (42 Speicher, 43 Datei, 44 Deskriptoren, Signal bei CPU). **Die Grenzen setzt der Kernel** (`setrlimit` im Kind zwischen `fork` und `exec`, soft == hard, damit ein Plugin sie nicht wieder hochsetzen kann): 64 MiB Allokation unter einem Budget von 256 MiB gelingen (ein Budget, das funktionierende Plugins bricht, ist ein Bugreport), 1 GiB Reservierung scheitert (ohne Limit gelingt die 64-MiB-Allokation — der Kontrollfall), 4 MiB Schreiben unter 1 MiB Budget endet bei **exakt** 1 MiB Dateigröße mit Code 43, 200 Deskriptoren unter einem Budget von 32 scheitern, und eine Endlosschleife wird nach 1 s CPU-Zeit vom Kernel beendet. Untergrenzen werden geklemmt (1 KiB Adressraum wäre ein `exec`-Fehler, kein Sandbox-Effekt), `0` heißt ausdrücklich „kein Limit", und der Vorgabewert für Plugins begrenzt Dateien (64 MiB) und Deskriptoren (256), aber weder Adressraum noch CPU. **Ende zu Ende**: ein feindliches Plugin (schreibt 4 MiB bei 1 MiB Budget) stirbt beim Call, das Host-Prozess lebt weiter und der Call endet mit `kPluginGone` statt mit einem Timeout. Unter ASan werden zwei Teiltests **übersprungen und benannt** (59 statt 50 Checks): der Sanitizer reserviert selbst Terabytes virtuellen Speicher und hält eigene Deskriptoren. **Auf Windows läuft dieselbe Suite gegen ein Job-Objekt** statt gegen rlimits: der Prozess wird suspendiert erzeugt und erst nach der Zuweisung fortgesetzt, 64 MiB im 128-MiB-Job gelingen, 256 MiB scheitern mit Code 42, eine Endlosschleife wird nach 1 s Nutzerzeit beendet, ein Helferstart innerhalb des Jobs mit Code 46 abgelehnt, und ein Datei-Limit im Wunsch meldet `limits_applied == false` statt es zu glauben — committeter Speicher statt Adressraum, keine Entsprechung für Dateigröße und Deskriptoren, dafür „genau ein Prozess" und `KILL_ON_JOB_CLOSE` | `test_sandbox` |
| Outliner | 10 000 Zeilen kosten einen Pass über 20: zwei Divisionen bestimmen das sichtbare Fenster, gezeichnet werden nur die Zeilen darin (plus die angeschnittene am Rand), und **jeder** Klick landet auf der Zeile, die gezeichnet wurde — der Treffertest wird gegen den Zeichenlauf über alle sieben Skalen geprüft. Dazu: Zeilen teilen ihre Kanten (keine Naht), halb gescrollte Zeilen werden beschnitten statt übersprungen, der Scrollbalken existiert nur bei Überlauf, sein Griff ist proportional mit Mindestgröße und an beiden Enden am Anschlag, `scroll_from_thumb` ist die Umkehrung der Griffgeometrie, und kein Rechteck — auch kein Glyph — verlässt den Bereich | `test_outliner` |

## 3. Paritätstests im Detail

1. **SDNA:** `sdna_hash.py --expect sdna/ref-5.2.json` gegen eine von **Blender 5.2.5 selbst
   geschriebene** Datei (`sdna/ref-5.2.blend`, erzeugt mit `bpy` headless). Beide Container und
   beide Speicherformen (nackt/zstd) müssen denselben Fingerprint ergeben; zusätzlich müssen alle
   18 serialisierten Theme-Structs exakt die Größe haben, die der gcc-Probe gemessen hat
   (`bTheme` 15.576).
2. **Datei-Roundtrip:** 200+ `.blend`-Dateien; Dump aller Datablöcke als kanonisches JSON;
   Diff gegen Referenz-Dump. Zusätzlich: Sculper schreibt → Blender öffnet → Dump vergleichen.
3. **`bpy`-API-Diff:** Introspektion aller Module/Klassen/Properties/Signaturen in JSON,
   Diff gegen Referenz, Ausnahmen nur in `sculper.*`.
4. **Exporter-Golden-Files:** Normalisierung (Zeitstempel, Generator-String, Pfade,
   Map-Reihenfolge) → SHA-256 pro Datei.
5. **Add-on-Korpus:** 40 Add-ons, Installation + Smoke-Test (Registrierung, ein Operator,
   Deinstallation).
6. **RenderEngine-Dummy:** Prüft Sync-/Draw-/Pass-Callbacks vollständig (Vertragstest).
7. **Keymap-Diff:** Dump der Default-Keymaps gegen Referenz — **aktiv**:
   `tools/compat/keymap_dump.py --check` baut die Factory-Keymaps aus dem gepinnten Wheel neu
   (280 Keymaps, 3.095 Bindings) und vergleicht sie mit `sdna/keymap-5.2.json`; `--coverage`
   prüft, dass jeder der 137 Tastennamen im C++-Enum existiert. Der Abgleich hat beim ersten Lauf
   gezeigt, dass das Enum 41 Namen nicht kannte (N-DOF, Media-Tasten, Action-Zones, Trackpad) und
   `CLICK`/`DOUBLE_CLICK`/`CLICK_DRAG`/`ANY` als Auslösewerte fehlten; beides ist jetzt da.
8. **CLI:** Argumente, Exit-Codes, `-b`, `--python`, `--render-frame`, `-E`.

**Regel:** Ein roter Paritätstest ist ein Blocker, keine Empfehlung.

## 3a. Ein Handlauf, den CI nicht fahren kann

Manche Prüfungen brauchen eine echte Schrift, und eine echte Schrift ist eine Lizenzfrage, ein
Binärblob im Diff und ein bewegliches Ziel. Sie laufen deshalb von Hand, mit dem Ergebnis im
Commit:

- **TrueType gegen eine echte Datei:** `raster` liest `DejaVuSans.ttf` (6.253 Glyphen, 2.048
  Einheiten/em, `loca` long, `cmap` 3/1 und 3/10) und findet für 'A' Glyph 36 mit Vorschub 1401 —
  dieselben Zahlen, die ein unabhängiger Python-Leser aus derselben Datei zieht. 'Ä' und 'Ĳ' sind
  Komposite und kommen mit 19 Punkten in 4 Konturen bzw. 16 in 2 heraus, '€' mit einem Kontur.
  Die vier Schritt-Fehler, die dabei auffielen, stehen im Commit: Kontur-Indizes in Kompositen
  nicht umbasierte, F2Dot14 kann 2,0 nicht ausdrücken, und ein Pfad ohne `end`-Marker las ein
  `PathPoint` hinter dem Array (der Sanitizer fand es, der Release-Build nicht).
- **Derselbe Adapter gegen dieselbe Datei:** `ttf_font` öffnet `DejaVuSans.ttf` bei 12,
  24 und 48 px, legt „Äé€ Aa" und prüft, dass alle fünf Bitmaps Tinte haben, die Regionen
  in der Seite liegen und die Vorschübe stimmen (42 / 85 / 171 px; Aufstieg 11/22/45,
  Abstieg 3/6/11 aus `hhea` 1901/483). Die Vorzeichen sind der Punkt, den ein Kasten über
  der Grundlinie nicht zeigen kann: '.' hat einen linken Vorlauf (5 px), '_' liegt
  **unter** der Grundlinie (`bearing_y` −7), und bei 'j' ist `bearing_y` trotzdem 37 —
  `bearing_y` ist der Abstand zur **Oberkante**, ein Descender ist „Höhe > `bearing_y`",
  kein negatives `bearing_y`. Eine 32×32-Seite bei 48 px verweigert jeden Glyph, statt
  über den Puffer hinaus zu schreiben.
- **Das Feld echter Glyphen:** `sdf` baut die Felder von 'A', 'O', 'g', '€' und 'ä' bei 24
  und 48 px aus `DejaVuSans.ttf` und vergleicht sie mit der Coverage, aus der sie stammen:
  **0 Vorzeichenfehler** über bis zu 1.258 Pixel je Glyph, und an jedem Randpixel ist die
  Distanz höchstens **0,52 px** groß — also die halbe Pixelbreite plus Quantisierung. Der
  Rand neben der ersten Tuschespalte liest −0,52 px, nicht die Null einer unbeschriebenen
  Seite. Das ist die Aussage, die ein Screenshot nicht macht: die Feldwerte stimmen dort,
  wo später der Shader sie abfragt.
- **Angesehen, nicht nur gemessen:** die gerenderten Glyphen ('A' bei 48 px, 'O' bei 48 und 11 px,
  'S' bei 64 px) wurden als Graustufenbild ausgegeben und geprüft; ein Rasteriser, der die Fläche
  richtig trifft und den Buchstaben falsch zeichnet, besteht jede Zahl und keine Prüfung.

## 4. Golden Images

- Aufnahme in fester Umgebung (feste Auflösung, festes Farbmanagement, feste GPU, feste
  Treiberversion), Referenzbilder aus dem Referenz-Blender.
- Vergleich per SSIM + perzeptueller Delta-Metrik; Toleranz pro Editor dokumentiert
  (3D-Viewport enger als Node-Editor).
- **Theme-Test separat:** Struktur-Golden (Kanten, Layout, Abstände) darf sich beim Theme-Wechsel
  **nicht** ändern — nur Farben. Ein Struktur-Diff bei reinem Farbwechsel ist ein Bug.

## 5. Performance-Gates

- Der **Vertrag** (`bench/budgets.yaml`) wird bei jedem Push geprüft: `bench/check_budgets.py
  --check` validiert IDs, Szenen- und Tier-Verweise, `ceiling > budget`, Toleranzbereich. Das
  braucht keine Hardware und läuft im Job `gates`.
- Die **Messung** gegen den Vertrag ist ein zweiter, getrennter Schritt: `check_budgets.py
  --results <datei.json> [--baseline <alt.json>] [--strict]`. Ergebnis über `ceiling` = rot,
  über `budget` = gelb (mit `--strict` rot), Regression über `tolerance_pct` = rot.
  Ein Messwert, der im Ergebnis fehlt, gilt als **nicht gemessen**, nicht als bestanden.
- Die **Orchestrierung** steht (`bench/run_bench.py`): sie startet die Anwendung pro Szene und
  Wiederholung, liest das Frame-Protokoll (JSON-Zeile pro Frame), aggregiert Nearest-Rank-
  Perzentile, berichtet die Wiederholung mit dem medianen p95 und übergibt die Datei an das Gate.
  Getestet ist sie gegen eine Stub-Anwendung, also vollständig ohne Renderer; die Anwendung
  implementiert das Protokoll in M2. Szenen (M2) und Baselines (M3) fehlen noch, weil beides
  Referenzhardware bzw. den Szenen-Korpus braucht.
- Baselines in `bench/baseline/<tier>/<scene>.json`, erzeugt auf der Referenz-Hardware.
- Regression > Toleranz (`budgets.yaml`) → Build rot, mit automatischem Tracy-Capture als
  Artefakt und Link im PR.
- Flaky-Schutz: 3 Läufe, Median; Ausreißer nur mit dokumentierter Ursache (Thermik, Update im
  Hintergrund) → Re-Run, nicht „ignorieren".
- **Jeder Performance-PR** enthält eine Vorher/Nachher-Tabelle und das Capture.

## 6. Stabilität

| Test | Kriterium |
| --- | --- |
| 8-h-Soak (Interaktion + Rendern + Undo) | RSS-Wachstum ≤ 2 %, keine Crashes, keine GPU-Hänger |
| 500 × Undo/Redo | Speicher konstant, Zustand identisch (Hash) |
| 1000 × Datei öffnen/schließen | keine Handles-Leaks |
| GPU-Reset-Simulation (TDR) | Wiederherstellung ohne Datenverlust, klare Meldung |
| Speicher voll / Budget erschöpft | definiertes Verhalten (Qualitätsreduktion, kein Crash) |
| Treiber-Ausfall (Safe Mode) | Start mit GL-Fallback-Renderer, Nutzlast erhalten |

## 7. Release-Checkliste (Auszug)

- [ ] Alle Gates grün (Parität, Perf, Stabilität, Security)
- [ ] Quellcode-Paket erzeugt, Hash veröffentlicht, `NOTICE` aktuell
- [ ] Lizenztexte + `About`-Dialog geprüft
- [ ] Installer signiert, Zeitstempel gesetzt, SmartScreen-Reputation beobachtet
- [ ] Upgrade-Pfad getestet (0.x → 0.y, Preferences-Migration, `.blend`-Kompatibilität)
- [ ] Release Notes: Funktionen, Performance-Deltas, bekannte Abweichungen
- [ ] Doku: Nutzer-Doku, Changelog, Troubleshooting, Datenschutz
- [ ] Rollback-Plan (letzter funktionierender Build verlinkt)
- [ ] Community-Kommunikation vorbereitet (keine Versprechen außerhalb des Kontrakts)

## 8. Ein Durchgang durch alle Gates — und wie man ihn wiederholt

Ein Audit über das ganze Repository (beide Build-Pfade, drei Compiler, Sanitizer, jede Gate-Datei,
die dokumentierten Zahlen) hat elf Fehler gefunden, von denen keiner von einem der bestehenden
Gates gefunden worden wäre. Der Befund steht im Commit `07f585b`; hier steht, wie man ihn
wiederholt, weil eine Prüfung, deren Aufruf man nicht kennt, keine Prüfung ist.

```sh
# C++: der dokumentierte Offline-Pfad, dann die Zahlen, die in diesem Dokument stehen
make -C sculper/tests test
python3 tools/docs/check_counts.py --check        # --write schreibt die Doku neu

# dieselbe Suite unter Sanitizern (findet Überläufe, die ein Release-Build versteckt)
make -C sculper/tests clean
make -C sculper/tests test \
  CXXFLAGS="-std=c++20 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion"

# und mit dem zweiten Compiler (clang ist strenger: -Wconversion schließt -Wsign-conversion ein)
make -C sculper/tests clean && make -C sculper/tests test CXX=clang++

# Python: Richtigkeit (keine Einrückung, keine Formatierung) und die Suiten
ruff check --select F,E9,B,PLE,PLW tools tests bench
python3 tools/quality/mypy_gate.py --check           # --summary zeigt die Dateien, --write friert ein
for d in tools/*/ tests/*/; do python3 -m unittest discover -s "$d" -t "$d" || break; done

# Lizenz, Herkunft, Links, Zahlen, Verträge
python3 tools/legal/check_licenses.py
python3 tools/docs/check_links.py && python3 tools/docs/check_paths.py
python3 tools/docs/progress.py --check && python3 bench/check_budgets.py --check
```

Die Blender-Seite braucht den gepinnten Interpreter und das Wheel; `tools/toolchain/restore.py`
baut beides (CPython 3.13 aus dem Quelltext, `bpy==5.2.5`, Stub-Bibliotheken für X11/GL):

```sh
python3 tools/toolchain/restore.py                      # baut, was fehlt, und prüft danach
eval "$(python3 tools/compat/headless/stub_libs.py --print-env)"
.toolchain/python313/bin/python3.13 tests/python/fetch.py   # 23 gepinnte Dateien, Blob-geprüft
.toolchain/python313/bin/python3.13 tests/python/run.py     # Blenders eigene Tests
.toolchain/python313/bin/python3.13 tests/addons/run.py --bundled-only
.toolchain/python313/bin/python3.13 tests/exporters/run.py  # 9 Szenen × 5 Formate
.toolchain/python313/bin/python3.13 bench/scenes/run.py     # 8 Szenen gegen reference.json
.toolchain/python313/bin/python3.13 tools/compat/sdna_hash.py sdna/ref-5.2.blend \
  --expect sdna/ref-5.2.json
.toolchain/python313/bin/python3.13 tools/compat/bpy_surface.py --check
.toolchain/python313/bin/python3.13 tools/compat/keymap_dump.py --check    # 280 Keymaps
.toolchain/python313/bin/python3.13 tools/compat/keymap_dump.py --coverage  # 137 Tastennamen
```

Zwei Dinge, die dabei aufgefallen sind und die man nicht noch einmal herausfinden muss:

- `fetch.py` kann mit dem selbstgebauten Interpreter nicht über HTTPS laden: `build_python.py`
  baut zlib mit, aber kein OpenSSL, also gibt es kein `_ssl` und `urllib` antwortet „unknown url
  type: https". Das Skript fällt deshalb auf `curl` zurück — der Blob-Hash bleibt die Prüfung,
  nur der Transport ändert sich.
- Der Keymap-Dump braucht **kein laufendes Blender**: Blender 5.2 legt seine Factory-Keymaps als
  Python-Daten ab, im Preset-Verzeichnis `keyconfig` des Wheels unter `SCRIPTS`, und
  `keymap_dump.py` lädt diese Daten direkt. Wichtig ist die Gegenprobe: ein `bpy`, das die
  Keymap-Daten nie geladen hat, meldet 108 Keymaps mit 12 Bindings und sieht wie ein gültiger Dump
  aus — `--write`/`--check` verweigern deshalb alles unter 1.000 Bindings.
- Ein Test, der seine Eingabedatei nicht findet, darf nicht grün werden. `test_btheme_writer`
  meldete früher „skipping" und endete mit 0; jetzt sucht er vier Pfade und schlägt fehl.

## 9. Fehlerkultur

- **Bugs mit Reproduktion** sind wertvoller als Feature-Requests; Triage binnen 48 h.
- **Performance-Bugs** sind P1, wenn sie ein Budget reißen — unabhängig von der Optik.
- **Paritäts-Bugs** sind P0, wenn sie Daten beschädigen oder Dateien unlesbar machen.
- **Kein Silent Failure:** Jede Degradation (LOD, Qualitätsstufe, Fallback-Renderer) wird sichtbar
  angezeigt und ist abschaltbar — Nutzer:innen müssen wissen, was das Programm tut.
- **Kein Netz in Tests:** Ein Test, der eine echte Registry, einen echten DNS-Lookup oder eine
  echte Uhrzeit braucht, ist kein Test, sondern eine Verfügbarkeitsmessung. Das Binden erfolgt
  über eine austauschbare Funktion, die *beim Aufruf* nachgeschlagen wird (`prober if prober is
  not None else probe`) — nicht über ein Default-Argument `prober=probe`, das die Live-Funktion
  schon beim Import festnagelt. Genau daran ist `tools/legal` gescheitert: lokal grün (Netz da,
  kein Rate-Limit), im CI rot alle paar Läufe, weil ein anonymer Runner von der GitHub-API 403
  bekommt und jeder Kandidat zu `unknown` wird. Der Fehler sah nach Flakiness aus, war aber ein
  Attrappen-Test. Ein Regressionstest stellt jetzt eine 503-Welt und verlangt Exit 1, ohne das
  Netz zu berühren.

## 10. Werkzeuge

| Zweck | Werkzeug |
| --- | --- |
| CI | GitHub Actions (Windows-Runner) + selbstgehostete Perf-Runner |
| Build | CMake + Ninja + sccache |
| Profiling | Tracy, GPU-Timestamps, Windows Performance Analyzer |
| Speicher | ASAN/UBSAN, Dr. Memory, eigene Allocator-Statistik |
| Bilder | `oiiotool`/`idiff`, eigene SSIM-Implementierung |
| Fuzzing | libFuzzer (clang-cl) mit Seed-Korpus |
| Crash | MiniDump + Symbolserver (intern), opt-in Telemetrie |
