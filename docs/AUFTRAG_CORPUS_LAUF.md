# Auftrag: alle Corpus-Läufe nachholen (lokaler Chat mit Corpus-Zugriff)

Für einen neuen Claude-Code-Chat, der **lokal auf dem Rechner mit dem Referenz-Corpus**
läuft, mit dem lokalen Klon von `sscheidl/Kawai-K5000-Library-Editor` als Arbeitsordner.
Diesen Text vollständig als erste Nachricht einfügen.

---

## Ziel

Alle Golden-Tests gegen den privaten Referenz-Corpus ausführen, die bisher nie gegen ihn
gelaufen sind. Die Ergebnisse auswerten und in die Doku eintragen. Fehler nicht wegtesten,
sondern melden und, wo eindeutig, im Code beheben. Ergebnis ist **ein Draft-PR** plus ein
Statuskommentar in Issue 3. Ausgangsstand ist `origin/main` bei `8ed496e` (Merge von PR 11)
oder neuer.

Hintergrund: Der Corpus ist privat und wird nie committet (`docs/OPEN_QUESTIONS.md` Q2).
Bisher liefen nur die 8 Parser-Tests (`test_corpus.cpp`) gegen ihn. Die Bibliotheks-Tests
(`test_library_corpus.cpp`) liefen in einer früheren Sitzung unter Linux, vor E2c–E5. Alle
übrigen Tests liefen nur gegen synthetische Ersatzdaten:

| Datei | Tests | Prüft |
| --- | --- | --- |
| `tests/golden/test_corpus.cpp` | 8 | KA1/KAA-Parser, Prüfsummen, Extraktion, Manifest |
| `tests/golden/test_library_corpus.cpp` | 8 | Import (jetzt inkl. `.SYX`), Export, Projekte, Quellen unverändert |
| `tests/golden/test_image_corpus.cpp` | 5 | FAT12-Leser/-Builder auf den 15 `.IMG`, Abgleich mit mtools/`fsck.fat` |
| `tests/golden/test_rename_corpus.cpp` | 5 | KA1-Umbenennen (E2b), Zeichensatz der Namen |
| `tests/golden/test_sysex_corpus.cpp` | 2 | Aufteilung der 42 `.SYX`, Header-Muster |
| `tests/golden/test_formats_corpus.cpp` | 5 | KAA-Builder-Neuaufbau und Kit-Zeiger-Regel, KCA, SysEx-Layout und Re-Encoding, CR/LF-Probe |

## Harte Regeln (aus Issue 3 und den Projektentscheidungen)

1. **Corpus und Quelldateien sind read-only.**
   - Nichts in den Corpus-Ordner schreiben. Nichts daraus verschieben, umbenennen oder löschen.
   - Die Tests schreiben nur in Temp-Ordner. Das prüfen, bevor du etwas startest.
2. **Nichts aus dem Corpus committen oder veröffentlichen:**
   - keine Presets und keine Dateiinhalte,
   - keine Original-Dateinamen,
   - keine privaten Pfade.
   - In Doku, PR und Issue nur aggregierte Zahlen.
   - Die `WARN`-Ausgaben der Tests enthalten Pfade: Roh-Logs nie auf GitHub posten.
3. **Keine MIDI-Ports** enumerieren, öffnen oder beschreiben. Keine Treiber- oder
   Windows-Konfiguration ändern. Keine Hardwarefreigaben behaupten.
4. **Kein Push auf `main`, kein Merge.** Eigener Branch `claude/corpus-run-<datum>`,
   Draft-PR, Merge nur auf ausdrückliche Freigabe des Besitzers.
5. **Q4 nicht lockern.**
   - Kein Schreibpfad wird ohne ausdrückliche Zustimmung des Besitzers per Default
     eingeschaltet.
   - Verification-Levels darfst du im PR nur **vorschlagen**, belegt durch die Ergebnisse.
     Hochgesetzt werden sie erst nach Zustimmung, im selben Commit wie die Belege.
6. **Kein Test wird abgeschwächt, übersprungen oder umgeschrieben, nur damit er grün wird.**
   Ein roter Test ist ein Befund. Erst klären, ob der Code, die dokumentierte Regel oder
   die Testannahme falsch ist, und das im PR begründen.
7. Review-Regel des Repos:
   - Jede PR bekommt ein unabhängiges Review durch einen Review-Agenten.
   - Codex (`@codex review`) nur, wenn Code an Schreibpfaden (KA1/KAA/SysEx/IMG) geändert
     wird. Pro PR höchstens einmal anfordern; bei Kontingent-Limit nicht wiederholen.

## Schritte

### 1. Ausgangslage prüfen

- `git status`, `git fetch origin`, `git log -1 origin/main`. Nichts Uncommittetes
  überschreiben.
- Branch anlegen: `git switch -c claude/corpus-run-<datum> origin/main`.
- Den Corpus-Ordner vom Besitzer erfragen oder bestätigen lassen. Es muss der entpackte
  Ordner sein.
- Erwarteter Umfang (Stand 2026-08-23):
  - 963 `.KA1`, 76 `.KAA`, 42 `.SYX`, 13 `.KCA`, 5 `.KRA`, 15 `.IMG`.
  - Weicht das ab, Zahlen notieren. Die fest eingetragenen Zahlen in den Tests gelten nur
    für genau diesen Stand (`isSurveyedCorpus`).
- Prüfen, dass der Corpus nicht im Repo liegt und nicht von Git erfasst wird.

### 2. Bauen (Windows, MSVC, ohne GUI genügt)

Siehe `docs/TOOLCHAIN.md`. In einer *x64 Native Tools*-Konsole bzw. mit Ninja aus den Build
Tools:

```
cmake -S . -B build/corpus -G Ninja -DK5000_BUILD_GUI=OFF -DCMAKE_BUILD_TYPE=Release -DK5000_REFERENCE_CORPUS="<Corpus-Ordner>"
cmake --build build/corpus
```

Alternativ: `cmake --preset core-only -DK5000_REFERENCE_CORPUS="<Corpus-Ordner>"`.

Dann einmal `ctest --test-dir build/corpus` laufen lassen. Unit- und CLI-Tests müssen grün
sein, bevor die Corpus-Ergebnisse etwas bedeuten.

### 3. Corpus-Läufe

Logs **außerhalb** des Repos und des Corpus ablegen, z. B. `%TEMP%\k5000-corpus-logs\`.

```
build\corpus\bin\k5000_golden_tests.exe "[golden]" -s --out "%TEMP%\k5000-corpus-logs\golden-full.txt"
build\corpus\bin\k5000_golden_tests.exe "[golden]" --out "%TEMP%\k5000-corpus-logs\golden-summary.txt"
```

**Disk-Images:** `test_image_corpus.cpp` vergleicht mit **mtools** und **`fsck.fat`
(dosfstools)**.
- Unter Windows fehlen sie in der Regel. Dann diese 5 Tests zusätzlich unter **WSL oder
  Linux** laufen lassen: gleicher Branch, `-DK5000_REFERENCE_CORPUS=/mnt/<laufwerk>/…`, und
  `K5000_REQUIRE_FAT_TOOLS=1` setzen, damit fehlende Werkzeuge den Lauf rot machen statt ihn
  still zu überspringen.
- Unter WSL: `sudo apt-get install -y mtools dosfstools`. Das ist eine Softwareinstallation
  in WSL, keine Windows-Konfiguration. Vorher den Besitzer fragen.

```
K5000_REQUIRE_FAT_TOOLS=1 build/corpus/bin/k5000_golden_tests "[image]" -s
```

Zusätzlich die Python-Sonden, read-only, als Gegenprobe zu den C++-Tests:

```
python -I tools/research/ka1_checksum_probe.py "<Corpus-Ordner>"
python -I tools/research/ka1_source_probe.py   "<Corpus-Ordner>"
python -I tools/research/kaa_pointer_probe.py  "<Corpus-Ordner>"
```

Wenn alles durch ist: prüfen, dass im Corpus-Ordner keine Datei verändert wurde. Die Tests
prüfen Größe, Änderungszeit und SHA-256 selbst; trotzdem `git status` im Repo und einen
Blick auf neue Dateien im Corpus werfen.

### 4. Auswerten

Für jede der 33 Golden-Tests festhalten: bestanden, fehlgeschlagen oder übersprungen (mit
Grund). Dazu die Messwerte aus den `warning:`-Zeilen. Besonders wichtig:

- **Umbenennen (E2b):**
  - gültige Presets, umbenannt, Identität und Rückbenennung;
  - Namen, die der Writer nicht reproduzieren kann (0x7F, leer);
  - Zeichen-Histogramm;
  - Gruppen „gleiches Preset unter mehreren Namen“ und ob deren Prüfsummen-Delta stimmt.
- **KAA-Builder (E2c):**
  - ADD-Quellen, bei denen der Kit-Zeiger zur Quellen-Regel passt (Soll: alle);
  - Zahl der sauberen Banken, davon neu gebaut;
  - Kit-Zeiger an derselben Position wie im Original (Soll: 0 Abweichungen);
  - Banken, die bis zum Datenende identisch sind.
- **KCA (E2d):** Dateigrößen (Soll: alle 6592), Prüfsummen OK von N Multis,
  Sektions-Banken, Sektionen außerhalb des gültigen Bereichs.
- **SysEx (E4):**
  - Nachrichten nach Art;
  - dekodierte Singles, davon gültig;
  - Dumps, die byte-genau neu kodiert werden (Soll: alle re-kodierbaren);
  - Layout-Abweichungen (Soll: 0);
  - Header-Muster (Hersteller, Gerät, Funktion);
  - **SYX-Dateien, die nur Multis enthalten**, und ob ihre Größen zur dokumentierten
    Multi-Größe passen.
- **Disk-Images:** Standard-Layout, Abgleich mit mtools/`fsck.fat`, verlustfreie
  Neuaufbauten, keine Quellenänderung.
- **CR/LF-Probe:** Wie viele der KA1-Dateien mit überzähligen Bytes sich durch
  `0D 0A` → `0A` erklären lassen. Das ist nur ein Bericht; repariert wird nichts.
- **Bibliothek:** 5030 native Presets, davon 5007 verwendbar, wie bisher? Dazu wie viele
  SysEx-Presets dazukommen und ob Export und erneuter Import aller verwendbaren Presets
  identisch bleiben.

Rote Tests: Ursache finden.
- **Code-Fehler:** im Code beheben und mit einem **synthetischen** Unit-Test absichern. Kein
  Corpus-Material ins Repo.
- **Falsche Format-Regel:** `docs/FORMAT_NOTES.md` korrigieren und die betroffene Funktion
  ehrlich zurückstufen.
- **Falsche Testannahme:** nur mit Begründung im PR ändern, nie stillschweigend.

### 5. Doku nachziehen (nur aggregierte Zahlen)

- `docs/FORMAT_NOTES.md`:
  - Messwerte und Datum eintragen.
  - Evidenz-Labels anheben, wo ein Test es jetzt belegt, z. B. `Hypothesis`/`Observed` →
    `VerifiedAgainstCorpus` für die SysEx-Aufteilung, die Kit-Zeiger-Regel und die
    KC1-Prüfsumme.
  - Widersprüche, die der Corpus auflöst, als aufgelöst markieren.
- `docs/TEST_MATRIX.md`:
  - Spalte „Golden/reference test“ von „prepared“ auf das Ergebnis setzen.
  - Zähler aktualisieren.
- `docs/KNOWN_LIMITATIONS.md`, Abschnitt „Verification honesty“:
  - festhalten, was jetzt gegen den Corpus geprüft ist und auf welchem Betriebssystem;
  - festhalten, was nicht geprüft ist.
- `CHANGELOG.md`: Abschnitt „Tested — corpus run <datum>“.
- **Verification-Levels nur vorschlagen:**
  - z. B. KA1-Schreiben (Umbenennen), KAA-Schreiben, SysEx: `Experimental` → `GoldenTested`.
  - Im PR als Tabelle „Vorschlag / Beleg / Risiko“ darstellen.
  - Nicht umsetzen, bevor der Besitzer zustimmt: `GoldenTested` schaltet Schreibwege per
    Default frei (Q4).
  - Hardware bleibt offen (`docs/HARDWARE_ACCEPTANCE.md`).

### 6. Abgeben

- Commits pro Thema: Messwerte/Doku, ggf. je ein Commit pro Code-Fix.
- Branch pushen und einen Draft-PR gegen `main` öffnen; die PR-Vorlage des Repos verwenden.
  Inhalt:
  - die Ergebnistabelle aller 33 Tests (bestanden, fehlgeschlagen, übersprungen mit Grund);
  - die Messwerte;
  - die Vorschläge für Verification-Levels;
  - offene Punkte;
  - Betriebssystem und Toolchain des Laufs.
- Unabhängiges Review durch einen Review-Agenten; Befunde einarbeiten. Codex nur nach
  Regel 7.
- Kurzer Statuskommentar in Issue 3 mit Link zum PR, nur Zahlen.
- Den Besitzer fragen, ob gemergt werden soll und ob die vorgeschlagenen Levels übernommen
  werden.

## Fertig, wenn

- alle 33 Golden-Tests gegen den Corpus gelaufen sind (die 5 Image-Tests mit
  `K5000_REQUIRE_FAT_TOOLS=1`) und jeder Ausgang begründet ist;
- die Python-Sonden gelaufen sind und ihre Zahlen mit den C++-Tests übereinstimmen oder die
  Abweichung erklärt ist;
- die Doku die Ergebnisse ohne private Details enthält;
- ein Draft-PR mit unabhängigem Review existiert;
- nachweislich keine Corpus-Datei verändert wurde.
