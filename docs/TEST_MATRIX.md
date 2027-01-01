# Test matrix

Rows are taken from the final acceptance matrix (specification §43). Every row
must eventually carry an honest value in all five columns — "works" without
evidence is not an acceptable entry (§43).

Legend: `—` not started · `partial` · `yes` · `n/a`

| Capability | Implemented | Automated test | Golden/reference test | Hardware test | Remaining risk |
| --- | --- | --- | --- | --- | --- |
| KA1 import | yes | yes | yes | — | Read-only. Most common-data bytes remain unidentified. Library import path run over the whole corpus (2026-12-17); the GUI on top of it only on synthetic fixtures |
| KA1 export | partial | yes | yes | — | All 5007 usable corpus presets exported, read back byte-identical and re-imported with the same hashes and states. Byte-exact copy of an imported payload to a new file, read back and reparsed. **Not a serializer**; renaming is the separate row below |
| KA1 rename (E2b) | yes, `GoldenTested` (2026-12-18), behind its switch | yes | yes (2026-12-18) | — | Name-only writer: name and checksum change, nothing else. Unit-tested on synthetic patches (every printable character in every position, random unidentified bytes, every refusal); all 6301 `Valid` corpus presets renamed and re-imported, 0 failures. Unknown whether the K5000 expects any other byte to change with the name |
| KAA import | yes | yes | yes | — | Base = smallest non-zero pointer, validated by checksum on 4072 patches; gap contents unknown. In 4 slots of one bank the kits do not follow the header; they are read through the kit pointers and reported (2026-12-29) |
| KAA export (E2c) | yes, `Experimental` | yes | yes (2026-12-29) | — | Bank builder: slot order, kit pointers by source, zero fill, verified by the reader. All 63 clean corpus banks rebuilt with every kit pointer placed as in the original (kits stored away from their header go back behind it); 12 banks with a failing wave-kit checksum and 1 with an unsupported wave number are refused. Re-based layout untested on a K5000 |
| KAA → KA1 mass export | yes | yes | yes | — | Byte-exact extraction; 2210 payloads reproduce a standalone KA1 exactly. GUI batch export uses the same exporter |
| KAA → SYX mass export | yes, `Experimental` | yes | partial | — | `to-syx` / Save Bank as SysEx: one bank dump, framing only. Layout matches three third-party captures and 20 of 34 corpus dumps |
| KA1/SYX mass import | yes | yes | yes | — | KA1, KAA and SYX (one-Single and bank dumps): files, folders (recursive), per-file report, cancel. KA1/KAA: one report per corpus file, re-import adds nothing. The 42 corpus SYX files add 1672 Singles, 1670 of them usable (6677 of 6702 presets in all, every one exported and re-read byte-identical). 8 of the files hold only Multis. |
| Bank A editing | yes | yes | n/a | n/a | Place, move, copy, swap, clear, compact, sort; persisted in projects; written as KAA/SYX only behind the experimental switch |
| Bank D editing | yes | yes | n/a | n/a | Same code path as Bank A |
| Bank E / F editing (ME-1) | yes | yes | n/a | — | Same code path; shown only when the user marks an ME-1 installed. ME-1 cannot be detected without MIDI |
| Bank capacity validation | partial | yes | — | — | Slot and byte budget shown per workspace bank; over budget warns (Q3). Writing a bank refuses more than 131072 bytes, the physical region |
| KC1 | partial (read) | yes | via KCA (2026-12-18) | — | Layout from three implementations, no standalone file in the corpus; reading `GoldenTested` through the KCA slices. No writer |
| KCA | partial (read), `GoldenTested` | yes | yes (2026-12-18) | — | 64 × 103 bytes; all 13 corpus files have that size and all 832 checksums hold. Field meanings beyond the instrument number still from code only |
| KCA mass export | yes, `Experimental` | yes | — | — | `k5000cli kca-extract --experimental <file> <dir>`: byte-exact KC1 slices |
| Multi reference management | partial | yes | n/a | — | Multis page resolves every section against the workspace; changes to referenced slots are announced. Not enforced, not persisted |
| Single SysEx | yes, `Experimental` | yes | — | — | Decode, encode, re-encode byte for byte on synthetic data. The corpus has no one-Single dump |
| Bank SysEx | yes, `Experimental` | yes | yes (2026-12-30) | — | Tone map + KA1 images in slot order. 14 of 14 dumps with only `Valid` patches re-encode byte for byte; 13 dumps hold leftover wave-kit blocks, which are skipped and reported (2026-12-19); all 1672 announced Singles are read. 1 dump holds a patch its tone map does not mark; it is reported, not returned, and confirmed by a KAA bank (2026-12-30). Bank B (K5000W ROM) not read |
| Multi SysEx | partial, `Experimental` | yes | yes, reading bank dumps | — | 8 corpus bank dumps have the documented size, 512 of 512 checksums hold. One-Multi dump seen on a K5000S only; the corpus has none |
| SysEx device protocol (E4) | yes, `Experimental` | yes, simulated K5000 | n/a | partial (2026-12-30, 2026-12-31) | Requests, bank dumps in pieces, stale/late/foreign replies, cancel, port errors, write replies, identity against a simulated K5000. On one K5000S: identity, Singles, banks and Multis in both directions, write complete. Not seen on hardware: write-error replies, a dump started at the panel, K5000W/R |
| Real MIDI port (Q9, Windows) | adapter against a scripted engine transport; SysEx page against a scripted K5000 | yes (Windows jobs; the page also on Linux) | n/a | — | Port list, open/refuse, bytes in order, reported data loss = error, send errors; page: connect, identify, receive Single/bank/panel dump into file + Library + slot, cancel, send behind switch and confirmation. The automated tests open no real port; `k5000_gui_hardware_tests` does, when its ports are named, and passed on one K5000S with one interface |
| Windows Explorer drag-in | yes | yes | n/a | n/a | Files and folders onto the Library; onto a bank slot (imported and placed from there, one KAA asks first); onto the Multis and Disk Images pages. Tested with synthetic drop events, not with Explorer itself |
| Internal drag-and-drop | yes | yes | n/a | n/a | Library → slot, slot → slot, across banks; Ctrl copies. Tested through the drop handler and synthetic drop events, not a real mouse drag |
| Drag-out to Explorer | yes | yes | n/a | n/a | Library rows and bank slots carry byte-exact KA1 copies in a temporary folder, up to 128 per drag. The files and the handlers are tested; a drop in Explorer itself is not |
| Keyboard shortcuts | partial | partial | n/a | n/a | Ctrl+N/O/S/Shift+S (project), Ctrl+I/Shift+I (import), Ctrl+E/F/Z/Y/Shift+Z/X/C/V, Delete, Esc, Alt+Left/Right (back/forward). F2 renames as a new KA1 (behind its switch). Undo/Redo/Delete/Esc tested as key events, the rest through their actions |
| Mouse-wheel behaviour | yes | yes | n/a | n/a | Ctrl+Wheel changes card density only |
| Mouse Back/Forward | yes | yes | n/a | n/a | History over the destinations visited; Mouse 4 / 5 as synthetic button presses, and the two menu actions |
| Undo/Redo | yes | yes | n/a | n/a | One history for workspace changes and Library removal; same path for menu, keys and drops. Saved point tracked for the unsaved-changes marker |
| FAT12 reading | yes | yes | yes (2026-12-18) | n/a | 15 corpus images, 1061 files identical to mtools; synthetic images in Linux CI. Reading `GoldenTested` since 2026-12-18 |
| FAT12 writing | yes | yes | yes (2026-12-18) | — | `Experimental`, off by default. Every built image is re-read by this reader; tests also run `fsck.fat` and read back through mtools (Linux CI). 6 of 15 corpus images are editable; all 6 rebuild without loss and get the same `fsck.fat` verdict as the original. No Gotek test |
| IMG opening | yes | yes | yes | n/a | Read-only; wrong size or non-standard BPB refused with a reason |
| IMG creation | yes | yes | — | — | Fresh boot sector like mkfs.fat; deterministic output |
| IMG modification | yes | yes | partial | — | Rebuild from a model, saved only as a new file; clean flat images only. Round trip open → edit → save → reopen → extract tested byte for byte |
| IMG Extract All | yes | yes | yes | n/a | Byte-exact, new files only, read back before naming; inconsistent chains not extracted |
| IMG Deep Extract | yes | yes | — | n/a | Extracts to a folder, then imports the K5000 files from there |
| IMG from workspace | yes, `Experimental` | yes | — | — | One KAA per non-empty bank, built by the bank builder, in a new unsaved image |
| Workspace persistence | partial | yes | yes | n/a | A project over all 5030 corpus presets with both banks filled reopens with every entry present. Library list and Bank A/D saved as references with SHA-256; missing/changed sources reopen as placeholders. Multi and disk-image state do not exist yet |
| Source-file safety | yes | yes | yes | n/a | Size and mtime of every corpus file re-checked after a full parse run, and after import, export of every usable preset and a project save and reopen. Import, workspace and export tests re-read the synthetic sources and find them unchanged |
| Hardware KA1 validation | n/a | n/a | n/a | — | — |
| Hardware KAA validation | n/a | n/a | n/a | — | — |
| Hardware KCA validation | n/a | n/a | n/a | — | — |
| Gotek IMG validation | n/a | n/a | n/a | — | — |

## What the automated tests are

| Suite | Where | Runs in public CI | Count |
| --- | --- | --- | --- |
| Unit (Catch2, synthetic fixtures) | `tests/unit` | yes | 236 on Windows (6 for the MIDI port adapter), 230 elsewhere |
| Golden (Catch2, private corpus) | `tests/golden` | **no - all 33 skip** | 33 (8 parser, 8 library, 5 disk image, 5 KA1 rename, 2 SysEx survey, 5 bank builder / Multi / SysEx) |
| GUI (Qt Test, offscreen platform) | `tests/gui` | yes, where Qt is installed | 60 cases in one CTest entry |

The skipped golden tests are listed by name at the end of every `ctest`
run. A green public run says nothing about the corpus.

**Last corpus run: 2026-12-18**, on the corpus machine.

| Environment | Passed | Failed | Skipped |
| --- | --- | --- | --- |
| Windows 11, MSVC 19.44, Release | 30 | 2 | 1 (needs mtools / `fsck.fat`) |
| Ubuntu 24.04 (WSL 2), GCC 13.3, Release, `K5000_REQUIRE_FAT_TOOLS=1` | 31 | 2 | 0 |

The same two tests fail on both: *ADD-kit pointers belong to their source* and
*K5000 dumps decode and re-encode byte for byte*. Both found real files that
break a documented rule ([`FORMAT_NOTES.md`](FORMAT_NOTES.md)); they were not
relaxed. An AddressSanitizer/UBSan build of all 33 reports nothing in this
project's code.

**2026-12-19, after the decoder fix, Windows only:** again 30 passed, 2 failed,
1 skipped. The SysEx test now fails on one dump (a surplus patch) instead of 14.
It was extended: a dump with leftover blocks must be accounted for to the last
byte, and 531 of the 545 Singles in such dumps must match a KA1 or KAA patch.

**2026-12-29, after the KAA reader fix, Windows only:** 31 passed, 1 failed,
1 skipped. Only the SysEx test still fails, on that one dump. The KAA pointer test
passes: the 6 sources that broke the rule are read through their pointers, and the
4 presets must exist byte for byte in a SysEx dump.

**2026-12-30, after the decoder change for the incomplete tone map, Windows only:** 32 passed, 0 failed,
1 skipped. The dump with 85 patches for 84 announced slots is now a case of its
own, not an accepted failure: the test requires exactly one such dump, and a KAA
bank with the same patches in the same slots and the last one in a later slot.

## Reference corpus

Golden tests run against an external, read-only corpus (see
[`OPEN_QUESTIONS.md` Q2](OPEN_QUESTIONS.md)). Tests that require it are **skipped
with an explanatory message** when it is unavailable, so a clean public checkout
still passes. Reference files supplied by the user are never modified by tests
(specification §26).

Corpus inventory as surveyed on 2026-08-23: 963 `.KA1`, 76 `.KAA` (all exactly
134 660 bytes), 42 `.SYX`, 13 `.KCA`, 5 `.KRA`, 15 `.IMG` (all exactly
1 474 560 bytes).

The corpus is **private and never committed** — it contains commercial preset
content. Its location comes from the `K5000_REFERENCE_CORPUS` CMake cache
variable or the matching environment variable. Public tests run on the
synthetic and freely redistributable fixtures in `testdata/fixtures/`; see
[`../testdata/README.md`](../testdata/README.md).

## Verification levels

Each row's status is backed by the per-format `VerificationLevel`
(`Unsupported → Experimental → Observed → GoldenTested → HardwareVerified`,
tracked separately for Parsing, Writing and Conversion — decision Q4). A row
reaches `GoldenTested` only with a passing round-trip and golden test, and
`HardwareVerified` only with a dated row in
[`HARDWARE_ACCEPTANCE.md`](HARDWARE_ACCEPTANCE.md). A test asserts this
correspondence, so the levels cannot drift ahead of the evidence.
