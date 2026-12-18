# Test matrix

Rows are taken from the final acceptance matrix (specification §43). Every row
must eventually carry an honest value in all five columns — "works" without
evidence is not an acceptable entry (§43).

Legend: `—` not started · `partial` · `yes` · `n/a`

| Capability | Implemented | Automated test | Golden/reference test | Hardware test | Remaining risk |
| --- | --- | --- | --- | --- | --- |
| KA1 import | yes | yes | yes | — | Read-only. Most common-data bytes remain unidentified. Library import path run over the whole corpus (2026-12-17); the GUI on top of it only on synthetic fixtures |
| KA1 export | partial | yes | yes | — | All 5007 usable corpus presets exported, read back byte-identical and re-imported with the same hashes and states. Byte-exact copy of an imported payload to a new file, read back and reparsed. **Not a serializer**; renaming is the separate row below |
| KA1 rename (E2b) | yes, `Experimental` | yes | prepared, not yet run | — | Name-only writer: name and checksum change, nothing else. Unit-tested on synthetic patches (every printable character in every position, random unidentified bytes, every refusal); five corpus tests written, run here only on a synthetic corpus. Unknown whether the K5000 expects any other byte to change with the name |
| KAA import | yes | yes | yes | — | Base = smallest non-zero pointer, validated by checksum on 4072 patches; gap contents unknown |
| KAA export | — | — | — | — | No writer. Allocation rule and address-ordering requirement unconfirmed |
| KAA → KA1 mass export | yes | yes | yes | — | Byte-exact extraction; 2210 payloads reproduce a standalone KA1 exactly. GUI batch export uses the same exporter |
| KAA → SYX mass export | — | — | — | — | SysEx framing unknown |
| KA1/SYX mass import | partial | yes | yes | — | KA1 and KAA: files, folders (recursive), per-file report, cancel. One report per corpus file, re-import adds nothing. SYX not read |
| Bank A editing | partial | yes | n/a | n/a | Place, move, copy, swap, clear, compact, sort; no rename, no KAA written from it, not persisted |
| Bank D editing | partial | yes | n/a | n/a | Same code path as Bank A |
| Bank capacity validation | partial | yes | — | — | Slot and byte budget shown per workspace bank; over budget warns (Q3). No export gate, because no bank is exported |
| KC1 | — | — | — | — | See OPEN_QUESTIONS Q1 |
| KCA | — | — | — | — | See OPEN_QUESTIONS Q1 |
| KCA mass export | — | — | — | — | See OPEN_QUESTIONS Q1 |
| Multi reference management | — | — | — | — | See OPEN_QUESTIONS Q1 |
| Single SysEx | — | — | — | — | Unverified |
| Bank SysEx | — | — | — | — | May be dropped from V1 |
| Multi SysEx | — | — | — | — | May be dropped from V1 |
| Windows Explorer drag-in | partial | yes | n/a | n/a | Files and folders onto the Library (and onto a bank, which imports to the Library). Tested with synthetic drop events, not with Explorer itself |
| Internal drag-and-drop | yes | yes | n/a | n/a | Library → slot, slot → slot, across banks; Ctrl copies. Tested through the drop handler and synthetic drop events, not a real mouse drag |
| Drag-out to Explorer | — | — | n/a | n/a | SHOULD, not blocking |
| Keyboard shortcuts | partial | partial | n/a | n/a | Ctrl+N/O/S/Shift+S (project), Ctrl+I/Shift+I (import), Ctrl+E/F/Z/Y/Shift+Z/X/C/V, Delete, Esc. F2 present and disabled. Undo/Redo/Delete/Esc tested as key events, the rest through their actions |
| Mouse-wheel behaviour | yes | yes | n/a | n/a | Ctrl+Wheel changes card density only |
| Mouse Back/Forward | — | — | n/a | n/a | — |
| Undo/Redo | yes | yes | n/a | n/a | One history for workspace changes and Library removal; same path for menu, keys and drops. Saved point tracked for the unsaved-changes marker |
| FAT12 reading | yes | yes | — | n/a | Synthetic images plus an mtools cross-check (Linux CI). Not yet run on the 15 corpus images: `Experimental` |
| FAT12 writing | yes | yes | — | — | `Experimental`, off by default. Every built image is re-read by this reader; tests also run `fsck.fat` and read back through mtools (Linux CI). No corpus or Gotek test |
| IMG opening | yes | yes | — | n/a | Read-only; wrong size or non-standard BPB refused with a reason |
| IMG creation | yes | yes | — | — | Fresh boot sector like mkfs.fat; deterministic output |
| IMG modification | yes | yes | — | — | Rebuild from a model, saved only as a new file; clean flat images only. Round trip open → edit → save → reopen → extract tested byte for byte |
| IMG Extract All | yes | yes | — | n/a | Byte-exact, new files only, read back before naming; inconsistent chains not extracted |
| IMG Deep Extract | — | — | — | n/a | — |
| Workspace persistence | partial | yes | yes | n/a | A project over all 5030 corpus presets with both banks filled reopens with every entry present. Library list and Bank A/D saved as references with SHA-256; missing/changed sources reopen as placeholders. Multi and disk-image state do not exist yet |
| Source-file safety | yes | yes | yes | n/a | Size and mtime of every corpus file re-checked after a full parse run, and after import, export of every usable preset and a project save and reopen. Import, workspace and export tests re-read the synthetic sources and find them unchanged |
| Hardware KA1 validation | n/a | n/a | n/a | — | — |
| Hardware KAA validation | n/a | n/a | n/a | — | — |
| Hardware KCA validation | n/a | n/a | n/a | — | — |
| Gotek IMG validation | n/a | n/a | n/a | — | — |

## What the automated tests are

| Suite | Where | Runs in public CI | Count |
| --- | --- | --- | --- |
| Unit (Catch2, synthetic fixtures) | `tests/unit` | yes | 160 |
| Golden (Catch2, private corpus) | `tests/golden` | **no - all 26 skip** | 26 (8 parser, 8 library, 5 disk image, 5 KA1 rename) |
| GUI (Qt Test, offscreen platform) | `tests/gui` | yes, where Qt is installed | 44 cases in one CTest entry |

The skipped golden tests are listed by name at the end of every `ctest`
run. A green public run says nothing about the corpus.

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
