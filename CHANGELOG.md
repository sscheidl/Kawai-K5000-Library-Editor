# Changelog

All notable changes to this project are documented here.
Format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/); the
project uses [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added — MIDI from the command line, and first results on a K5000S

- `k5000cli midi-identify`, `midi-get` (one Single or a bank to a new `.SYX`),
  `midi-send --experimental` (Single dumps of a `.SYX`, byte for byte) and
  `midi-raw` (send bytes, list what comes back), for scripted hardware tests.
- First measurements on a K5000S with ME-1 (2026-12-30): identity, receiving a
  Single and a bank, and sending a Single and a bank all work, with byte-
  identical read-back. See `docs/HARDWARE_ACCEPTANCE.md`.

- `k5000_gui_hardware_tests` drives the real SysEx page against a K5000 named
  by `K5000_HW_MIDI_IN` / `K5000_HW_MIDI_OUT` and skips itself otherwise. First
  run on a K5000S: all steps pass, including Bank A sent as this application
  encodes it and read back byte-identical.

- **Sending Multis** from the Multis page: the selected Multi to its own
  number, or all 64 of one file as one dump. Same switch and question as for
  Singles; only Multis whose checksum holds. `k5000cli midi-get … M` receives
  Multis and `midi-send` takes Multi dumps. Checked on a K5000S.
- **Receive Multis** on the SysEx page: the bank of 64 Multis is requested,
  saved as it arrived to a new `.SYX` file and listed on the Multis page.
  Checked on a K5000S.
- *Receive Bank* asks the instrument for slots 127 and 128 when the bank dump
  holds one patch it does not place, and saves the answer behind the dump in
  the same file, so the patch reaches its slot.

### Fixed

- **Bank dumps from the instrument lost slots 127 and 128.** A K5000 does not
  mark them in the dumps it sends but appends their patches; the decoder called
  that "bytes left over" and the dump malformed. Two such patches are now read
  as slots 127 and 128. Found and confirmed on a K5000S; see
  `docs/FORMAT_NOTES.md`.
- **Receiving a bank ended with "no reply" on the real instrument.** The dump
  starts 5-8 s after the request and arrives in pieces 5 s apart; the idle
  limit was 3 s. It is now 15 s (overall 150 s).
- Active Sensing from the instrument no longer counts as activity, so the idle
  limit works while a K5000 is connected.
- **The limits for one Single were too tight** (1 s idle, 2 s overall): a Single
  of 2854 bytes took 0.92 s, and a larger one would have ended as "no reply".
  Now 4 s and 8 s.
- The SysEx page no longer calls the identity reply unconfirmed.
- From the independent review of 2026-12-30 (`docs/REVIEW_2026-12-30_MIDI.md`):
  - **Cancel before the first byte now prevents the send** (and the request);
    before, a cancelled bank dump could still go out.
  - **A send is refused if SysEx writing was switched off or the unit channel
    changed while the confirmation was open.**
  - The MIDI ports connect again after a failed open or close, without
    restarting the application.
  - A late callback of an earlier connection no longer reaches the new one.
  - The MIDI input keeps at most 1 MiB unread; more is dropped and reported as
    data loss instead of growing while the application idles.
  - A dump requested for one project is saved but not placed when another
    project was created or opened in the meantime.
  - Closing the window during an exchange no longer freezes it: the window
    cancels what can be cancelled and closes when the exchange has ended.
  - A MIDI output that went away is reported as that and ends sending only; a
    receive on an input that is still there goes on.
  - CMake 3.25 is the minimum (the MIDI engine needs it). The engine's install
    rules no longer join this project's install on CMake 3.25 to 3.27, and its
    build options are no longer forced into the cache.
  - A received dump from which nothing can be read is offered for saving
    under a name ending in `_unreadable.syx`, for diagnosis, and is not
    imported.
  - A write reply that was asked for and did not come is a warning that says
    why, no longer a success.
  - *Identify Instrument* tells a port error and a cancel from an instrument
    that did not answer.
  - A received dump is no longer lost over an unusable file name: the
    question comes again for the same bytes, and a name with another ending
    gets `.syx` so the file can be imported.
  - Files dragged out of the application stay until it ends, and two presets
    whose names differ in case only both get a file.
### Added — the K5000 on a real MIDI port (decision Q9)

- **SysEx page (Windows):** choose the MIDI input and output, connect, and
  *Identify Instrument*.
- **Receive** one Single, a whole bank, or a dump started at the instrument's
  panel. The dump is saved exactly as it arrived to a new `.SYX` file and that
  file is imported; optionally the presets go to the same slots of the
  workspace, never over an occupied one.
- **Send** a workspace slot or bank to the instrument's working memory. It needs
  *Enable Bank and SysEx Writing* for the session and a confirmation each time.
- The port is the owner's TAUREON MIDI Engine with its WinMM transport, fetched
  at configure time and pinned to one commit. `-DK5000_ENABLE_MIDI=OFF`, and
  every build that is not for Windows, has no MIDI port.
- `k5000cli midi-ports` lists the system's MIDI ports; it opens nothing.

Nothing of this has been tried on a K5000. The tests use a simulated instrument.

### Added — the remaining GUI items of the UI specification

- **Files dropped on a bank slot are placed there.** They are imported and then
  put into consecutive slots from the drop slot, as one undoable step. If a slot
  is occupied or the presets do not fit, nothing is placed; they are then in the
  Library only. A file the Library already holds is placed from there.
- **A KAA dropped on a bank slot asks first:** open as bank (every preset in the
  slot number it has in the file), insert from the drop slot, Library only, or
  cancel.
- **Presets can be dragged out to the file manager** from the Library and from a
  bank, as byte-exact KA1 copies. Dragged onto the Disk Images page they are added
  to the image.
- **Back / Forward** between the pages: Mouse 4 / Mouse 5, `Alt+Left` /
  `Alt+Right`, View menu.
- **Settings page:** the per-session writing switches and the ME-1 switch (the
  same actions as the menu entries), card density, bank layout and the SysEx unit
  channel.
- Files dropped on the Multis page are opened; one `.img` dropped on the Disk
  Images page is opened.

The SysEx (device) page stays disabled: there is no MIDI port.

### Changed — texts follow the verification levels

- The CLI, the GUI and the documentation called the KA1 rename `Experimental`,
  while its level has been `GoldenTested` since 2026-12-18. They now say so, and
  that it still needs its switch (*Edit → Enable Experimental Preset Renaming*,
  `--experimental`). The switch names and the behaviour are unchanged.
- `docs/FORMAT_NOTES.md` listed KC1/KCA and FAT12 reading as `Experimental`; both
  are `GoldenTested`.
- *Help → Format Support* also lists SysEx and KC1/KCA, and no longer says that
  they are not part of this version.

### Fixed — a SysEx bank dump with one patch more than it announces

- One corpus dump holds 85 patches for 84 announced slots and was reported as
  `Malformed`. A KAA copy of the bank shows why: the tone map lacks the bit of slot
  128. The 84 announced patches were and are read right. The last one is now
  reported by name (`SysexUnannouncedPatch`) and left out, because the dump does not
  say which slot it has. Such a dump reads as `StructurallyAmbiguous`.
- The import message says which bank dump of a file holds more than it announces,
  also where the dump stays `Malformed`.
- `docs/FORMAT_NOTES.md` said that slot 84 of this dump might hold the wrong patch.
  It does not.

### Fixed — KAA banks whose wave kits lie away from their patch header

- In 4 slots of one corpus bank the ADD wave kits do not follow the patch header,
  and the reader cut the wrong bytes. It now takes the kits from the slot's
  pointers when the normal reading fails a kit checksum and the pointers lead to a
  complete, intact set. All 4 presets read as `Valid` and exist byte for byte in
  the corpus SysEx dumps. The bank import reports how many presets were read so.
- Patch length still comes from the patch structure alone.
- **Existing projects:** a preset that is now read differently opens as a "Source
  changed" placeholder, because projects identify presets by their bytes. This also
  holds for the SysEx fix below. Import the file again to use the corrected preset.

### Fixed — SysEx bank dumps with leftover wave-kit blocks

- 13 of the 34 corpus bank dumps hold 806-byte blocks after some patches that
  nothing announces. The decoder stopped there and read 12 Singles wrongly. It now
  skips and reports the blocks: all 1672 announced Singles are read, up from 1365.
  A slot that can be read in more than one way is left out, not guessed at.
- `docs/FORMAT_NOTES.md` had the order wrong: the leftovers follow a patch, they do
  not lie between its header and its kits.

### Tested — corpus run 2026-12-18

All 33 golden tests ran against the private corpus, 17 of them for the first
time, on Windows (MSVC) and Linux (GCC, mtools and `fsck.fat` required): 31 pass,
2 fail. On the owner's decision, three `VerificationLevel`s were raised to
`GoldenTested` on this evidence: FAT12 reading, KC1/KCA reading and KA1 rename
(writing). KA1 rename still needs its explicit switch in the GUI and
`--experimental` in the CLI; nothing is hardware-tested. Some evidence labels in
`docs/FORMAT_NOTES.md` were changed as well.

- **Confirmed:** KA1 rename on 6301 presets; the bank builder on all 62 clean
  banks; KCA size and checksum (832 of 832); Multi bank dumps (8 of 8); FAT12
  reading of 1061 files against mtools; lossless rebuild of 6 images; 19 of 21
  overlong KA1 files are text-mode copies.
- **Contradicted (tests left red):** 14 of 34 Single bank dumps do not follow
  the documented layout (13 hold surplus wave kits, 1 a surplus patch), and in 4
  slots of one bank the wave kits do not follow the patch header. Such presets
  are read with the wrong kits and show a checksum mismatch.
- **Changed in the tests:** a rebuilt image must get the same `fsck.fat` verdict
  as its original, not a clean one, and must be clean once the boot-sector label
  is set right: the 6 editable corpus images carry a defect there that the
  rebuild keeps by design. One comparison of
  whole images now uses hashes, because printing them with `-s` hits an
  out-of-bounds read in Catch2 3.7.1.

### Added — stages E2c-E5: banks E/F, KAA and SysEx writing, Multis, the dump protocol

All new writers are `Experimental` and sit behind per-session switches
(decision Q4). Format facts come from Edisyn, KnobKraft, k5ktools/KSynthLib and
Jens Groh's tools (facts only, no code copied) and three third-party K5000R
captures; they are recorded with sources and contradictions in
`docs/FORMAT_NOTES.md`. When they were added, none had met the
private corpus; see the corpus run above.

- **Banks E and F (ME-1)** in the workspace and in projects, shown when the
  user marks an ME-1 as installed (it cannot be detected without MIDI). The
  dual layout shows A|D or E|F.
- **KAA bank builder** (`kaa::buildBank`): slot order, ADD-kit pointers by
  source, zero fill, verified by the reader; refuses empty or overfull banks and
  damaged patches. *Bank → Save Bank as KAA*; `k5000cli kaa-build`.
- **KC1/KCA reader** (`kc1`): names, mute bits, the Single each section refers
  to, checksums reported. Multis page (read-only) resolving every section
  against the workspace; status-bar notice when a change touches a referenced
  slot. `k5000cli kca` lists a KCA; `kca-extract --experimental` slices it into KC1 files.
- **K5000 SysEx codecs** (`sysex`): framing on a byte stream, one-Single and
  bank dumps with the tone map, Multi dumps, requests, write replies, identity.
  The importer reads Singles from `.SYX` files; *Save Bank as SysEx*, *Export
  Slot as SysEx*, unit channel setting; `k5000cli syx`, `syx-extract`, `to-syx`.
- **Dump protocol** (`device`): transport contract, deterministic fake
  transport and clock, bounded and cancellable waits, stale-reply drain,
  foreign replies ignored; requests and sends to RAM with optional write
  reply. No real MIDI port, no flash write, no retries.
- **Disk images:** Deep Extract (extract, then import from the folder) and New
  Image from Workspace Banks.
- **Tests:** 54 new unit test cases, 5 new GUI cases, 7 new corpus-gated golden
  tests (bank rebuild and kit-pointer placement, KCA checksums, SysEx layout and
  byte-exact re-encoding, header survey, a text-mode probe for the malformed KA1
  files).

### Fixed (independent review of the collected pull request)

- The library corpus tests treated `.SYX` as unsupported and would have failed
  on the real corpus once SysEx was importable; SYX files are now a category of
  their own, and the pinned KA1/KAA figures count native presets only.
- `to-syx` converted a bank with an unreadable slot, or a `.SYX` holding several
  banks or one slot twice, by leaving parts out; it now refuses the whole input.
- A SysEx bank dump had no size limit; it is now held to the bank's 131 072
  bytes, like the KAA builder (also for Save Bank as SysEx).
- The CLI tests for `kaa-build` and `to-syx` were never registered; they are,
  together with a new one for `kca-extract`, which now needs `--experimental`.
- The corpus tests for the new formats now fail when they find nothing to
  check.
- An Undo that refills bank E or F turns the ME-1 banks back on; the inspector
  and tool tips name SysEx dumps as such; the protocol refuses a unit channel
  above 16; progress is reported as bytes arrive; the stale-reply wording says
  what cannot be told apart; an unused diagnostic code was removed.

### Changed

- KAA writing is `Experimental` (was `Unsupported`). The KAA test fixture sets
  ADD-kit pointers by source index, as observed on a real bank.

### Added — stage E2b, renaming a preset (experimental)

- **A name-only KA1 writer** (`k5000/ka1/Writer.h`). It replaces the 8 bytes
  at `0x28` and stores the recomputed patch checksum; every other byte,
  including all unidentified ones, is copied, and the result is checked to
  differ only there and to read back as `Valid` with the same structure. Names
  are 1-8 printable ASCII characters, padded with spaces. Only a patch that
  reads as `Valid` is renamed: a wrong checksum, a damaged ADD wave kit,
  trailing bytes or an ambiguous length are refused, never re-checksummed.
- **KA1 writing is now `Experimental`** (was `Unsupported`), and off by
  default as Q4 requires.
- **GUI**: *Edit → Rename as New KA1...* (`F2`, also in the Library's context
  menu) writes a renamed copy to a new file and adds it to the Library. The
  preset, its source file and the workspace are not changed. It is available
  only after *Edit → Enable Experimental Preset Renaming*, for that session.
- **CLI**: `k5000cli ka1-rename --experimental <in.KA1> <new.KA1> <name>`.
- **Tests**: unit tests check every printable character in every name
  position against an independent fixture checksum, 200 random patches in
  which every byte except the checksums, the source count, the wave kit
  numbers and the name is random, and every refusal; five corpus-gated golden
  tests (`tests/golden/test_rename_corpus.cpp`) rename every `Valid` corpus
  preset (loose KA1 and every bank slot), compare byte for byte, rename back,
  write each through the exporter and re-import it, and report the name
  character set and the presets the corpus itself holds under several names.
  They skip without a corpus and have been run here only on a synthetic one.
- After an independent review: a renamed copy must be saved as `.KA1` (the
  save dialog adds it), so it can always be imported again; a name in UTF-8 is
  reported as a character problem instead of a miscounted length; a name that
  holds a K5000 display glyph is not pre-filled, so accepting the prompt cannot
  store a literal `?`; an all-blank raw name is refused by the writer too;
  `ka1-rename` takes a file only. Codex found no issues.
- The *Format Support* dialog now also lists disk images, and no longer
  claims that no preset can be renamed.

### Tested — disk images against the reference corpus (prepared; run above)

- Five golden tests (`tests/golden/test_image_corpus.cpp`) for the corpus
  images: standard layout and exact reads, banks and singles inside images,
  a byte-for-byte cross-check with mtools, lossless rebuilds of every
  editable image (checked by `fsck.fat`), and Save As / Extract All leaving
  every source image untouched. They skip without a corpus; they have been
  run here only on a small synthetic corpus made with mtools.
- After an independent review: no writer is ever pointed at a corpus path
  (the refusal check runs on a copy) and the whole corpus directory is
  fingerprinted by SHA-256 before and after; file names never reach the
  shell unquoted; a reader or builder that refuses everything now fails;
  binary mismatches compare digests instead of crashing the test binary;
  `K5000_REQUIRE_FAT_TOOLS=1` turns missing mtools/fsck.fat into a failure.

### Tested — the offline library against the reference corpus

- **Eight golden tests run the library on the real corpus** (`tests/golden/test_library_corpus.cpp`).
  Until now import, export and projects had met only synthetic fixtures built
  from the parser's own constants. On the 2026-08-23 corpus: one report per
  file, 5030 presets (958 loose singles, 4072 bank slots), every payload found
  verbatim in its source, loose-single hashes matching the Python-generated
  manifest, 5007 usable, none container-suspect. All 5007 export
  byte-identical and re-import with the same hashes and states; a second
  export refuses every existing target; a second import adds nothing; a
  project over the whole Library with both banks filled reopens with every
  entry present; no source file changes. Four source mutations (a dropped
  file, a hash over the wrong bytes, a widened `usable()`, a shifted slot)
  each turn the suite red.

### Added — stage E3b, creating and editing disk images

- **New Disk Image**, and editing of opened images: Add Files (by menu or by
  dropping files from the file manager), Replace, Rename, Remove; **Save
  Image As** writes a new file. The opened image is never written to, and no
  existing file is ever replaced.
- **Experimental and off by default** (decision Q4): saving requires *Disk →
  Enable Experimental Image Writing*, once per session; the level is named in
  every save message. `k5000cli img-create --experimental`.
- Images are built from a model, re-read by the reader and compared file by
  file before anything is written. Edited images keep their boot sector,
  label, names, attributes and timestamps. Only clean, flat images can be
  edited; anything else stays read-only with the reason shown.
- 8.3 names are checked, never shortened silently; the user is asked.
- Tests check built images with `fsck.fat` (dosfstools) and read them back
  through mtools, including an image mtools made and this project edited.

### Fixed (Codex review and independent review of the E3b pull request)

- Save Image As failed on an unedited image whose files were not contiguous:
  editing now starts from the rebuilt form, which is what a save writes.
- Editing dropped directory metadata of untouched files - creation time,
  access date, name-case flags (so mtools/Windows showed `LOW.KA1` instead
  of `low.ka1`), attribute bits 0x40/0x80 - and moved the volume label to
  the first slot. All of it is now kept.
- Images with lost clusters (data belonging to no file) or bad-cluster marks
  were editable and lost both silently; they are now read-only. Remains of
  deleted entries are dropped with a notice shown before the first edit.
- Adding several files reported only the last outcome; refusals are now
  listed together. `FOO.` was accepted as `FOO`; `CLOCK$` was not reserved.
  Tests added where mutations went unnoticed (attributes, removing several
  files, closing with unsaved edits, the CLI's --experimental).

### Added — stage E3a, reading disk images

- **Disk Images page**: open a 1.44 MB FAT12 `.IMG` read-only and see its
  files, sizes, cluster chains, fragmentation, used and free space, and every
  inconsistency found.
- **Extract Selected / Extract All**: byte-exact copies into new files, read
  back before they get their name; existing files are never replaced; a file
  whose cluster chain is inconsistent is reported and not copied.
- `fat12` reader: refuses non-standard layouts rather than guessing; reports
  differing FAT copies, loops, cross-links, free or bad clusters in a chain,
  chains too short or too long, invalid 8.3 names, lost clusters.
- `k5000cli img` and `k5000cli img-extract`.
- Cross-check against mtools (an independent FAT implementation) in the unit
  tests; Linux CI installs it.

### Fixed (independent review of the E3a pull request)

- **A crafted 1.44 MB image could exhaust memory and crash the application**
  (P0). A directory covering every cluster, filled with entries that all start
  at cluster 2, made the reader follow 45,552 full chains and log one
  diagnostic per shared cluster. Clusters are now claimed as chains are
  walked, a chain stops at a cluster another file owns, cross-links are
  reported once per pair and capped per file: the work is bounded by the
  image size. Opening also refuses, rather than crashes, if anything throws.
- **Files read from a directory later found cross-linked stayed extractable**
  (P2). They are now marked ambiguous.
- **An end-of-directory marker stopped only the current cluster** of a
  multi-cluster directory (P2); stale entries after it were listed.
- Untested depth limit and a dead loop guard; wrong menu name in a hint;
  empty folders could be left after a refused write (P3).

### Added — stage E2a, projects

- **Save and open the session** as a project file (`.k5kproj`): the Library
  list, Bank A and Bank D, and the view settings. New, Open, Open Recent, Save,
  Save As; `*` in the title for unsaved work; Save / Discard / Cancel before
  New, Open or closing loses anything.
- **References only.** A project stores each preset's source path (absolute and
  relative), slot, SHA-256, name and size - never the preset bytes.
- **Missing or changed sources open as placeholders** that keep their slots,
  say what is wrong, and cannot be placed again or exported. A changed file's
  new content is never swapped in silently. A project moved together with its
  presets finds them through the relative path.
- **Remove from Library** (Delete with the Library focused), undoable, files
  untouched, refused while a preset is placed in a bank.
- `k5000::sha256`, and a saved-point marker in `CommandStack`.
- nlohmann/json 3.11.3 as a pinned, hash-checked dependency for the project
  format.

### Fixed (independent review of the E2a pull request)

- **A save could silently drop a bank slot** (P1). After Remove from Library,
  Undo, Copy and Redo, Paste put a preset into a bank that the Library no
  longer held, and the save wrote the project without that slot. Copied
  presets now leave the clipboard with their Library entry, placing a preset
  that is not in the Library is refused, and a save refuses outright while any
  slot holds such a preset.
- **On Windows a project could replace a preset file** (P1). A name such as
  `Pad.KA1 ` or `Pad.KA1.` passed the extension check and Windows strips the
  trailing space or dot. A project must now end in exactly `.k5kproj`, and a
  target that is the same file as a preset source is refused.
- **Placeholders lost their relative reference on save** (P2), and absolute
  paths from another operating system were rewritten against the working
  directory (P2). Both are now written back as read.
- Closing the window cancelled a running import before asking about unsaved
  changes; opening a project during an import gave an empty reason; the save
  dialog confirmed an overwrite before the extension was added; the advice to
  re-import a changed bank file was wrong (P3).

### Changed

- `Ctrl+O` opens a project, as specification §13 says. Import moved to `Ctrl+I`
  and `Ctrl+Shift+I`.

### Added — stage E1, the first usable offline patch library

- **Desktop application** (`K5000Librarian`, Qt 6 Widgets). Library, Bank A and
  Bank D, Inspector; graphite and gold as in the approved prototype. A and D sit
  side by side from 1920 px and collapse to one bank with a switch below that.
- **Import** of KA1 files, KAA banks and folders, read-only, off the GUI thread,
  with progress, cancel and a per-file report. One unreadable file no longer
  decides the fate of a folder of thousands.
- **Library list** with search and sorting. A standalone KA1 shows no slot,
  because it has none.
- **Bank A / Bank D workspace** with place, move, copy, swap, clear, close gaps
  and sort-by-name, by menu, keyboard and drag-and-drop, all undoable. An
  occupied slot is never overwritten.
- **Export as KA1**: a byte-identical copy to a new file, read back and parsed
  again before it is given its name.
- `k5000::CommandStack`, the generic undo history, in `src/core`.
- GUI tests on Qt's offscreen platform; CI jobs for MSVC Debug and Release with
  Qt, and for GCC on Linux. The Release job attaches a portable test folder.
- `docs/STATUS_2026-12-17_E0.md`: revision audit, the four reference sources at
  fixed commits with their licences, and where they contradict each other.

### Changed

- **`k5000cli extract` uses the same exporter as the GUI.** It no longer writes
  a slot whose structure is an unsupported variant; it reports it instead.

### Fixed

- **Export could replace a file created by another process** (audit F6, P3).
  The temporary file is now created exclusively and promoted with a rename that
  refuses an existing target.
- **Presets from a shifted bank were about to be treated as usable.** When a
  bank's derived base address is wrong, each slot alone looks like a preset with
  a wrong checksum. Those presets are now listed for inspection only.

- **Four defects found by the Codex review of the E1 pull request** (all P2),
  each with a regression test:
  - An import could not be cancelled while folders were still being scanned,
    and closing the window waited for the whole walk. The scan now asks too.
  - A truncated drag payload was applied up to the point of damage. Decoding is
    now all or nothing.
  - A cut remembered slot numbers, not presets: after a sort, paste moved the
    wrong preset. A cut is now withdrawn as soon as one of its slots changes.
  - Drag data from a second running instance was read as ids and slots of this
    one. Payloads carry an instance token and are refused elsewhere.

### Decided

- **Q8** The owner's work order moves the K5000 SysEx protocol and ME-1 banks
  E/F into Version 1 and replaces Q1's sequence with stages E0 to E5. Q2, Q3 and
  Q4 are unchanged; no verification level was raised.

### Audited

- **The KA1/KAA subsystem freeze is lifted.** The commissioned Codex review never
  reported, so the audit was carried out in its place and recorded in
  `docs/AUDIT_2026-09-12.md`. Every quantitative claim was re-derived from the
  corpus with an implementation written independently of both the C++ parser and
  `tools/research/`, and all of them hold: 937/937 patch checksums, 4072/4072
  slot checksums, 2210 byte-identical extractions, 8 fragmented banks, 28 stale
  kit pointers. The format rules survived unchanged; the six defects found are in
  the harness that proves them and in the one path that writes files.

### Fixed

- **The golden tests silently ignored corpus files they could not open** (P1).
  Four commercial banks behind paths longer than `MAX_PATH` were dropped and the
  suite still reported 100% passed, while every golden test's claim rests on
  having read the whole corpus. Unreadable files are now collected and fail a
  test of their own.
- **`k5000cli extract` promoted unverified writes** (P1). The output stream was
  checked before the buffered flush in the destructor, so a failed write could be
  renamed into place, counted as written and reported as success. The stream is
  now closed and checked first, and the file is read back and compared against
  the payload before the rename.
- **`computeChecksum` fabricated a plausible answer** (P2). It returned `0` — a
  legal Kawai checksum — for input it could not sum. Both checksum helpers now
  return `std::optional<std::uint8_t>`.
- **Two golden tests asserted nothing that could fail** (P2). `identical > 0` and
  `fragmentedBanks >= 0` both stayed green under a mutation that welded padding
  onto payloads across the whole corpus. Both now pin the measured figures, and
  the mutation fails them.
- **A wrong bank base address had no bank-level signal** (P3). It surfaced as up
  to 128 unrelated-looking checksum mismatches. `BankBaseAddressSuspect` now
  reports the shared cause when every readable slot fails, with a two-slot
  minimum so a single damaged patch is still called a damaged patch.

### Added

- Repository scaffold: CMake project, presets, shared compile options, CI,
  issue and pull-request templates, contribution guide.
- Documentation set required by specification §37, plus `docs/TOOLCHAIN.md`
  and `docs/OPEN_QUESTIONS.md`.
- Approved GUI prototype v3 imported to `prototype/gui/`.
- First Phase A evidence pass on KA1 and KAA recorded in `docs/FORMAT_NOTES.md`.
- `tools/check-no-corpus-binaries.sh` and a CI job that reject tracked K5000
  binary files outside `testdata/fixtures/`, and oversized fixtures. Ignore
  rules do not cover already-tracked files, so this checks the index directly.
- CI guard that fails the build if the obsolete four-level confidence scale
  reappears in the repository.

### Decided

- **Q1** Multi (KC1/KCA) stays a Version 1 goal but is sequenced after the
  Single/IMG core; no guessing where the format is unclear.
- **Q2** Real commercial preset files are used as a private local golden corpus
  and are never committed. Public tests run on synthetic fixtures under
  `testdata/fixtures/`. Corpus path comes from `K5000_REFERENCE_CORPUS`.
- **Q3** Only verified capacity limits act as hard export gates; unconfirmed
  models produce warnings.
- **Q4** `VerificationLevel` is anchored in the core, tracked separately for
  Parsing, Writing and Conversion:
  `Unsupported → Experimental → Observed → GoldenTested → HardwareVerified`.
- **Q5** The specification wins over the prototype on bank layout: Bank A and
  Bank D are shown simultaneously from 1920 px, with a switchable single-bank
  fallback below that and at Detailed density. Multi stays a top-level
  navigation destination. `docs/UI_SPEC.md` is unblocked and written.
- **Q6** Catch2 v3, pinned to v3.7.1, via `FetchContent` with
  `FIND_PACKAGE_ARGS`; `K5000_FETCH_CATCH2=OFF` for offline builds.
- **Q7** *(provisional)* The repository stays private and ships no `LICENSE`.
  Default copyright applies; to be revisited before any public release.

### Changed

- Research evidence and implementation status are now tracked on two separate
  scales. Research evidence (`None / Observed / Documented / Corroborated`)
  records what is understood; `VerificationLevel` records what the code does.
  Since no parser exists, every format is `Unsupported` on all three axes.
- The obsolete four-level confidence scale is removed repository-wide and a CI
  guard fails the build if it reappears.

### Researched

Phase A, KA1 and KAA, from the digitalsynth.net analysis plus verification
against the private corpus (963 KA1, 76 KAA). Reproducible with
`tools/research/kaa_probe.py`.

- Patch layout: `size = 82 + 86*S + 806*A` (common, source descriptors, ADD
  wave kits). Holds for 938 of 963 KA1 files; the other 25 are recorded as
  malformed-input fixtures.
- Source count lives at common offset `0x33`; name at `0x28`, 8 bytes; `0x27`
  is constant `0x00`.
- The whole payload is 7-bit, matching the claim that KAA patches are in the
  SysEx data format.
- **A KA1 file is the patch payload verbatim** — 2195 byte-identical matches
  between KAA slots and same-name KA1 files. `KAA -> KA1` can therefore be a
  byte-exact extraction, satisfying section 5 without re-serialization.
- KAA container: 3584-byte pointer table (128 patches x 7 big-endian pointers),
  end-of-data pointer at `0x0E00`, 131072-byte data region from `0x0E04`;
  total 134660, matching all 76 banks. Base address = minimum non-zero pointer,
  validated by decoding names for all 4072 extracted patches.
- Capacity model: 128 slots **and** a 131072-byte budget, the latter binding in
  practice.
- Checksum for byte `0x00` is **unresolved**; eight candidate algorithms were
  tested and all failed. Recorded as a negative result. This blocks every write
  path except byte-exact copy.

### Implemented

- **Read-only KA1 parser** (`src/formats/ka1/`). Strict bounds checking, no
  silent repair, unknown bytes preserved, structured diagnostics carrying
  offset plus expected and actual conditions. Validation states: `Valid`,
  `ChecksumMismatch`, `UnsupportedVariant`, `StructurallyAmbiguous`,
  `Truncated`, `Malformed`.
- **KAA bank reader and byte-exact extraction** (`src/formats/kaa/`). Pointers
  locate patch starts; length comes exclusively from the patch structure.
- **Core diagnostics and verification model** (`src/core/`).
- **`k5000cli`** with `formats`, `info` and `extract`. Extraction writes via a
  temporary file and never overwrites.
- **38 tests**: synthetic-fixture unit tests that need no corpus, plus
  corpus-gated golden tests that skip with an explanation when none is set.
- **`testdata/REFERENCE_MANIFEST.csv`** — anonymous fixture ids, sizes,
  SHA-256 and expected parse status for all 1039 corpus files. No payloads, no
  original filenames. Cross-checked against the parser by a golden test.
- **`docs/CODEX_HANDOFF.md`** — reproducible commands and the specific claims
  to attack.

### Researched

Phase B, verified against the private corpus and reproducible from
`tools/research/`:

- **Checksum rule confirmed**:
  `(sum(common[1..81]) + sum(active source descriptors) + 0xA5) & 0x7F`,
  **excluding** the ADD wave kits, which carry their own. 937 of 937
  structurally complete files match; 0 mismatches. This supersedes the earlier
  negative result, which had not tested the correct scope.
- **ADD/PCM detection confirmed**: wave kit number at source-relative
  `+28/+29`, two 7-bit bytes high first, `512` means additive. Agrees with the
  independent length-derived count in 937 of 938 files; the one contradiction
  is reported as `StructurallyAmbiguous` rather than resolved by guessing.
- **KAA pointer mapping confirmed**:
  `file_offset = 0x0E04 + (pointer - smallest non-zero pointer)`, validated by
  checking the patch checksum at all 4072 computed offsets across 76 of 76
  banks. The base is bank-dependent, not constant.
- **Stale ADD-kit pointers found**: 28 slots carry a wave kit pointer for a
  source that does not exist, left by a larger patch that previously occupied
  the slot. Sizing from the pointer table is therefore wrong as well as unsafe
  — structural sizing reproduces 2210 standalone KA1 files byte for byte
  against 2195 for pointer-derived sizing.

### Notes

- Writing remains `Unsupported` for every format, asserted by a unit test.
  Rename is blocked because the reserved bytes are unknown, not because the
  checksum is.
- Nothing is `HardwareVerified`. No generated or extracted file has been loaded
  on a real K5000S.
