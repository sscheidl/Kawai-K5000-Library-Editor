# Auftrag: unabhängige Prüfung des MIDI-Ports und der GUI-Erweiterungen (Codex, lokal)

Für einen Codex-Chat, der **lokal** im Klon von `sscheidl/Kawai-K5000-Library-Editor`
läuft. Diesen Text vollständig als erste Nachricht einfügen.

---

## Ziel

Den Code aus zwei gemergten Pull Requests unabhängig prüfen und die Befunde in **einem
Bericht** festhalten. Du änderst keinen Produktcode: Codex berichtet, Claude Code behebt,
Codex prüft nach (wie in `docs/CODEX_HANDOFF.md`).

- Prüfstand: `origin/main` bei `b72180b`.
- Prüfumfang: `git diff a4cc134 b72180b` — 43 Dateien, rund 3150 neue Zeilen.
  - PR 20 (`d25ed1e`): Dateien auf Bank-Slots, Drag-out, Zurück/Vor, Einstellungsseite.
  - PR 21 (`01f56bd`): echter MIDI-Port über die TAUREON MIDI Engine, SysEx-Seite,
    Empfangen und Senden.

Der automatische Codex-PR-Review lief für beide PRs ohne Befund, aber nur rund 30 Sekunden
und erst nach dem Merge. Dieser Auftrag ist die gründliche Prüfung.

**Glaube nichts ungeprüft:** weder den Kommentaren im Code noch den Commit-Texten, der
Doku, den Testnamen oder diesem Auftrag. Wo eine Behauptung und der Code auseinandergehen,
ist der Code die Tatsache und die Behauptung der Fehler.

## Harte Regeln

1. **Kein echter MIDI-Verkehr.** Du öffnest keinen MIDI-Port, sendest nichts und forderst
   nichts an. Am Rechner hängen echte Geräte; ein gesendeter Dump überschreibt deren
   Arbeitsspeicher. Erlaubt ist nur `k5000cli midi-ports` (listet Ports, öffnet nichts).
   Die SysEx-Seite der Anwendung nicht von Hand mit echten Ports verbinden.
2. **Kein Produktcode wird geändert.** Erlaubt sind neue Tests, die einen Befund belegen
   (roter Test = Beleg), und der Bericht. Kein Test wird abgeschwächt oder übersprungen.
3. **Korpus und Quelldateien sind read-only.** Nichts aus dem privaten Korpus committen,
   keine Dateinamen, keine Pfade (`docs/OPEN_QUESTIONS.md` Q2). Der Korpus wird für diese
   Prüfung nicht gebraucht.
4. **Kein Push auf `main`, kein Merge.** Eigener Branch `codex/review-midi-<datum>`,
   Draft-PR nur mit Bericht und Beleg-Tests.
5. **Q4 nicht lockern:** kein Schreibpfad wird per Default eingeschaltet, kein
   Verification-Level angehoben.
6. Keine Treiber-, Windows- oder Git-Konfiguration ändern. Keine Hardwarefreigabe behaupten.
7. Build-Ordner nur unter `build/` im Projekt anlegen und am Ende wieder löschen
   (`build/core-only` gehört dem Besitzer und bleibt).

## Bauen und Testen

Windows 11, PowerShell. Qt 6.10.3 liegt unter `C:\Tools\Qt\6.10.3\msvc2022_64`
(`docs/TOOLCHAIN.md` nennt noch den alten Pfad `C:\Qt`).

```powershell
$env:PATH = "C:\Tools\Qt\6.10.3\msvc2022_64\bin;$env:PATH"; $env:QT_QPA_PLATFORM = 'offscreen'
cmake -S . -B build/review -G "Visual Studio 17 2022" -A x64 "-DCMAKE_PREFIX_PATH=C:/Tools/Qt/6.10.3/msvc2022_64"
cmake --build build/review --config Release --parallel 6
ctest --test-dir build/review -C Release --output-on-failure
```

Erwartet: 275 von 275 bestanden (33 Golden-Tests überspringen ohne Korpus). Mit
`-DK5000_ENABLE_MIDI=OFF` (so baut Linux): 269 von 269. Der Configure-Schritt lädt die
TAUREON MIDI Engine von GitHub. Formatprüfung: clang-format 19, `ColumnLimit` 110.

Die Tests öffnen keinen echten Port: Die Unit-Tests nutzen einen geskripteten
`IMidiTransport`, die GUI-Tests einen `FakeK5000Port`. Prüfe, dass das stimmt, bevor du
die Suite startest (siehe Schwerpunkt 6).

## Schwerpunkte

Die Reihenfolge ist die Priorität. Zu jedem Punkt steht, was behauptet wird und was zu
prüfen ist.

### 1. Sendepfad — kann etwas ungewollt an das Gerät gehen?

`src/gui/DeviceController.cpp` (`sendSlot`, `sendBank`, `start`), `src/gui/DevicePanel.cpp`,
`MainWindow::sendConfirmPrompt`.

Behauptet: Gesendet wird nur, wenn der Sitzungsschalter „Enable Bank and SysEx Writing" an
ist **und** der Nutzer diese eine Sendung bestätigt hat. Ohne gesetztes `confirmSend` wird
nie gesendet. Gesendet wird genau der Inhalt des benannten Slots bzw. der benannten Bank,
auf dem Unit-Kanal aus den Einstellungen.

Zu prüfen:
- Gibt es einen Weg an Schalter oder Bestätigung vorbei (direkter Aufruf, Tastatur,
  Doppelklick, Signal während `busy()`, Zustandswechsel zwischen Bestätigung und Start)?
- Zwischen Bestätigung und Senden vergeht Zeit auf einem anderen Thread. Kann sich der
  Workspace oder der Kanal dazwischen ändern, sodass etwas anderes gesendet wird als
  bestätigt? (`patch` und `entries` werden vorher kopiert — stimmt das für beide Pfade?)
- Sendet `identify`, `receiveSingle`, `receiveBank` wirklich nur Requests? Sendet
  `receiveManualDump` wirklich nichts?
- Passt `deviceBank()` für alle vier Bänke, und stimmen Slot und Kanal im gesendeten Frame?
- Was passiert bei einem Preset, das nicht `Valid` ist, dessen Quelle fehlt oder das
  `containerSuspect` ist? `sendSlot` prüft selbst, `sendBank` über `bankContent`.

### 2. Threads und Lebensdauer

`DeviceController::start`, Destruktor, `cancel`, `setPort`; `MainWindow::closeEvent`.

Behauptet: Genau ein Austausch zur Zeit. Solange `busy()` gilt, fasst der GUI-Thread den
Port nicht an (kein `refresh`, `open`, `close`). Das Ergebnis läuft über einen
eingereihten Aufruf auf dem GUI-Thread.

Zu prüfen:
- Data Races: Was liest der GUI-Thread vom Port, während der Worker läuft
  (`connected()`, `canSend()`, `canReceive()`, `lastError()`)? In `EngineMidiPort` sind
  `sending_` und `receiving_` einfache `bool`.
- Fenster schließen während eines laufenden Austauschs, besonders während eines langen
  `send()`: Der Destruktor wartet auf den Thread. Kann das hängen? Was wird aus dem
  eingereihten Abschluss-Lambda, wenn der Controller vorher zerstört wird?
- `captureFilePrompt` öffnet einen modalen Dialog im Abschluss-Lambda. Was kann der Nutzer
  währenddessen auslösen (zweiter Austausch, Trennen, Fenster schließen)? `thread_` ist an
  dieser Stelle schon `nullptr`, `busy()` also falsch.
- `cancel_` wird beim Start zurückgesetzt. Kann ein Abbruch verloren gehen oder einen
  späteren Austausch treffen?
- Reihenfolge der Member in `MainWindow` (`controller_`, `device_`, `devicePanel_`) und
  damit die Zerstörungsreihenfolge.

### 3. Engine-Adapter

`src/device/midi/EngineMidiPort.cpp`, Header daneben, `SystemMidiPort.cpp`. Der Vertrag
steht in der Engine: `build/review/_deps/taureon_midi_engine-src/include/taureon/transports/IMidiTransport.hpp`.

Behauptet: Die Handler halten nur den `Inbox` (per `shared_ptr`), nie das Port-Objekt.
Von der Engine gemeldeter Datenverlust wird als `PortStatus::Error` gemeldet und die
umliegenden Bytes werden verworfen.

Zu prüfen:
- Hält der Adapter den Vertrag ein (Serialisierung von `enumerate`/`open`/`close`/`send`,
  kein Steueraufruf aus einem Handler, Handler dürfen nach `set_*` noch laufen)?
- `open()` ruft erst `close()`, setzt dann die Handler und öffnet. `close()` schließt
  erst und löscht dann die Handler. Ist diese Reihenfolge richtig, auch wenn `open()`
  fehlschlägt oder `close()` einen Fehler meldet?
- **Bekannter Verdacht:** Der `Inbox` wächst unbegrenzt, solange verbunden ist und kein
  Austausch läuft (niemand ruft `poll()`). Bestätigen oder widerlegen, Größenordnung
  abschätzen.
- Der Stream-Handler hängt alle MIDI-1-Nachrichten an, auch Nicht-SysEx. Kommt
  `sysex::FrameAssembler` damit zurecht (Kanalnachrichten, Running Status, Realtime mitten
  im SysEx)? Liefert der WinMM-Transport lange SysEx als ganze Nachricht oder in Stücken,
  und ist der Adapter für beides richtig?
- Nach einem gemeldeten Verlust: Kann ein unvollständiger Dump trotzdem als vollständig
  durchgehen (Reste im `Receiver` oder im `FrameAssembler`)?
- Fehlerabbildung in `statusOf()`; ist `lastError()` nach jedem Fehlerpfad gesetzt?
- Der Endpoint-Handler vergleicht nur mit der Eingangs-Route. Was ist, wenn der Ausgang
  verschwindet?

### 4. Empfangspfad — Dateien und Import

`DeviceController::keepDump`, `receiveSingle`, `receiveBank`, `receiveManualDump`;
`AppController::importInto`, `placeImported`, `placeAtSourceSlots`.

Behauptet: Der Dump wird byte-genau so gespeichert, wie er ankam (`reply.frame`), über
`writeNewFileExactly`, das nie eine bestehende Datei ersetzt. Presets kommen nur über den
normalen Importer in die Library. Ein belegter Slot wird nie überschrieben.

Zu prüfen:
- Ist `reply.frame` wirklich der empfangene Frame, in beiden Request-Pfaden von
  `K5000Session`?
- Der Nutzer wählt den Dateinamen frei. Was passiert ohne Endung `.syx` (Datei
  geschrieben, aber der Importer ignoriert sie)? Was bei einem Pfad in einen nicht
  vorhandenen Ordner?
- Platzieren nach Bank-Empfang mit `keepSourceSlots`: Landet jedes Preset im richtigen
  Slot der richtigen Bank? Was, wenn die Datei schon in der Library ist oder dieselben
  Presets aus einer anderen Datei stammen (`placeImported` sucht über `normalizedSource`)?
- Läuft schon ein Import, wird nur gespeichert. Ist die Meldung dann richtig und geht
  nichts verloren?
- `receiveManualDump` baut `Receiver` und Auswertung selbst nach, statt `K5000Session` zu
  nutzen. Stimmen Timeouts, Kanalprüfung und Ergebnisabbildung?

### 5. Build und Abhängigkeit

`cmake/Dependencies.cmake` (`k5000_provide_midi_engine`), `src/device/CMakeLists.txt`,
`CMakeLists.txt`.

Zu prüfen:
- Ist der Pin wirklich fest (Commit-Hash, kein Branch)? Lässt sich der Build ohne Netz
  wiederholen, und was passiert ohne Netz beim ersten Mal?
- Die `TAUREON_*`-Optionen werden mit `FORCE` in den Cache geschrieben. Nebenwirkungen?
- `EXCLUDE_FROM_ALL` greift erst ab CMake 3.28; das Projekt verlangt 3.24. Was passiert
  darunter mit den `install()`-Regeln der Engine?
- Wird außer Engine-Kern und WinMM-Transport etwas gebaut oder gelinkt?
- Lizenz: Die Engine ist MIT. Reicht der Eintrag in `docs/THIRD_PARTY_NOTICES.md` für das
  portable CI-Artefakt, oder muss der Lizenztext mit?

### 6. Tests — prüfen sie, was sie vorgeben?

`tests/unit/test_device_midi_port.cpp`, die sechs plus vier neuen Fälle am Ende von
`tests/gui/test_gui.cpp`, `tests/unit/test_workspace.cpp` (`planPlaceEach`).

Zu prüfen:
- Erzeugt irgendein Test einen echten Port? `MainWindow` baut im Konstruktor einen
  `DeviceController` mit `makeSystemMidiPort()`; `DevicePanel::showEvent` liest die
  Portliste. Was davon passiert in Tests, die die SysEx-Seite nie zeigen, und in denen,
  die `setPort()` erst danach aufrufen?
- Die GUI-Tests laufen mit echter Zeit (Timeouts 250 bis 400 ms, ein `qWait(150)`). Wie
  anfällig ist das auf einem langsamen CI-Runner?
- Welche Fehlerpfade haben keinen Test (Port-Fehler mitten im Bank-Empfang, Verlust
  während des Wartens, Abbruch während eines Requests, Schließen des Fensters während
  eines Austauschs)?

### 7. PR 20 — GUI-Erweiterungen

`src/gui/Models.cpp` (`isInternalDrag`, `mimeData`, `BankModel::handleDrop`),
`AppController.cpp` (`filesForDrag`, `dropFilesOnSlot`, `placeImported`),
`MainWindow.cpp` (`NavigationButtons`, Verlauf, `dropOnDiskPage`), `Panels.cpp`
(`SettingsPanel`, `MultisPanel::eventFilter`), `Workspace::planPlaceEach`.

Zu prüfen:
- `filesForDrag` schreibt bei **jedem** `mimeData()`-Aufruf KA1-Kopien in einen
  temporären Ordner und löscht den Ordner des vorletzten Zugs. Wann ruft Qt `mimeData()`
  auf (auch bei Kopieren in die Zwischenablage)? Kann der Explorer eine Datei lesen
  wollen, die schon gelöscht ist?
- Hat ein interner Zug immer Vorrang vor den mitgeführten Datei-URLs, in allen Zielen
  (Library, Bank, Disk-Seite, Multis-Seite)? Auf der Disk-Seite zählen eigene Züge
  absichtlich als Dateien.
- `dropFilesOnSlot` stellt die KAA-Rückfrage per `QTimer::singleShot(0, …)` zurück. Was,
  wenn sich bis dahin der Zustand ändert (Import gestartet, Projekt gewechselt)?
- `NavigationButtons` ist ein Ereignisfilter auf der ganzen Anwendung. Schluckt er
  Maustasten, die ein Dialog oder ein anderes Fenster bräuchte?
- `planPlaceEach`: Wird der ganze Plan abgelehnt, wenn ein Slot belegt, ungültig oder
  doppelt genannt ist? Ist es ein einzelner Undo-Schritt?
- Einstellungsseite: Bleiben Menüeintrag und Checkbox in jedem Fall synchron, auch wenn
  eine Aktion ihr Umschalten ablehnt (ME-1 mit belegter Bank E/F)?

### 8. Doku gegen Code

`docs/KNOWN_LIMITATIONS.md` (Abschnitt MIDI), `docs/OPEN_QUESTIONS.md` (Q9),
`docs/UI_SPEC.md`, `docs/TEST_MATRIX.md`, `docs/HARDWARE_ACCEPTANCE.md`, `README.md`,
`CHANGELOG.md`.

Zu prüfen: Behauptet die Doku irgendwo mehr, als der Code tut oder die Tests belegen?
Stimmen die Testzahlen? Steht an jeder Stelle, dass nichts an Hardware geprüft ist?

## Ergebnis

Ein Bericht `docs/REVIEW_<datum>_MIDI.md` auf dem Branch `codex/review-midi-<datum>`, als
Draft-PR. Aufbau:

1. **Was geprüft wurde und was nicht** — auch, was du nicht bauen oder ausführen konntest.
2. **Befunde**, schwerste zuerst. Je Befund:
   - Stufe: P1 (Datenverlust, ungewolltes Senden, Absturz), P2 (falsches Verhalten),
     P3 (Doku, Wartbarkeit);
   - Datei und Zeile;
   - das konkrete Szenario: welche Eingabe oder welcher Zustand führt zu welchem Fehler;
   - Beleg: ein roter Test, eine Ausgabe oder die Herleitung aus dem Code;
   - ob bestätigt oder nur plausibel.
3. **Geprüft und in Ordnung** — die Behauptungen oben, die du nachvollzogen hast.
4. **Offene Fragen an den Besitzer.**

Keine Behebungen im Bericht ausformulieren, höchstens die Richtung in einem Satz. Keine
Stilanmerkungen, wenn sie kein Verhalten ändern. Findest du nichts, sag das und nenne,
was du dafür geprüft hast.
