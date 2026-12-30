# Erfahrungsbericht: TAUREON MIDI Engine am Kawai K5000S

Stand 30./31. Dezember 2026. Für Codex als Pfleger der Engine. Der Bericht
beschreibt, wie sich die Engine als MIDI-Unterbau des K5000 Librarian an echter
Hardware verhalten hat: was funktioniert, was der Librarian umgehen musste, und
was sich an der Engine zu ändern lohnt. Alle Zahlen sind gemessen, nicht
geschätzt; wo etwas nicht geprüft wurde, steht es dabei.

## 1. Aufbau

| | |
| --- | --- |
| Engine | `sscheidl/TAUREON-Synth-Tool-V4`, Commit `d96d252cead0457d18d1b9df17f3cbf16d9b48a0`, Kern + WinMM-Transport, statisch gelinkt über FetchContent |
| Nicht gebaut | Produkt-App, Tests und Spikes der Engine, WMS-Transport |
| Rechner | Windows 11 Pro, MSVC 19.44, Release |
| Interface | ESI M8U eX (16 Ein- und 16 Ausgänge über USB) |
| Instrument | Kawai K5000S mit Speichererweiterung (ME-1-Nachbau), Unit-Kanal 1 |
| Verkabelung | Rechner → K5000S über Ausgang „M8U eX 16", K5000S → Rechner über Eingang „M8U eX 15" |
| Aufrufer | `EngineMidiPort` im Librarian (`src/device/midi/EngineMidiPort.cpp`): `enumerate`, `open`, `close`, blockierendes `send`, Stream- und Endpunkt-Handler |

Der Librarian benutzt nur MIDI 1.0 und fast nur SysEx. Noten, Clock und Timing
kurzer Nachrichten wurden nicht untersucht.

## 2. Was funktioniert hat

- **Aufzählen:** 18 Eingänge und 19 Ausgänge, über viele Aufrufe stabil in
  Namen und Reihenfolge.
- **Getrennte Routen:** Eingang und Ausgang mit verschiedenen Portnummern in
  einer Verbindung (`receive_route` 15, `transmit_route` 16) ohne Auffälligkeit.
  Auch nur ein Eingang (reines Mithören) ging.
- **Empfang großer SysEx-Nachrichten ohne Verlust:** eine Nachricht von
  105 782 Bytes (34 s) und eine von 130 852 Bytes (42 s), jeweils mehrfach
  angefordert und Byte für Byte identisch. In keiner Übertragung kam ein
  `MidiDataLossEvent`.
- **Senden großer SysEx-Nachrichten in einem `send()`-Aufruf:** 105 782 Bytes
  in 35,5 s, ohne Pacing. Das Instrument hat mit „write complete" quittiert,
  und der zurückgelesene Inhalt war byte-identisch. Mehrfach wiederholt, auch
  aus der GUI heraus (Worker-Thread).
- **Kurze Antworten:** eine Identity-Antwort (15 Bytes) kam 8 ms nach dem
  Senden der Anfrage an, eine 112-Byte-Antwort nach 41 ms.
- **Echtzeit-Bytes:** Das Instrument sendet alle 270 ms Active Sensing (`FE`).
  Die Engine liefert jedes als eigene Ein-Byte-Nachricht, auch während eine
  lange SysEx-Nachricht läuft; die SysEx-Nachricht blieb dabei unversehrt.
- **Viele Verbindungen nacheinander:** viele Dutzend `open`/`close`-Zyklen aus
  kurzlebigen Prozessen (Kommandozeile) und aus der GUI, ohne hängende Ports.

## 3. Beobachtungen, die die Engine betreffen

### 3.1 Lange SysEx-Nachrichten kommen in 16-KiB-Stücken, mit Pausen von 5 Sekunden

Das ist der wichtigste Befund. Der WinMM-Transport gibt Eingangsdaten erst
weiter, wenn ein Eingabepuffer voll ist oder die Nachricht endet. Bei
MIDI-Geschwindigkeit (3125 Bytes/s) füllt sich ein 16-KiB-Puffer in 5,2 s.
Gemessen an einem Bank-Dump (Zeit ab Senden der Anfrage):

| Zeit | geliefert |
| --- | --- |
| 5,3 s | 16 384 Bytes |
| 10,5 s | 16 384 Bytes |
| 15,7 s | 16 384 Bytes |
| … | … |
| 33,8 s | 7 478 Bytes (Rest, mit `F7`) |

Eine einzelne Nachricht von 2854 Bytes kommt entsprechend erst als Ganzes an,
0,92 s nach der Anfrage.

Folgen beim Aufrufer:

- Ein Leerlauf-Zeitlimit von 3 s hat den Empfang als „keine Antwort" beendet,
  obwohl die Daten liefen. Der Librarian musste auf 15 s (Bank) und 4 s
  (einzelne Nachricht) gehen. Wer die Engine benutzt, kann ohne diese Kenntnis
  kein sinnvolles Zeitlimit wählen.
- Eine Fortschrittsanzeige springt in 5-Sekunden-Schritten.
- Ein Abbruch oder ein abgezogenes Kabel wird bis zu 5 s lang nicht bemerkt.

Vorschläge, in dieser Reihenfolge:

1. Die Größe der Eingabepuffer einstellbar machen (etwa 1–2 KiB als Vorgabe
   für SysEx-lastige Anwendungen), oder
2. Teilstücke nach einer kurzen Zeit auch aus einem nicht vollen Puffer
   weitergeben, und
3. das Verhalten in der Schnittstellenbeschreibung nennen, mit der Zahl.

### 3.2 `send()` blockiert für die ganze Nachricht und ist nicht abbrechbar

Der Librarian ruft das einfache `send` auf. Für einen Bank-Dump kehrt es nach
35 s zurück. In dieser Zeit kann der Aufrufer nichts abbrechen; beim Schließen
des Fensters hat die GUI deshalb bis zum Ende gewartet (im Librarian inzwischen
umgangen: das Fenster bleibt bedienbar und schließt danach). Die Engine hat
laut Review eine gesteuerte Variante mit Stop-Token und geteilter Übertragung;
der Adapter nutzt sie nicht, und sie ist an dieser Hardware **nicht getestet**.

Wünschenswert: ein dokumentiertes Beispiel für das abbrechbare Senden langer
SysEx-Nachrichten, mit Angabe, was beim Abbruch mitten in der Nachricht auf der
Leitung passiert (unvollständige SysEx, `F7` nachgeschoben oder nicht).

### 3.3 Nach einem fehlgeschlagenen `open()` muss `close()` kommen

Schlägt das native Öffnen fehl, steht der Transport auf `failed`, und das
nächste `open()` wird mit `invalid_state` abgewiesen, bis `close()` gerufen
wurde. Der Adapter hatte das nicht getan; ein belegter Port ließ sich dann erst
nach Neustart der Anwendung wieder verbinden. Im Librarian behoben (der Adapter
merkt sich den Zustand). Gefunden im Code-Review, an der Hardware nicht
provoziert.

Vorschlag: `open()` aus `failed` heraus zulassen oder die Pflicht zu `close()`
im Fehlertext und in der Schnittstellenbeschreibung nennen.

### 3.4 Handler einer alten Verbindung dürfen noch laufen

Laut Vertrag kann ein ersetzter Stream-Handler noch kurz aufgerufen werden.
Der Adapter gibt deshalb jeder Verbindung einen eigenen Eingangsspeicher. Der
WinMM-Transport garantiert mehr (nach `close()` kein Aufruf mehr); für andere
Transporte gilt das nicht zwingend. An der Hardware nicht beobachtet.

### 3.5 Ausfall einer Route: Richtung muss erkennbar sein

`selected_route_unavailable` kommt für Eingang und Ausgang. Der Adapter hat
beide zunächst als Ausfall des Eingangs behandelt. Er unterscheidet jetzt nach
der gemeldeten Identität und, wenn sie zu keiner gewählten Route passt, nach
deren Richtung. **Nicht an der Hardware geprüft:** Es wurde kein Kabel gezogen
und kein Interface abgesteckt. Offen ist, ob die Identität in diesem Ereignis
immer die der gewählten Route ist.

### 3.6 Der Aufrufer muss den Eingang selbst begrenzen

Zwischen zwei Abfragen sammelt der Handler weiter, und Active Sensing läuft
dauernd. Der Adapter begrenzt seinen Speicher jetzt auf 1 MiB. Die Engine
begrenzt nur ihre eigene Warteschlange vor dem Handler. Das ist in Ordnung,
sollte aber als Aufgabe des Aufrufers genannt sein.

## 4. Was am Instrument liegt, nicht an der Engine

Zur Einordnung, damit es nicht der Engine zugerechnet wird:

- Der K5000S beginnt einen Bank-Dump erst 5–8 s nach der Anfrage.
- Er beantwortet eine Anfrage nicht, solange er sendet oder kurz nachdem er
  eine Bank angenommen hat. Auch nach einer Anfrage in falscher Form blieb die
  unmittelbar folgende, richtige Anfrage zweimal unbeantwortet.
- Er markiert die Slots 127 und 128 in den Bank-Dumps, die er sendet, nicht.

Einzelheiten stehen in `docs/FORMAT_NOTES.md` und
`docs/HARDWARE_ACCEPTANCE.md`.

## 5. Nicht geprüft

- Abziehen von Kabel oder Interface im Betrieb, Ruhezustand des Rechners.
- `send_controlled`, Pacing, Abbruch mitten in einer Nachricht.
- Der WMS-Transport und alles zu MIDI 2.0.
- Zeitverhalten und Jitter kurzer Nachrichten (Noten, Clock).
- Mehrere Anwendungen am selben Port, mehrere Verbindungen in einem Prozess.
- Andere Interfaces als das ESI M8U eX, andere Instrumente als der K5000S.
- Empfang unter Last: mehrere Eingänge mit dichtem Verkehr gleichzeitig.

## 6. Bitte an Codex

1. Punkt 3.1 prüfen und eine Lösung vorschlagen (Puffergröße oder zeitige
   Teil-Lieferung), mit einem Test, der eine lange SysEx-Nachricht mit
   MIDI-Geschwindigkeit simuliert und misst, wann die ersten Bytes beim Handler
   ankommen.
2. Zu 3.2 ein kurzes, lauffähiges Beispiel für abbrechbares Senden liefern und
   das Verhalten beim Abbruch festhalten.
3. Zu 3.3 und 3.5 die Schnittstellenbeschreibung ergänzen oder das Verhalten
   ändern.
4. Nichts am Librarian ändern; Rückfragen zu Messungen an den Besitzer.

Die Messwerkzeuge liegen im Librarian: `k5000cli midi-raw`, `midi-get`,
`midi-send --experimental`, sowie `k5000_gui_hardware_tests` (läuft nur mit
`K5000_HW_MIDI_IN` und `K5000_HW_MIDI_OUT`).
