# Known limitations

Kept honest and current. An empty section is better than an optimistic one.

## What works

A native desktop application (Qt 6 Widgets) for an **offline patch library**:

- **Import** — KA1 files, KAA banks, `.SYX` files with K5000 Single dumps
  (one-Single and bank dumps) and folders (recursively), from the menu,
  by dropping them on the Library or on a bank slot, or as command-line
  arguments. Read-only.
  Every file gets its own line in the Import Report; one bad file never stops
  a batch.
- **Library** — name, source slot (bank presets only), source file, ADD/PCM
  composition, size and validation status. Search by name or source file; sort
  by any column. Sorting and searching change the list only.
- **Inspector** — raw name bytes, per-source wave kit numbers, stored and
  calculated checksum, every diagnostic, and the format's verification level.
- **Bank A / D workspace, and E / F with an ME-1** — place presets from the Library, move, copy,
  swap, clear, close gaps, sort slots by name; drag-and-drop and
  Cut/Copy/Paste; Undo/Redo for all of it. An occupied slot is never
  overwritten: such an operation is refused whole.
- **Export as KA1** — to a new file, byte-identical to what was imported,
  verified by reading it back before it gets its name. An existing file is
  never overwritten.

- **Multis (shown, not edited)** — KCA, KC1 and SysEx Multi dumps, each section
  shown with what it plays in the current workspace.
- **Writers, each behind a per-session switch** — rename a KA1 as a new file
  (`GoldenTested` since the corpus run of 2026-12-18; the rest `Experimental`); save a bank as KAA or as a SysEx bank dump; export a slot as
  a SysEx dump; build a disk image from the workspace banks; create and edit
  disk images.
- **K5000 over MIDI (Windows)** — the SysEx page: choose the MIDI ports, ask the
  instrument who it is, receive one Single or a whole bank (or wait for a dump
  started at the instrument's panel), and send a workspace slot or bank to the
  instrument's working memory; receive the 64 Multis and send one or all of
  them. Checked on one K5000S with ME-1, except the dump started at the panel
  (see "MIDI" below).

Underneath: the **KA1** parser, **KAA** bank reader, **KC1/KCA** reader and
**FAT12** reader (`GoldenTested`), and an Experimental reader for K5000 SysEx.

## What does not work yet

**No format is written by default.** "Export as KA1" copies the imported
payload byte for byte and cannot change one. Every writer is off until the user
enables it for the session. Renaming a KA1 (stage E2b) is `GoldenTested`, the
only format for which `isSupportedForWriting()` returns true; a unit test
asserts that. It keeps its switch because no renamed KA1 has been loaded on a
K5000. The others
are `Experimental`: disk images (stage E3b), and banks as KAA or SysEx and
presets as SysEx (stages E2c, E4).

- **Renaming changes the name and nothing else** (stage E2b). It writes a new
  KA1 in which only the 8 name bytes and the patch checksum differ; every
  unidentified byte is copied. It rests on two facts verified against the
  corpus - where the name is, and what the checksum covers - not on knowing
  what the other bytes mean. What is *not* known: whether some byte elsewhere
  is meant to change with the name (the corpus test reports how often the
  corpus itself holds a preset under two names with nothing else changed), and
  whether a K5000 accepts characters it would not offer for entry on its own
  panel. Names are limited to printable ASCII; the `0x7F` glyph is read but
  never written, so a name containing it is replaced as a whole.
- **Renaming makes a copy, never an edit in place.** A project refers to files,
  so a renamed preset needs a file of its own: it is written as a new KA1 and
  added to the Library. The workspace slot keeps the original until the copy is
  placed there.
- **A built bank is a new layout, not a copy.** The KAA builder packs the
  patches in slot order from a fixed base, sets ADD-kit pointers by source and
  zero-fills the rest - rules taken from observed banks and third-party
  captures. Real banks differ in base address and leftover data; whether the
  K5000 accepts every such layout is unknown until it is loaded on one.
- **Only Valid presets go into a bank or a SysEx dump.** A preset with a wrong
  checksum can still be exported byte for byte as a KA1, but never written
  into a bank or sent. An empty bank is refused (reported to corrupt the
  instrument's memory).
- **Real MIDI on Windows only** (see "MIDI" below). There is no flash write,
  backup, reset or retry: a dump sent to a K5000 goes to its working memory only.
- **SysEx facts are partly unconfirmed.** The Single dump layouts match three
  third-party captures and 20 of 34 corpus bank dumps; 13 more hold leftover blocks, which are skipped, and one lacks a tone-map bit; the Multi bank dump
  is confirmed by 8 corpus files. The identity reply and the write-complete reply were seen on a
  K5000S (2026-12-30), and so was the one-Multi dump, in both directions (2026-12-30 and 2026-12-31); the write-error replies are from code only. A `.SYX` file with Multi dumps is
  opened on the Multis page, not imported as Singles.
- **Multis are not edited.** No Multi file is written or changed; a KC1 is only
  a byte-exact slice of a KCA. A Multi can be sent to the instrument as it is
  (see the SysEx section). A Multi refers to slots, so moving a preset
  changes what it plays - shown on the Multis page and in the status bar, not
  prevented. Multis are not saved in a project.
- **KRA files** are recognised by extension only.
- **What needs `--experimental` on the command line:** every command that
  writes something new in a format below `GoldenTested` (`img-create`,
  `kaa-build`, `to-syx`, `kca-extract`), and `ka1-rename`, which is
  `GoldenTested` and keeps the switch. `syx-extract` does not:
  it writes each Single as a byte-exact KA1 through the same exporter as
  `extract`, which re-parses every file with the `GoldenTested` KA1 parser
  before it gets its name; the SysEx layout only decides where the bytes start.
- **A bank dump is limited to 131 072 bytes of patches**, like a KAA. That
  the instrument enforces the same limit for SysEx is a Hypothesis.

**Projects store references, not presets.** A `.k5kproj` file holds, per
Library entry, the source path (absolute and relative to the project), the slot,
the SHA-256 of the preset's bytes, its name and size - and the bank
arrangement. Consequences, all deliberate (decided for stage E2a):

- If a source file is moved, renamed or deleted, its presets open as
  **placeholders** ("Source missing"). They keep their place in the Library and
  in the banks and can be moved or cleared, but not placed again or exported.
- If a source file now holds different bytes in that place, the preset opens as
  a placeholder too ("Source changed"). The new content is never swapped in
  silently. The same happens when a newer version reads an unchanged file
  differently, as after the fixes of 2026-12-19 (some presets from SysEx bank
  dumps) and 2026-12-29 (KAA wave kits away from their header). Remove that file's
  entries from the Library, import it again, and place the affected presets anew.
- A project moved **together with** its preset folder still finds them through
  the relative path.
- A project file must be named `*.k5kproj`; any other name is refused, and so
  is a preset's own source file.
- Absolute paths written on another system (a `C:/...` path read on Linux, or
  the reverse) are kept as written but not used; such presets are found only
  through the relative path.
- There is no "relink" yet. To repair a placeholder, put the file back and
  reopen the project, or import the file again and arrange the new entry.
  Re-importing is refused while any preset of that file is still present in the
  Library (one file, one import); remove those entries first.
- A project contains no preset bytes, so sharing it shares no commercial
  content - and it is useless without the same preset files.

**Projects cover the Library and Banks A/D only.** View settings (card density,
bank layout) are kept too. There is no Multi or disk-image state to keep yet.

**Removing from the Library** takes entries out of the list only, never a file,
and can be undone. It is refused whole while any selected preset still sits in
a bank slot. A source file is recognised by its path, not its content: the same
preset imported from two files appears twice (no deduplication,
specification §21).

**Shortcuts changed:** `Ctrl+O` now opens a project (specification §13). Import
moved to `Ctrl+I` (files) and `Ctrl+Shift+I` (folder). `Alt+Left` / `Alt+Right`
and Mouse 4 / Mouse 5 go back and forward between the pages.

**Some presets are listed but cannot be placed or exported.** Anything whose
exact byte extent is not established - trailing bytes after the patch, an
ambiguous ADD count, an unsupported wave kit number, or any slot of a bank whose
base address is suspect - is shown for inspection only. A wrong stored checksum
alone does *not* block a preset: it is preserved as found.

**One kind of irregular SysEx bank dump is not fully read.** 13 of the 34 corpus
bank dumps hold leftover wave-kit blocks after a patch. They are skipped and
reported, and every announced Single is read. If the leftovers allow more than one
reading of a slot, that slot is left out and reported, not guessed at. This can
happen to a preset whose own wave kits are damaged. A dump that no such reading
explains is read up to the first patch that cannot be located; a Single with a
checksum mismatch from it (the dump is reported `Malformed`) is unreliable.
One more corpus dump holds one patch more than it announces, because its tone map
lacks the bit of slot 128. Its announced patches are read; the last one is named in the report but not
imported.
In another dump of this kind the extra patch could lie in between, and the patches
behind it would be one slot off. The dump cannot show which it is, so it is reported
as `StructurallyAmbiguous`, or as `Malformed` if its announced slots have a gap.

**MIDI: checked on one K5000S only.** The port is the TAUREON MIDI Engine
with its WinMM transport, pinned to one commit (decision Q9), on Windows only; a
Linux build has no MIDI port. Identity, requests, dumps and sends of Singles,
banks and Multis were measured on that instrument on 2026-12-30 and 2026-12-31
([`HARDWARE_ACCEPTANCE.md`](HARDWARE_ACCEPTANCE.md)). Write-error replies, lost
data, a dump started at the panel and most failure cases were tested against a
simulated instrument only, which answers the way the sources say a K5000 does.

- **Receiving** writes the dump, exactly as it arrived, to a new `.SYX` file
  you name, and imports that file. Cancel the file dialog and the dump is gone.
  No reply within the timeout means an empty slot, the wrong unit channel, or
  no instrument; the protocol cannot tell these apart.
- **Sending** needs *Enable Bank and SysEx Writing* for the session and is
  confirmed each time. It goes to the instrument's working memory and replaces
  what is there; a bank dump replaces the whole bank. There is no undo, no
  backup and no write to flash from here. "Sent" means the port took the data:
  the K5000 confirms nothing unless *Wait for the write reply* is on. A K5000S
  answered one Single and one bank dump with write complete (2026-12-30).
  With the wait on, a reply that does not come (in time, or because the wait
  was cancelled) is a warning, not a success: the data went out, and only
  reading it back tells whether the instrument took it.
- **A running send cannot be cancelled.** Cancel stops waiting for replies; a
  bank dump the port has taken (up to about a minute at MIDI speed) goes out.
  Closing the window meanwhile waits for it: the window stays usable and
  closes when the dump is out.
- **No pacing.** The dump is handed to the driver in one piece. If a K5000 or
  an interface drops bytes at full speed, this version has no delay setting.
  One K5000S on one interface took a whole bank this way without loss.
- **A bank dump does not say whether a single last patch is slot 127 or 128.**
  The K5000 marks neither in the dumps it sends. Two such patches are read as
  127 and 128. With one alone, *Receive Bank* asks the instrument for both
  slots and saves the one that answers behind the bank dump in the same file,
  so it is placed. A `.SYX` file that holds only such a bank dump (from another
  program, or from `k5000cli midi-get`) still leaves that patch out.
- **How many ADD sources a bank can hold is not checked** before a bank is
  sent (one source says 137); the instrument may answer "memory full".
- **The instrument ignores requests while it is busy.** A request sent during
  a running dump, or shortly after a bank was sent to it, gets no reply; wait
  and ask again. Receiving a bank takes about 35 s, and progress arrives in
  steps several seconds apart.
- **Tested on one instrument and one interface.** The measurements of
  2026-12-30 and 2026-12-31 used `k5000cli` and a script that drives the SysEx
  and Multis pages (`k5000_gui_hardware_tests`) on a K5000S with ME-1. Whole
  banks were sent to Bank A and, with one patch, to Bank F; Bank D was read
  whole and written in one slot, Bank E only asked while empty. No K5000W or R,
  no other MIDI interface, and nobody listened to the result.
- **An unreadable dump is kept for diagnosis only.** When nothing in a received
  dump reads as a preset or a Multi, it can be saved as it arrived under a
  name ending in `_unreadable.syx`; it is not imported. A dump that is read in
  part goes to the import as before, with its report.
- **The MIDI input is listened to while connected**, not only during an
  exchange; what arrives in between is dropped before the next exchange and
  never held beyond 1 MiB (owner's decision, 2026-12-31).
- **Multis are received and sent as they are, never edited.** *Receive Multis*
  saves the bank of 64 as it arrived and lists it on the Multis page; one Multi
  alone is not requested from the page. The Multis page sends the selected
  Multi to its own number, or all 64 of one file as one dump, under the same
  switch and question as Singles, and only Multis whose checksum holds. A
  Multi cannot be sent to another number, and its sections refer to bank slots
  of the instrument: the Singles they need are not sent along. Checked on a
  K5000S only by sending back what it had sent, and by writing one Multi to
  another number with the command-line tool (2026-12-31). The identity reply
  switches nothing.
- The ports are chosen anew in every session; the choice is not saved.

**In rare banks the wave kits of a preset lie away from its header.** This is the
case in 4 of 4072 corpus slots, all in one bank. The reader finds them through the
slot's pointers if those lead to a complete, intact set, and reports it. If they do
not, the preset is read as before and shows `ChecksumMismatch`; its kits may then be
the wrong ones.

**Multi files (KC1/KCA) are read, never written; arpeggio data (KRA) is not read.** KRA files
are named in the Import Report as "not read by this version" and otherwise left
alone.

**Disk images (stages E3a, E3b).** A 1.44 MB FAT12 `.IMG` opens on the Disk
Images page with its files, sizes, clusters, fragmentation, free space and
every inconsistency; files can be copied out byte for byte. A new empty image
can be created, and an opened image edited - add, replace, rename, remove
files - and saved **as a new file**. Limits, all deliberate:

- **Writing images is `Experimental` and off by default** (decision Q4). It is
  switched on per session with *Disk → Enable Experimental Image Writing*;
  every start begins with it off. Newly built images pass `fsck.fat` and read
  back byte for byte through mtools in the tests, but **nothing has been tried on
  a Gotek or a K5000**. An edited image keeps its boot sector, and with it any
  defect there: all 6 editable corpus images have a boot-sector label that the
  root directory lacks, before and after. Keep the original images.
- **The opened image is never written to**, and Save Image As never replaces
  any existing file. To update a disk image, save a new one and swap it in.
- **An image is rebuilt, not patched.** Files are packed contiguously in
  directory order; the boot sector, volume label, names, attributes and
  timestamps of files are kept. Deleted entries and lost clusters disappear.
  Two saves of the same content give identical bytes. Even an unedited
  image saved as a new file is written in this rebuilt, packed form.
- **Only clean, flat images can be edited.** An image with any reported
  problem, a subdirectory, long file names, no boot signature, clusters that
  hold data but belong to no file, or clusters marked bad stays read-only
  (reading and extracting still work); the page says why. The remains of
  deleted entries are not carried over; the page says so before the first
  edit.
- **Names must be DOS 8.3 names.** A file whose own name is not one is not
  shortened silently: the user is asked for a name.
- **No Undo for image edits** - they are in memory until saved, and closing,
  opening or creating another image asks first.
- Deep Extract copies the image's files into a folder and imports the K5000
  files from there, so Library entries refer to real files. Not supported:
  other floppy formats (720 KB, HFE).

**Banks E/F need the user's word.** The application cannot detect an ME-1;
E and F are shown only when the user marks one as installed (Bank menu).

**GUI gaps against `UI_SPEC.md`:** the Multis, Disk Images, SysEx and Settings
pages have no written layout specification yet; what they do is listed in
`UI_SPEC.md`.

**Dragging presets out writes temporary copies.** A drag from the Library or a
bank carries KA1 files for the file manager. They are byte-exact copies, written
to a temporary folder when the drag starts and removed when the application
closes; a drag of more than 128 presets carries none. Not tried with Windows
Explorer itself: the tests check the files and the drop handlers.

**Files dropped on a slot are placed whole or not at all.** They are imported in
any case. If a destination slot is occupied, or the presets do not fit before
the end of the bank, nothing is placed and the status bar says why. Undo takes
back the placement, not the import. *Open as Bank* needs every slot number of
the bank file to be free in the target bank.

## Structural limitations of Version 1

Out of scope by design (specification §22): full synthesis/additive editor,
automatic categorization, AI classification, cloud or online services, KRA
graphical editing, automatic duplicate cleanup, live audition, hardware
discovery.

ME-1 banks E/F and the K5000 SysEx device protocol were on this list and were
moved into Version 1 by [decision Q8](OPEN_QUESTIONS.md) (stages E2 and E4).
Both are implemented as Experimental. The real MIDI port followed with [decision Q9](OPEN_QUESTIONS.md).

No deduplication subsystem (§21). Physical deletion of source files is
deliberately not implemented (§24); "remove from workspace" never touches the
file system.

## Verification honesty

Parsing for KA1 and KAA is `GoldenTested`, but the golden tests are
**corpus-gated**: they run only where `K5000_REFERENCE_CORPUS` points at an
extracted copy of the private corpus, and skip in public CI. A clean public
checkout therefore proves less than a local run does.

**All 33 golden tests ran against the corpus on 2026-12-18**, on Windows 11
(MSVC 19.44) and on Ubuntu 24.04 under WSL 2 (GCC 13.3, with mtools and
`fsck.fat` required). 31 passed and 2 failed; the failures were real files that
break a documented rule. Since the reader fixes of 2026-12-19 to 2026-12-30, checked
on Windows only, none fails (see [`TEST_MATRIX.md`](TEST_MATRIX.md)).

| Checked against the corpus | Not checked |
| --- | --- |
| KA1 and KAA reading, import, export, projects | The GUI: synthetic fixtures only |
| KA1 rename | One-Single and one-Multi dumps; dumps of bank D, E or F: the corpus has none |
| KAA bank builder on the 63 clean banks | Re-based or reordered banks |
| KCA size, checksum and instrument numbers; Multi bank dumps | The meaning of the other Multi fields |
| Single bank dumps: decoding, and re-encoding of 14 | Origin of the 42 `.SYX` files, one compilation of unverified source |
| FAT12 reading, and rebuilding of 6 images | Rebuilding images with long names or subdirectories: refused |
| | The device protocol: simulated instrument, and one K5000S |

**Nothing is `HardwareVerified`.** No file produced by this project has been
loaded on a real K5000S from a disk or a Gotek. Over MIDI the instrument took
Singles, banks and Multis and gave back the same bytes; how they sound was not
checked. Claims about files are about bytes, not about the instrument.

## Format gaps that constrain the roadmap

Recorded in full in [`FORMAT_NOTES.md`](FORMAT_NOTES.md):

- Most of the 82-byte common block is unidentified and carried verbatim.
- The 806-byte ADD wave kit's internal layout is unknown; it is copied and
  checksummed, never interpreted.
- The PCM wave kit numbering (observed range 341..511) matches Edisyn's split
  (bank B uses 0-340). V1 only needs the `== 512` additive test.
- One corpus file is structurally ambiguous and is reported as such rather than
  guessed. 25 more are malformed and are rejected with a reason.

## Limits found by the 2026-09-12 audit

Full detail in [`AUDIT_2026-09-12.md`](AUDIT_2026-09-12.md).

- **The KAA base address is a heuristic, not a value read from the file.** It
  assumes the lowest address any pointer still names is where the data region
  begins. Deleting the first-allocated patch from a bank would break that, and
  because deleted bytes remain in place the slots could still parse and fail only
  on their checksums. No corpus bank does this. A bank where every readable slot
  fails is now reported as a suspect base rather than as many damaged patches.
- **`k5000cli extract` had a TOCTOU gap (F6) - closed on 2026-12-17.** Export
  now creates its temporary file exclusively and promotes it with a rename that
  refuses an existing target (`MoveFileExW` without replace on Windows,
  `renameat2(RENAME_NOREPLACE)` or `link()` elsewhere). The CLI and the GUI share
  that one path. Side effect: `extract` no longer writes a slot whose structure
  is an unsupported variant; it reports it instead.
- **A suspect base address is detected only when *every* readable slot fails
  its checksum.** That is the signal the reader has. A shifted bank in which
  some slot happened to checksum correctly would not be flagged; its presets
  would be offered as usable. No corpus bank is shifted at all.
- **Golden-test coverage depends on a short corpus path on Windows.** Files
  behind paths over `MAX_PATH` cannot be opened. This no longer passes in
  silence, but it does still reduce what a run proves — the suite tells you.
