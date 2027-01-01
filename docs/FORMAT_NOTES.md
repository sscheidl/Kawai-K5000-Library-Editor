# Format notes

Specification §6/§30: never claim support for an unverified variant, and never
guess undocumented binary fields silently.

> Every figure in this document was re-derived from the corpus on 2026-09-12 by
> an implementation written independently of both the C++ parser and
> `tools/research/`, and all of them reproduced exactly. See
> [`AUDIT_2026-09-12.md`](AUDIT_2026-09-12.md). One clarification worth carrying
> here: out-of-range wave kit values are not unique to the single ambiguous
> file — there are 12 occurrences across 11 files. The other 11 are already
> `Malformed` on length grounds and so fall outside the 938 files analysed
> below, which is why the counts here are unaffected.

## Two separate scales

Research evidence and implementation status are deliberately **not** the same
thing, and are never merged into one column. Understanding a field is not the
same as having shipped a tested parser for it.

### 1. Evidence label — what we know about a fact

Applies to the format facts in this document. Every field table below carries
one per row.

| Label | Meaning |
| --- | --- |
| `Hypothesis` | Proposed from documentation or inference; not yet tested against files. |
| `Observed` | Seen consistently in reference files, by inspection rather than by a systematic check. |
| `VerifiedAgainstCorpus` | Checked programmatically across the whole private corpus by a reproducible probe in `tools/research/`. |
| `GoldenTested` | Additionally asserted by an automated test in this repository. |
| `HardwareVerified` | Confirmed on the real K5000S / Gotek and logged in `HARDWARE_ACCEPTANCE.md`. |

Nothing in this document is `HardwareVerified` yet. The golden tests are
corpus-gated: they skip in public CI, where no corpus exists, and run locally
when `K5000_REFERENCE_CORPUS` is configured.

### 2. `VerificationLevel` — what the code actually does

Decided in [`OPEN_QUESTIONS.md` Q4](OPEN_QUESTIONS.md), anchored in the core as
`k5000::VerificationLevel`, tracked **separately for Parsing, Writing and
Conversion**:

```
Unsupported → Experimental → Observed → GoldenTested → HardwareVerified
```

Write paths below `GoldenTested` are disabled unless explicitly enabled, which
`isSupportedForWriting()` enforces and `tests/unit/test_verification.cpp`
asserts. A level is raised only in the commit that adds the code and tests
behind it.

## Per-format status

| Format | V1 scope | Evidence | Parsing | Writing | Conversion |
| --- | --- | --- | --- | --- | --- |
| KA1 (single) | required | `GoldenTested` | `GoldenTested` | `GoldenTested` (name only, behind its switch) | `Unsupported` |
| KAA (single bank) | required | `GoldenTested` | `GoldenTested` | `Experimental` (bank builder) | `Unsupported` |
| KAA → KA1 extraction | required | `GoldenTested` | n/a | n/a | byte-exact copy, reported under parsing |
| Single SysEx (one and bank dump) | required | `Observed`; the documented bank layout holds for 20 of 34 corpus dumps | `Experimental` | `Experimental` | `Experimental` (KA1/KAA ↔ SysEx, framing only) |
| KC1 / KCA (multi) | required | size and checksum `GoldenTested`, fields `Hypothesis` | `GoldenTested` | `Unsupported` (KC1 = byte-exact slice of a KCA) | `Unsupported` |
| Multi SysEx | only if verifiable | bank dump `GoldenTested`, one-Multi dump `HardwareObserved` | `Experimental` | `Experimental` (wraps KC1/KCA bytes) | n/a |
| K5000 dump protocol | E4 codecs, fake transport, real MIDI port (Windows) | `HardwareObserved` on one K5000S; write-error replies `Hypothesis` | `Experimental` | `Experimental` | n/a |
| KRA (arpeggio) | pass-through only | `Observed` (3 public and 5 corpus files, all 1824 bytes) | `Unsupported` | `Unsupported` | n/a |
| FAT12 / 1.44 MB IMG | required | `GoldenTested` (15 corpus images) | `GoldenTested` | `Experimental` | n/a |
| Bank capacity model | required | `VerifiedAgainstCorpus` | `Unsupported` | n/a | n/a |

Only the KA1 name-only writer is `GoldenTested` (corpus run 2026-12-18). No
writer is on by default: each sits behind its own per-session switch, the KA1
rename too, by the owner's decision, because no written file has been loaded on a
K5000. See
[Stop conditions](#stop-conditions).

## Sources

- **"Making Sense of Kawai K5000 Patch Data Files"** — digitalsynth.net
  (Conifer Productions Oy, © 2019–2025). Local PDF, 5 pages. Reproduces a full
  `kaanalyz -lp` listing of `WIZOO.KAA`: base address, per-patch sizes,
  source-composition strings, memory-usage percentages.
- **Kawai MIDI implementation**, via the same lineage — the Single Tone checksum
  definition tested below.
- **`kaanalyz` by Jens Groh** (via the article) — the original C implementation
  behind the KAA pointer-table model. Not read directly.
- Kawai K5000 user manual, page 119 — the file-type list.

Consulted on 2026-12-18 for stages E2c, E2d and E4 (facts only - no code was
copied; see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)):

| Id | Source | Revision | Licence |
| --- | --- | --- | --- |
| ED | Edisyn, `edisyn/synth/kawaik5000/` | `d17e899` | Apache-2.0 |
| KK | KnobKraft-orm, `adaptations/KawaiK5000.py`, its tests and three captured K5000R bank dumps | `523a10c` | AGPL-3.0 (repository) |
| KT | coniferprod/k5ktools | `66c9984` | MIT |
| KS | coniferprod/KSynthLib (same author as KT - one line of evidence) | `a3729f5` | MIT |
| JG | Jens Groh's 1999 tools `kaatoka1`, `kaanalyz` 1.0/1.1 (forum archives) | - | non-commercial / none stated |

The official Kawai MIDI implementation document could not be obtained; KS
quotes its table 5.2. Where sources disagree, the disagreement is recorded
below rather than resolved by preference.

## Reference corpus

Private, read-only, never committed ([`OPEN_QUESTIONS.md` Q2](OPEN_QUESTIONS.md)).
Public tests use synthetic fixtures built in code. Metadata is published in
[`../testdata/REFERENCE_MANIFEST.csv`](../testdata/REFERENCE_MANIFEST.csv) under
anonymous fixture ids — no payloads, no original filenames.

| Type | Count | Sizes |
| --- | --- | --- |
| `.KA1` | 963 | 254 – 5434 bytes |
| `.KAA` | 76 | all exactly 134 660 bytes |
| `.SYX` | 42 | 34 Single bank dumps of 29 598 – 130 420 bytes, 8 Multi bank dumps of 6600 bytes |
| `.KCA` | 13 | all exactly 6592 bytes |
| `.KRA` | 5 | all exactly 1824 bytes |
| `.IMG` | 15 | all exactly 1 474 560 bytes |

---

# KA1

## Known structure

A K5000 single patch is one contiguous byte range. A `.KA1` file is exactly that
range, with no header, wrapper or trailer.

| Part | Size | Count | Evidence |
| --- | --- | --- | --- |
| Common block | 82 bytes | 1 | `GoldenTested` |
| Source descriptor | 86 bytes | `S` = 1..6 | `GoldenTested` |
| ADD wave kit | 806 bytes | `A`, one per additive source | `GoldenTested` |

```
patch size = 82 + 86 * S + 806 * A
```

Source descriptors come first as a block, then the ADD wave kits in source
order. A PCM source contributes a descriptor but no wave kit.

The 82-byte common block is the checksum byte plus 81 bytes of common data. The
research literature quotes "81 bytes"; both descriptions refer to the same
layout and the constant in the code is the full 82-byte block including the
checksum.

**The entire payload is 7-bit.** No byte ≥ 0x80 occurs in any of the 937
structurally complete corpus files. This corroborates the claim that KAA patches
are in the same format as the K5000 SysEx data, and means a KA1 → SysEx
conversion should be framing only, with no nibbleization.

Reproduce: `python tools/research/ka1_source_probe.py <corpus>`

## Field table

| Field | Offset | Size | Meaning | Evidence |
| --- | --- | --- | --- | --- |
| checksum | `0x00` | 1 | Kawai Single Tone checksum, 7-bit | `GoldenTested` |
| *(unidentified)* | `0x01`–`0x26` | 38 | not analysed; preserved verbatim | — |
| constant | `0x27` | 1 | always `0x00`; the only byte constant across all 937 complete files | `VerifiedAgainstCorpus` |
| name | `0x28` | 8 | ASCII, space-padded; `0x7F` occurs as a K5000 display glyph | `GoldenTested` |
| *(unidentified)* | `0x30`–`0x32` | 3 | not analysed; preserved verbatim | — |
| source count `S` | `0x33` | 1 | 1..6 | `GoldenTested` |
| *(unidentified)* | `0x34`–`0x51` | 30 | not analysed; preserved verbatim | — |
| sources start | `0x52` | 86 × `S` | source descriptors | `GoldenTested` |
| wave kit number | source `+28` | 2 | two 7-bit bytes, high first; `512` = additive | `GoldenTested` |
| ADD kits start | `0x52 + 86·S` | 806 × `A` | additive wave kits | `GoldenTested` |
| ADD kit checksum | kit `+0` | 1 | same formula, over the kit | `VerifiedAgainstCorpus` |

Everything marked *unidentified* is carried through untouched. Not understanding
a byte is never a reason to normalize it (§5).

## Checksum

**`VerifiedAgainstCorpus`, and `GoldenTested`.**

```
checksum = ( sum(common[1..81]) + sum(all active source descriptors) + 0xA5 ) & 0x7F
```

The scope is the important part: the **ADD wave kits are excluded**. Each kit
carries its own checksum in its first byte, computed the same way over the rest
of the kit.

| Measurement | Result |
| --- | --- |
| Structurally complete files tested | 937 |
| Patch checksum matches | **937** |
| Patch checksum mismatches | **0** |
| Malformed / skipped | 26 |
| ADD wave kits tested | 1674 |
| Kit checksum matches | 1670 |
| Kit checksum mismatches | 4 |

The four kit failures are independent evidence for the scope rule: those files
have corrupt wave kit data and *still* pass the patch checksum, which can only
happen if the patch checksum does not cover the kits.

Eight earlier candidate formulas were tested and all failed; that negative
result is kept in the project history so the work is not repeated. This ninth
formula was not invented — it comes from the documented Kawai definition and was
then tested, not assumed.

Reproduce: `python tools/research/ka1_checksum_probe.py <corpus>`

## ADD versus PCM detection

**`VerifiedAgainstCorpus`, and `GoldenTested`.**

Each 86-byte source descriptor carries a wave kit number at source-relative
offset `+28/+29`, as two 7-bit bytes, high byte first:

```
wave = (descriptor[+28] << 7) | descriptor[+29]
additive  <=>  wave == 512
```

Cross-checked against the file length, which fixes `A` independently:

| Measurement | Result |
| --- | --- |
| Files analysed | 938 |
| Sources inspected | 2611 |
| ADD sources | 1676 |
| PCM sources | 935 |
| Mixed ADD/PCM patches | 451 |
| Structural contradictions | **1** |
| `(S, A)` combinations observed | 24 |

The single contradiction is catalogued below. Non-additive wave numbers occupy
341..511 with one out-of-range outlier; the meaning of the PCM numbering is not
needed for V1 and is left open.

Reproduce: `python tools/research/ka1_source_probe.py <corpus>`

## Structural length calculation

This is the only permitted way to determine how long a patch is:

```
1. read the common block                  -> 82 bytes
2. read S from common offset 0x33         -> reject unless 1 <= S <= 6
3. read exactly S source descriptors      -> 86 * S bytes
4. classify each source by its wave kit   -> A = count of wave == 512
5. read exactly A ADD wave kits           -> 806 * A bytes
6. the patch ends there
```

Every step is bounds-checked against the input span before it reads. See
[`src/formats/ka1/Parser.cpp`](../src/formats/ka1/Parser.cpp).

## Malformed variants in the corpus

25 of 963 files fail the structural traversal, and 1 more is ambiguous. All are
**reported, never repaired** (§5). They are catalogued by expected parse state
in [`REFERENCE_MANIFEST.csv`](../testdata/REFERENCE_MANIFEST.csv).

| Category | Count | Behaviour |
| --- | --- | --- |
| Trailing bytes after a complete patch (`+2`, `+6`, `+10`, …) | most of the 25 | `Malformed`, payload truncated to the structural extent, extra bytes never adopted |
| Source count out of range (`0`, `127`) | 2 | `Malformed`, rejected before reading further |
| No valid `(S, A)` combination for the file length | 2 | `Malformed` |
| Length and descriptors disagree on `A` | 1 | `StructurallyAmbiguous` |
| Corrupt ADD wave kit data | 4 | `ChecksumMismatch`, patch checksum still valid |

The ambiguous file deserves note: its length implies three additive sources
while its descriptors imply two, and its **patch checksum is correct**. It is
self-consistent and still wrong, which is exactly the case that a "looks fine,
ship it" reader would mis-extract. The parser refuses to choose. The corpus run
of 2026-12-18 adds context: the file is exactly one 806-byte kit longer than its
descriptors say, the same surplus found in 13 corpus bank dumps (see
[Single SysEx](#single-sysex)).

**Text-mode copies - `GoldenTested`, reported only.** 21 files are longer than
their structure. For 19 of them, removing every `0D` that precedes a `0A` gives
exactly the structural length and a `Valid` patch, so they were damaged by a
text-mode transfer. Of the other two, one is the ambiguous file above. The other
gets the right length the same way, but its patch checksum still fails. Nothing is repaired.

## Name-only writer (stage E2b) — `GoldenTested`, off by default

`GoldenTested` since the corpus run of 2026-12-18 (result below). It still needs
*Edit → Enable Experimental Preset Renaming* in the GUI and `--experimental` in
the CLI; both keep their names.

`src/formats/ka1/Writer.cpp`. The single mutation: the 8-byte name at `0x28`
and the patch checksum at `0x00`. It rests on two facts already
`GoldenTested` above - the name's position and the checksum's scope - and on
none of the unidentified bytes, which are copied.

| Rule | Source / evidence |
| --- | --- |
| Only a patch that parses as `Valid` on its own is renamed | §5: re-checksumming a damaged patch would make it look healthy |
| Name: 1-8 characters `0x20..0x7E`, right-padded with `0x20`; trailing spaces are padding | space padding `Observed`; the corpus test re-types every printable name and must get the same bytes |
| `0x7F` is never written | it is a display glyph read from the corpus; whether the panel can enter it is unknown. The GUI does not pre-fill a name that holds one |
| A renamed copy is saved as `.KA1` | the importer recognises a single by its extension |
| Checksum recomputed over common + source descriptors, as the parser does | `VerifiedAgainstCorpus` (937/937); the corpus test cross-checks each renamed checksum by the delta of the name bytes |
| After writing: only `0x00` and `0x28..0x2F` differ, and the result parses `Valid` with the same structure | project rule (§25) |

Corpus run: `tests/golden/test_rename_corpus.cpp` renames every `Valid` preset
(loose KA1 and every bank slot), checks the bytes and the checksum, renames back
to the original, writes each through the exporter and imports it again, checks
that every non-`Valid` preset is refused, reports the name characters the
corpus uses, and counts presets the corpus holds under several names with
nothing but name and checksum changed. That count shows how often the corpus
contains such renames - made by a K5000 or by editor software, which the files
do not say. It cannot prove that no rename ever changes another byte.

```
cmake -S . -B build/corpus -G Ninja -DK5000_BUILD_GUI=OFF -DK5000_REFERENCE_CORPUS=<corpus>
cmake --build build/corpus --target k5000_golden_tests
build/corpus/bin/k5000_golden_tests "[rename]" -s
```

Not known from evidence: whether any other byte is meant to change with the
name, and how the K5000 displays characters its panel does not offer.

**Corpus run 2026-12-18.** 6301 `Valid` presets (loose files, bank slots and
SysEx Singles) were renamed, written as new files and imported back as `Valid`,
with 0 failures. Renaming to the stored name gives identical bytes, and renaming
back restores the original, for 6034 of them; the other 267 have a name the
writer does not produce (`0x7F`, blank or non-printable). All 94 presets that
are not `Valid` are refused. The corpus itself holds 14 groups of presets that
differ only in name and checksum (40 names, 66 pairs), and the checksum
difference matches the rule in all 66. All 6395 stored names are 7-bit text;
`0x7F` occurs 438 times, `-` is the most common character outside letters,
digits and space (4580).

## Validation states

`Valid` · `ChecksumMismatch` · `UnsupportedVariant` · `StructurallyAmbiguous` ·
`Truncated` · `Malformed`

Ordered by how unusable the payload is; the worst observation wins when several
combine. An ambiguous extent outranks an unrecognised variant, because not
knowing which bytes belong to the patch is worse than not knowing what they
mean. Reaching the end of the input is never by itself a reason to report
`Valid`.

---

# KAA

## Fixed file size

**`GoldenTested`.** Every one of the 76 reference banks is exactly
**134 660 bytes**.

| Region | Offset | Size |
| --- | --- | --- |
| Pointer table | `0x0000` | 3584 bytes = 128 slots × 7 dwords |
| End-of-used-data pointer | `0x0E00` | 4 bytes |
| Patch data region | `0x0E04` | 131 072 bytes (`0x20000`) |
| **Total** | | **134 660 bytes** |

`0xE04 + 0x20000 = 134660`. The 131 072-byte region is independently confirmed
by the published `kaanalyz` listing, which reports 87 424 bytes used as
"66.70% of memory" — 87 424 / 131 072 = 66.70 %.

## Pointer table

**`GoldenTested`.** Pointers are 4-byte **big-endian absolute addresses in the
instrument's memory map**, not file offsets. Zero means absent.

Each slot owns 7 consecutive pointers:

| Index | Meaning |
| --- | --- |
| 0 | Start of the patch. Zero ⇒ empty slot. |
| 1–6 | ADD wave kit for source 1–6. Diagnostic only — see the prohibition below. |

## Pointer interpretation

```
base        = smallest non-zero pointer anywhere in the table
file_offset = 0x0E04 + (pointer - base)
```

The base is **bank-dependent, not a constant**: `WIZOO.KAA` reports
`0x00344E74`, `ABANKINT.KAA` resolves to `0x00344E70`, `lead3.kaa` to
`0x0032407C`. It is recovered from the table, never assumed.

A base chosen because it makes one file work would prove nothing, so the mapping
was validated the hard way — by parsing the patch at every computed offset and
checking its Kawai checksum. A wrong base shifts every patch and destroys every
checksum.

| Measurement | Result |
| --- | --- |
| Banks tested | 76 |
| Banks where the base equals the lowest patch pointer | 76 / 76 |
| Occupied slots | 4072 |
| Patch checksum OK at the computed offset | **4072 / 4072** |
| Structurally rejected | 0 |
| Offsets outside the data region | 0 |
| Data-region usage | 0.8 % – 99.8 % |

The trailing dword at `0x0E00` is the end-of-used-data pointer:
`used = tail - base`.

Reproduce: `python tools/research/kaa_pointer_probe.py <corpus>`

## Capacity

**`VerifiedAgainstCorpus`.** A bank is bounded twice:

1. **128 slots** — the pointer table holds no more.
2. **131 072 bytes** of patch data — the fixed data region.

The byte budget binds first in practice: `ABANKINT.KAA` reaches 99.5 % of it
with only 60 patches. Per [Q3](OPEN_QUESTIONS.md), exceeding it produces a
warning rather than a hard export gate until the model is `GoldenTested` end to
end and confirmed on hardware.

## Fragmentation and padding

**`GoldenTested`.** Patch data is mostly contiguous but not always. 8 of the 76
corpus banks contain gaps where a patch does not abut its neighbour;
`ABANKINT.KAA` has 8 such gaps among its 60 occupied slots.

## Stale ADD-kit pointers

**`GoldenTested`.** 28 slots across the corpus carry an ADD wave kit pointer for
a source that does not exist — for example a pointer for source 4 in a patch
that has two sources. These are leftovers from a larger patch that previously
occupied the slot. In 29 slots the pointer-derived ADD count disagrees with the
wave kit classification.

Sizing from the pointer count instead of the descriptors produces measurably
worse results: extraction reproduces 2210 standalone KA1 files byte-for-byte
when sized structurally, and only 2195 when sized from the pointer table.

### Kits that do not follow their patch header

**`VerifiedAgainstCorpus`, 4 slots in one of the 76 banks** (found 2026-12-18, read
since 2026-12-29). In these slots the patch pointer names a header (common block
and sources) with a correct checksum, but the ADD wave kits do not follow it
directly. Between the two lies a region of exactly one header length
(`82 + 86 * S`). It is not a valid patch header, and its content is unidentified.
The stored kit pointers skip it: at those addresses all 6 kit checksums hold, and
at the structural position none does.

Header plus pointed-at kits is the right reading:

- All 4 presets read this way exist byte for byte in the corpus SysEx dumps, which
  know nothing of this bank's pointers. Two of them also lie in one piece
  elsewhere in the same bank file.
- The next patch starts exactly where the kits end, in all 4 slots.
- In the other 3062 slots with ADD kits, the pointers and the structure agree.
  28 of those hold a kit that fails its checksum either way.

The reader follows the kit pointers only if all of this holds; otherwise it reads
the slot as before:

- the header checksum is correct, and a kit in the normal place fails its own;
- every additive source has a pointer, and together they name one unbroken run of
  kits in source order;
- the run lies behind the header, and ends before the next patch and the end of
  the used data;
- every kit in it passes its checksum;
- no intact kit lies in the normal place, unless it is part of the run;
- no other patch in between owns the run. A cleared slot leaves its patch behind,
  and stale pointers could name those kits.

The payload is then the header and the kits, joined; the bytes between them are
not part of it. The slot is reported (`BankKitsDisplaced`), and the bank reads as
`UnsupportedVariant`, never as `Valid`.

## Extraction algorithm

```
parse the pointer table
derive base = smallest non-zero pointer
for each occupied slot:
    offset = 0x0E04 + (pointer - base)
    reject if offset falls outside the data region
    parse the patch structurally, bounded by the rest of the file
    if a kit fails and the kit pointers lead to a full, intact set: use those kits
    length = 82 + 86*S + 806*A          <- from the patch, nothing else
    copy exactly those bytes
```

Failures are reported per slot and never silently dropped.

## Prohibition on pointer-derived sizing

**Invariant A. Both of these are forbidden:**

```
size = next_pointer - pointer                  // banks are fragmented
size = f(count of non-zero ADD kit pointers)   // entries go stale
```

Also forbidden: `size = bytes remaining until the next occupied slot`.

Pointers may locate patch **starts**, and in the one case above where the kits
start. Patch **length** comes exclusively from
the patch's own structure. A reader that violates this silently welds padding,
or a phantom 806-byte wave kit, onto the end of an extracted payload — and the
result still looks plausible, which is what makes it dangerous.

Two permanent regression tests cover this, in
[`tests/unit/test_kaa_bank.cpp`](../tests/unit/test_kaa_bank.cpp):

- `INVARIANT A: patch length never comes from the pointer delta` — builds a bank
  with a 96-byte gap and asserts the extracted payload is the structural length,
  not the pointer delta.
- `INVARIANT A: a stale ADD-kit pointer does not lengthen the patch` — builds a
  two-source PCM patch with a stale kit pointer and asserts the payload stays
  254 bytes.

Both would fail if pointer-delta sizing were reintroduced.

## KAA writing (stage E2c) — `Experimental`, off by default

`kaa::buildBank` (`src/formats/kaa/Writer.cpp`) builds a new bank from whole
patches; it never edits a bank in place.

| Rule | Evidence |
| --- | --- |
| Patches packed back to back from the base, in slot order, no gaps | the order of a Single bank SysEx dump, `Observed` on three captures (KK). Real KAA files are *not* always in slot order (`SFXLib.KAA`, a public bank) - whether the instrument cares is unknown |
| ADD-kit pointer `1+i` set exactly for additive source `i`, pointing at that source's kit | `VerifiedAgainstCorpus`: 6354 of 6360 additive sources agree; the other 6 point at kits that lie away from their header, in 4 slots of one bank (see [above](#kits-that-do-not-follow-their-patch-header)). 1 of 4992 PCM sources has a (stale) pointer set |
| Unused slot: all seven pointers zero | `Observed` (JG's writer; corpus) |
| End-of-data pointer = base + bytes used | `GoldenTested` reading rule |
| Data region after the end filled with zeros | **this writer's choice**; real banks hold leftover data there |
| Base address: `0x00344E70` unless the caller chooses | seen in the corpus; banks use different bases (`0x00344E70`, `0x00344E74`, `0x0032407C`), which suggests the instrument relocates - unconfirmed |
| At least one patch | an empty bank is reported to corrupt the instrument's memory (JG, OS 3.01 on a K5000R; Edisyn's "clear bank" keeps one patch) |
| Only `Valid` patches; at most 131 072 bytes | project rule; the data region is physical |

Every built bank is parsed by the reader and each slot compared byte for byte
before it is returned. JG's own writer sized patches from the kit-pointer count
and copied stale pointers of unused slots - both avoided here.

Corpus run: `tests/golden/test_formats_corpus.cpp` rebuilds every clean corpus
bank from its own patches and base, verifies it, and checks that each kit
pointer lands at the same distance from its patch as in the original.
**Result 2026-12-29:** 63 of 76 banks are clean; all 63 were rebuilt and
verified, with 0 kit pointers placed differently and 11 banks identical to the
original up to the end of their data. The bank with the displaced kits is one of
the 63: the builder puts them behind their header again. The other 13 are refused:
12 hold a wave kit that fails its checksum, and 1 holds an unsupported wave number.
Every patch checksum holds.

## Preservation

**`GoldenTested`.** Extraction is byte preservation, not serialization. Nothing
is normalized, recomputed, reordered or renamed; a patch with a wrong stored
checksum is extracted with that wrong checksum intact.

Against the corpus: 2210 extracted patches are byte-identical to a standalone
KA1 of the same name and size. 197 same-name/same-size pairs genuinely differ —
independent edits sharing a name, not extraction errors.

---

# Single SysEx

**`Observed` on third-party captures; `Experimental` here.** Three implementations
(ED, KK, KT/KS) agree, and the layout reproduces three captured K5000R bank
dumps exactly (KK test data: bank A 98 patches, D 40, E 51). That check was made
by the research pass on 2026-12-18 with a throw-away script; the captures are
third-party data and are not committed, so nothing in this repository re-runs
it.

**Corpus run 2026-12-18: the layout holds for 20 of 34 bank dumps, not for all.**
All 42 corpus `.SYX` files come from one compilation of unverified origin. Each
is one whole message, 34 Single bank dumps (all bank A) and 8 Multi bank dumps;
there is no one-Single dump, and no bank D, E or F dump.

| Group | Dumps | Finding |
| --- | --- | --- |
| Follows the layout | 20 | 14 of them hold only `Valid` patches, and all 14 re-encode byte for byte |
| Leftover blocks | 13 | 31 whole 806-byte blocks in all that no tone-map bit or descriptor announces, one to four at a place |
| Unannounced patch | 1 | 85 patches for 84 tone-map bits: the bit of slot 128 is missing |

**Leftover blocks (corrected 2026-12-19).** The first reading of this run said
that the surplus lies between a patch's header and its kits, and that the *last*
kits are the live ones. That was wrong. Every patch is one unbroken run, and the
leftovers come *after* a patch. In most dumps they repeat the bytes behind them
exactly, header included: what remains when data moves up by whole kits and the
old copy is not cleared. Reading that stale header with the kits behind it
produced the earlier picture. Whether a K5000 or the tool that made the
compilation did this is unknown.

Because a leftover can look like a patch, 12 of the 13 dumps can be split in
several ways (2 to 13). In all of them the splits agree on the header of every
slot and differ only in the kits, and exactly one reading of such a slot has
intact kits. Independent evidence: 531 of their 545 patches exist byte for byte as
a KA1 or in a KAA bank. Checked by `tools/research/syx_bank_probe.py`, which
shares no code with the decoder.

How the decoder reads a dump that breaks the layout:

- A split must account for every byte, give exactly the announced number of
  patches, and every patch checksum must hold. At most 6 blocks may follow a patch.
- No split is preferred over another. A slot is read if all splits give the same
  patch, or if they give the same header and exactly one reading has intact kits.
  Counting damaged kits instead was tried and dropped: a damaged patch behind a
  leftover could lose to a wrong reading with fewer errors.
- Any other slot is left out and reported (`SysexPatchAmbiguous`); the rest of the
  dump is still read.
- Skipped blocks are reported (`SysexSurplusBlocks`) without a place, because the
  splits often differ there. Such a dump never reads as `Valid`; its patches keep
  their own state.
- Where no split fits at all, the dump is read as documented up to the first patch
  that cannot be read, and reported `Malformed`.

Result: all 1672 announced Singles are read (1643 `Valid`, 27 with a wrong
checksum on a kit, 2 with an unsupported wave number). The earlier decoder read
1365, 12 of them wrongly.

Tried on real patches: a copy of 1 to 4 blocks was put in front of every patch with
two or more ADD sources (except the first) in the 20 regular dumps, 2316 cases. No
wrong patch came back; in 49 cases the one slot was left out.

**Unannounced patch (explained 2026-12-29).** No patch is surplus in that dump; its
tone map lacks a bit. The corpus holds the same bank as a KAA, with slots 1 to 84
and 128 occupied. A dump built from that KAA equals this one in all 98426 bytes
but one: byte 18 of the tone map is `00` instead of `02`, the bit of slot 128. In
the other 33 dumps the tone map marks exactly the slots their KAA counterpart
occupies (`tools/research/syx_bank_probe.py`), but none of those banks uses slot 127
or 128. That the tool which made the dump never writes byte 18 is a `Hypothesis`:
one file cannot show it.

So the 84 announced patches of this dump are right, slot 84 included. The KAA shows
that, not the dump. An earlier version of this section said that slot 84 might hold
the wrong patch; that was wrong.

How the decoder reads such a dump:

- It assumes a missing bit: the last patch is the one without a slot. It reports
  that patch (`SysexUnannouncedPatch`) with its place and name and does not return
  it, because the dump does not name the slot.
- The dump alone does not prove the assumption. A right tone map and an extra patch
  in between would look the same, and the patches behind it would be one slot off.
  The dump therefore reads as `StructurallyAmbiguous`. No corpus dump is like that.
- It does so only if exactly one `Valid` patch follows and ends the dump, the header
  checksum of every announced patch holds, and the announced slots start at slot 1
  without a gap. With a gap, even a missing bit could shift the slots. Such a dump
  stays `Malformed`; if what is left over is an intact patch, the report names it.

| Message | Bytes |
| --- | --- |
| Header | `F0 40 cc ff 00 0A kk ...` - `40` Kawai, `cc` unit channel 0..15, `ff` function, `00` group, `0A` K5000, `kk` kind (`00` Single, `20` Multi, `10`/`11` K5000W drums) |
| One Single dump | `F0 40 cc 20 00 0A 00 BB NN <KA1 bytes> F7` - length = KA1 + 10; checksum at message offset 9, name at 49..56 |
| Single bank dump | `F0 40 cc 21 00 0A 00 BB <tone map 19> <KA1 images in slot order> F7` - no per-patch header, no padding, no bank checksum |
| Tone map | 19 bytes, 7 slots per byte, least significant bit first (`slot = 7·byte + bit`); byte 18 uses bits 0-1 only. No corpus dump has a bit set in byte 18, so its layout is not confirmed by a file |
| Requests | one Single `F0 40 cc 00 00 0A 00 BB NN F7`; bank `F0 40 cc 01 00 0A 00 BB 00 F7` (trailing `00` in ED and KK) |
| Bank byte `BB` | `00` A, `01` B (K5000W ROM/PCM), `02` D, `03` E, `04` F; there is no bank C |
| Write replies | `F0 40 cc rr 00 0A F7`: `40` complete, `41` error, `42` protected, `44` memory full, `45` no expansion - **`Hypothesis`**: KK and KS only, synthetic tests only |
| Identity | request `F0 7E cc 06 01 F7`; reply `F0 7E cc 06 02 40 00 00 0A ii vv rr ss ee F7`, `ii` 1 W / 2 S / 3 R, `ee` 1 = ME-1 - **`HardwareObserved`** 2026-12-30 on a K5000S with ME-1: `F0 7E 00 06 02 40 00 00 0A 02 04 00 04 01 F7`; W and R values still KK only |

The payload of a Single dump is exactly the KA1 bytes: no nibbling, no extra
checksum. Conversion KA1/KAA ↔ SysEx is therefore framing only.

Observed on a K5000S (2026-12-30, ESI M8U eX, WinMM): a one-Single request is
answered within a second; a bank request starts after 5-8 s and Bank A (105782
bytes) takes 34 s; a request on another unit channel gets no reply; a request
sent while the instrument is still sending or has just taken a bank gets no
reply either. One Single dump and a bank dump sent to it are each answered with
`F0 40 cc 40 00 0A F7`, and reading back gives the bytes that were sent. The
instrument sends Active Sensing (`FE`) every 270 ms. The bank request was
answered with and without the trailing `00`.

**Multis over MIDI** (`HardwareObserved`, K5000S, 2026-12-30): the one-Multi
request `F0 40 cc 00 00 0A 20 00 NN F7` is answered within 41 ms by
`F0 40 cc 20 00 0A 20 NN <103> F7` (112 bytes); the same request without the
`00` before the number gets no reply. The bank request
`F0 40 cc 01 00 0A 20 00 00 F7` is answered after 2.1 s by 6600 bytes; the
short form `F0 40 cc 01 00 0A 20 F7` gets no reply. After a request the
instrument does not answer, the next one went unanswered too, twice.

**Writing Multis over MIDI** (`HardwareObserved`, K5000S, 2026-12-31): a
one-Multi dump and a Multi bank dump sent to the instrument are each answered
with write complete (`F0 40 cc 40 00 0A F7`), the bank after 2.1 s on the wire.
The data of Multi 2 written under number 1 read back byte for byte from Multi
1; the original was then restored and the whole bank read back identical to
the first capture. The number in a one-Multi dump is not part of the Multi's
checksum.

**Slots 127 and 128 in a bank dump** (`HardwareObserved`, K5000S with ME-1,
2026-12-30, banks A, D, E and F):

- A dump the instrument **sends** never marks slots 127 and 128 in its tone map
  (the 19th byte is always `00`). If they hold patches, these follow the marked
  ones, 127 before 128. Bank D (126 marked, both last slots occupied) carries
  two patches more; Bank F holding only F128 marks nothing and carries one
  patch; after a patch was written to F127 it carried two, in that order.
- With **one** such patch the dump is the same whether it sits in 127 or 128:
  the instrument's own dump does not say which. A one-Single request does.
- A dump the instrument **receives** is read by the tone map, including the
  bits of slots 127 and 128: a dump marking only slot 127 put its patch there
  and emptied 128, and the other way round. A dump with an empty tone map and
  one patch is answered with "write complete" and changes nothing. So a dump of
  such a bank, sent back as it was received, loses the last slots; it has to be
  encoded again with the bits set, as `encodeSingleBlock` does.
- A slot that is really empty gives no reply to a one-Single request (seen on
  ten slots). A patch named `--------` is a stored patch, not an empty slot.
- An empty bank (E) answers a bank request with the 28 bytes of header, empty
  tone map and `F7`.
- One patch of Bank D has a wrong ADD wave kit checksum in the instrument
  itself, the same in the bank dump and in its own dump.

The decoder reads two patches behind the marked ones as slots 127 and 128
(`SysexLastSlotsUnmarked`, the dump stays `Valid`) and reports one alone as
before (`SysexUnannouncedPatch`).

How much a bank holds (not verified here): the owner's manual says there is no
fixed number of ADD patches in a Single bank and that "Memory Full" means
choosing another bank; a third-party K5000W note gives 137 ADD sources per
bank. Nothing in this application checks that number.

Behaviour (`Hypothesis`, ED): a request for an empty slot gets no reply; dumps
go to RAM only; making RAM permanent is a separate remote "backup" command
that acts on all patches. **This version sends no backup, reset, mode change or
parameter message.** A bank dump carrying a bad ADD-kit checksum was observed in
the captures (one patch), so the decoder reports it per patch rather than
rejecting the dump.

Contradictions recorded: ED's Multi request has an extra `00` before the number
that its Multi dump lacks (this version follows ED); ED never mentions write
replies, KK and KS do; ED says an overfull bank fails silently, KK/KS list a
memory-full reply; the GM bank is "C" in ED and "G" elsewhere; KS's Single
checksum code omits the common bytes and its Multi checksum lacks `& 0x7F`
(not followed).

Corpus run: `tests/golden/test_sysex_corpus.cpp` (header survey) and
`test_formats_corpus.cpp` (every dump decodes, follows the layout, and
re-encodes byte for byte; a dump with leftover blocks must be accounted for to
the last byte instead). For an unannounced patch it requires a KAA bank with the
same patches in the same slots and that patch in a later one.

# Multi SysEx

**`HardwareObserved`** (K5000S, 2026-12-30). One Multi `F0 40 cc 20 00 0A 20 NN <103> F7` (112 bytes, no
bank byte, NN 0..63); Multi bank `F0 40 cc 21 00 0A 20 <64 × 103> F7` (6600
bytes, no tone map). Three implementations agree.

Corpus run 2026-12-18: the bank dump is confirmed (`GoldenTested`). All 8 corpus
Multi bank dumps are exactly 6600 bytes, and all 512 Multis in them pass the KC1
checksum. The corpus has no one-Multi dump; that form was confirmed on a K5000S
(see "Multis over MIDI" above).

# KC1 / KCA — multi

**Parsing `GoldenTested` since 2026-12-18.** No public KC1 or KCA exists. Corpus run 2026-12-18:
all 13 KCA files are exactly 6592 bytes, all 832 Multis pass the checksum, and
no section refers outside the valid instrument range (3328 sections: A 2487,
B 133, D 73, GM 635). That settles the record size, the checksum rule
(`GoldenTested`) and supports the instrument number and its ranges; the other
fields stay a `Hypothesis`.

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 1 | checksum = `(sum(bytes 1..102) + 0xA5) & 0x7F` (KT, ED; ED calls it "unclear" - the corpus confirms it: 832 of 832, and 512 of 512 in SysEx) |
| 1..38 | 38 | effects - preserved, not interpreted |
| 39..46 | 8 | name, ASCII |
| 47 | 1 | volume |
| 48 | 1 | section mute bits, bit n = section n+1, 1 = active |
| 49..54 | 6 | effect controls - preserved |
| 55..102 | 4 × 12 | sections: instrument MSB, LSB, volume, pan, effect path, transpose, tune, zone low, zone high, velocity switch type and value, receive channel |

A KCA is 64 consecutive KC1 records, 6592 bytes, no header, no pointer table,
no bank checksum (KT/KS only). A section refers to a Single by a global
instrument number `(MSB << 7) | LSB`: 0-127 GM (K5000W), 128-255 B, 256-383 A,
384-511 D, 512-639 E, 640-767 F. **A Multi refers to a slot, not to a sound**:
moving a preset in a bank changes what a Multi plays. The Multis page shows
every section against the current workspace and the status bar says when a
change touches one.

Contradictions recorded: KT writes the effect-algorithm byte +1, ED 0-3; KT's
multi reader is off by one against its own writer; KS reads 10 of the 12 section
bytes. None is followed where they disagree with ED.

Not implemented: a Multi writer (no evidence beyond code), KRA (three public
files, 1824 bytes each, not 7-bit, no parser anywhere - pass-through only).

# Banks and the ME-1

| Fact | Evidence |
| --- | --- |
| K5000S/R single banks A and D; K5000W A, B (ROM/PCM) and GM | ED, KT, KS, KK |
| The optional ME-1 adds banks E and F on W, S and R | ED, KK (identity byte), forum archives |
| 128 slots and 131 072 bytes (`0x20000`) per bank, A/D/E/F alike | KAA layout (`GoldenTested`); a replacement board "ME-256k-16" = 256 KiB for two banks; no source gives a different limit |
| Without an ME-1, writing to E/F answers `45` (no expansion) | KK, KS (`Hypothesis`) |

The application does not decide by itself whether an ME-1 is installed: the user
says so, and only then are banks E and F shown. *Identify Instrument* on the
SysEx page reports the ME-1 byte of the identity reply, but how that reply is
read is a `Hypothesis` (one source), so it switches nothing. The PCM wave
numbers 341..511 seen in A/D/E/F patches match ED's statement that bank B uses
0-340.

---

# FAT12 / 1.44 MB IMG

**`Observed`.** Standard IBM-PC 1.44 MB layout: 512-byte sectors, 2 heads,
80 cylinders, 18 sectors/track, 2 FAT copies, 224 root directory entries,
1 sector/cluster. Total 2880 sectors = 1 474 560 bytes, matching all 15
reference images exactly.

The risk here is implementation correctness — 12-bit cluster packing, chain
traversal, keeping both FAT copies in sync — not format discovery. Generated
images will be cross-validated with an independent FAT tool (§31).

## Reader (stage E3a) — `GoldenTested`

`src/disk/fat12`, read-only. Implemented from the public FAT specification and
run against the 15 corpus images on 2026-12-18 (result below). The owner raised
the level to `GoldenTested` on that evidence.

| Rule | Source / evidence |
| --- | --- |
| BPB must say 512 B/sector, 1 sector/cluster, 1 reserved, 2 FATs, 224 root entries, 2880 sectors, 9 sectors/FAT, 18 sectors/track, 2 heads; otherwise the image is **not traversed** | FAT specification; no layout is guessed |
| Root directory at `0x2600`, data at `0x4200`, clusters 2..2848 | derived from the BPB above; unit-tested |
| 12-bit entries: even cluster = low byte + low nibble of the next, odd = high nibble + next byte | FAT specification; unit-tested at the bit level |
| `0x000` free, `0xFF7` bad, `0xFF8`–`0xFFF` end of chain | FAT specification |
| Missing `0x55AA` boot signature: reported, reading continues | some formatters omit it; the BPB already identifies the layout |
| FAT copies compared entry by entry over clusters 2..2848; a file whose chain differs between them is `StructurallyAmbiguous` and not extracted | project rule: no guessing which copy is right |
| A file is extracted only when its chain is loop-free, in range, owned by it alone, free of free/bad clusters, and exactly as long as its size needs | project rule (§5): never repair |
| Long-file-name entries ignored (8.3 names are used); deleted entries skipped; a `0x00` entry ends a directory across all its clusters; subdirectories followed to depth 8 | FAT specification |
| Every cluster is claimed by the first chain that reaches it; a chain stops at a cluster another file owns (cross-link, both marked). Work is bounded by the image size whatever its contents | project rule; tested with a crafted worst-case image |
| Files read from a directory that is itself faulty - even if that is found only later - are `StructurallyAmbiguous` | project rule: no guessing |

Corpus run: `tests/golden/test_image_corpus.cpp` reads every `.IMG` of the
private corpus, checks that every extractable file reads exactly its size,
parses banks and singles found inside, compares every file with what mtools
extracts and the free space with `mdir`, rebuilds every editable image and
compares names, attributes, times, entry bytes 12-19 and contents with the
original (and runs `fsck.fat` on the rebuild), saves each as a new file, and
checks that no file anywhere under the corpus root changed (path, size and
SHA-256). No writer is pointed at a corpus path and tools only see copies.
**Install mtools and dosfstools on the machine that runs it, and set
`K5000_REQUIRE_FAT_TOOLS=1`**: then a missing tool fails the run instead of
skipping the independent checks, which are the only ones that catch some
reader defects (a misread cluster in a non-bank file, a miscounted FAT).

**Result 2026-12-18** (Windows, and Linux with both tools required):

- All 15 images have the standard layout: 1113 entries, 1061 extractable files,
  25 of them fragmented. 13 images are `Valid`; 2 are `UnsupportedVariant`
  because the reader does not accept 16 of their names as 8.3 names.
- All 1061 files match mtools byte for byte, and so does the free space.
- 62 banks with 3463 occupied slots were read from inside images; 1020 files are
  identical to a loose corpus file.
- 6 images are editable, and all 6 rebuild without loss. The other 9 are refused
  for a documented reason: 7 for long file names, 2 for the invalid short names.
- `fsck.fat` calls 7 of the 15 originals clean. The 6 editable ones are not among
  them: their boot sector holds a label that the root directory lacks. The
  rebuild keeps the boot sector verbatim, so it keeps that defect. The test
  therefore requires the *same* `fsck.fat` verdict for rebuild and original
  instead of a clean one, and a clean one once the boot-sector label agrees
  with the root. A freshly created image is clean.

Cross-check: a unit test builds an image with **mtools** (`mformat`, `mcopy`,
`mdel`, `mmd`) - including a file fragmented by a deletion and a
subdirectory - and asserts that this reader returns every file byte for byte
and reports the same free space as `mdir`. It runs in Linux CI and skips where
mtools is absent.

## Writer (stage E3b) — `Experimental`, off by default

`src/disk/fat12/Writer.cpp`. An image is built from a model (boot sector,
volume label, root-directory files with their bytes), never patched.

| Rule | Source / evidence |
| --- | --- |
| Files laid out contiguously from cluster 2 in directory order; both FAT copies identical; FAT[0] = `0xFF0`, FAT[1] = `0xFFF` | FAT specification; checked by `fsck.fat` in the tests |
| Fresh boot sector: standard BPB, extended signature `0x29`, fixed volume id, label copied from the root (or `NO NAME`), `FAT12   `, a halt-only boot stub, `0x55AA` | modelled on mkfs.fat's 1.44 MB output; `fsck.fat` requires the two labels to agree |
| An edited image keeps the original boot sector verbatim; each file's name, every attribute bit but directory/volume, time and date, and entry bytes 12-19 (name-case flags, creation time and date, access date); and the volume label's whole entry and its place among the files | project rule: change only what the edit requires. A rename clears the name-case flags, since the new name is stored as given |
| Images with lost or bad clusters are not editable; deleted entries are dropped with a notice | a rebuild cannot keep them; dropping them silently is not allowed |
| 8.3 names: A–Z, 0–9 and ``!#$%&'()-@^_`{}~``; at most 8 + 3; letters upper-cased; device names refused; nothing else changed | DOS rules |
| An image is editable only when entirely `Valid`, flat, with a boot signature and no long names | otherwise rebuilding would lose information |
| Before anything is written, the built bytes are parsed by the reader and every file compared with the model; Save As rebuilds once more and must get the same bytes | project rule (§25) |

Not known from evidence: whether the K5000 or FlashFloppy object to a boot
sector or label written this way. This is the first item for the hardware
log.

Not known from evidence: how a Kawai K5000 itself formats a disk (label,
boot code, whether it writes the signature), and what FlashFloppy needs beyond
the size (FlashFloppy's source says a raw `.img` is recognised by size alone).
Both are checks for the corpus images and the hardware log.

---

# Stop conditions

Currently in force:

- **No KA1 writer beyond the name.** The name-only writer (stage E2b) is
  `GoldenTested` and still off by default; nothing else in a patch is written.
  `tests/unit/test_verification.cpp` asserts the level.
- **The KAA builder, the SysEx writers and the dump protocol are
  `Experimental`.** They follow observed files and third-party captures. The
  corpus tests ran on 2026-12-18. No built KAA has been loaded on a K5000; SysEx
  dumps were sent to one K5000S and read back identical. Each is off until
  enabled for the session.
- **No Multi writer, no KRA parser.** Only byte-exact slices and SysEx framing
  of existing Multi bytes.
- **The real MIDI port was used with one K5000S and one interface** (TAUREON
  MIDI Engine, WinMM, decision Q9; 2026-12-30 and 2026-12-31). Everything else
  about the protocol rests on a simulated instrument.
- **Nothing is `HardwareVerified`.** No generated file has been loaded on a real
  K5000S.

# Remaining open questions

**KA1**

- Meaning of common-data bytes other than `0x27`, `0x28`–`0x2F` and `0x33`.
- Internal layout of the 86-byte source descriptor beyond the wave kit number.
- Internal layout of the 806-byte ADD wave kit. Not needed for V1 — it is
  carried verbatim — but needed to validate rather than merely checksum it.
- Whether any byte other than the name and the checksum is meant to change
  with a rename. The writer copies every other byte (stage E2b); the corpus
  test reports how often the corpus itself shows a pure rename.
- Name character set and padding rule. Space padding is observed and is what
  the writer uses; whether `0x00` padding is accepted by the hardware is
  unknown. `0x7F` glyphs are preserved by every copy and export; a rename
  replaces the whole name, and the GUI says so when the old name holds one.
- The PCM wave kit numbering (observed range 341..511): ED says banks A/D/E/F
  use PCM waves from 341 up and bank B uses 0-340, which fits. Not needed for
  V1: only the `== 512` test matters.
- Are the KA1 files with trailing bytes text-mode copies (a `0D` inserted
  before each `0A`)? **Answered 2026-12-18:** yes for 19 of 21. They stay
  `Malformed` either way - nothing is repaired.
- ED's source control runs 2..6, and JG's size table has no one-source sizes;
  the parser accepts 1..6 as the corpus does.

**KAA**

- Is the base address stored explicitly anywhere, or is "smallest non-zero
  pointer" the rule the instrument itself uses?
- What occupies the gaps in a fragmented bank — stale data or defined padding?
  It must be preserved either way.
- Does the instrument require patches to be sorted by address? The published
  `WIZOO.KAA` listing and `SFXLib.KAA` show slots out of address order, which
  suggests not. The builder packs in slot order, which is address order too,
  so it holds either way; whether it accepts a *re-based* bank is the open
  point for the hardware log.
- Does anything mark a bank as "A" or "D", or is that purely the load
  destination?
