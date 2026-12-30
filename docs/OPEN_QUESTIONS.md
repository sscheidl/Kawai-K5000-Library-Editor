# Open questions and decisions

Decisions are binding once recorded here with a date. Reopening one is itself a
recorded decision, not a silent change.

---

## Q1 — V1 scope cut: does Multi move to V1.1?

**DECIDED 2026-08-23 — Multi stays a V1 goal, but is sequenced after the
Single/IMG core. No guessing if the format is still unclear.**

Consequence for the implementation order (amends specification §40):

```
project/toolchain → GUI prototype → KA1 → KAA → Bank A/D workspace
→ Single SysEx → FAT12 → IMG GUI → Deep Extract
→ KC1 → KCA → Multi workspace/references
→ integration → release hardening
```

Multi therefore comes after the Gotek workflow is working, not before it. The
"no guessing" clause is operative: if KC1/KCA research does not reach
`GoldenTested`, Multi write support does not ship — it stays at whatever
`VerificationLevel` the evidence supports, and the release notes say so. That is
a Version 1 limitation, not a reason to invent field meanings.

---

## Q2 — Reference files for `testdata/`

**DECIDED 2026-08-23 — Real commercial files are used as a private local golden
corpus and are never committed. Public tests run on synthetic and freely
redistributable fixtures.**

Implementation:

1. `testdata/` in the repository contains only self-generated fixtures and files
   whose redistribution is unambiguously permitted.
2. The external corpus lives outside the repository and is **read-only**. Its
   location is configured through the CMake cache variable
   `K5000_REFERENCE_CORPUS` or the equivalent environment variable — never
   hard-coded, never written to.
3. `testdata/REFERENCE_MANIFEST.csv` records relative path, size and SHA-256 for
   each corpus file, so a golden test can assert it is reading the file it
   expects without the file being present in the repository.
4. Golden tests that need the corpus **skip with an explanatory message** when it
   is absent. A clean public checkout passes.
5. `.gitignore` and CI guard against accidental commits of
   `.KA1/.KAA/.KC1/.KCA/.KRA/.SYX/.IMG` outside the permitted fixture set.

Corpus location in use:
`D:\Backup\Backup_System\Music Production\Audio Hardware\Kawai K5000S\Presets`
— **read-only, never modified or deleted by this project or its tests.**

---

## Q3 — Capacity model: warning or hard gate?

**DECIDED 2026-08-23 — Only verified limits are hard gates. Unconfirmed capacity
models produce warnings.**

| Capacity model level | Behaviour on "export as valid K5000 bank" |
| --- | --- |
| `GoldenTested` / `HardwareVerified` | Hard gate. Export refused; explicit, logged override required. |
| `Observed` / `Experimental` | Prominent warning with a written reason. Export allowed. |
| `Unsupported` | No capacity claim made; export allowed, no capacity statement in the log. |

Used/free budget is always displayed in the UI, and the capacity state is always
recorded in the export log regardless of level.

---

## Q4 — Verification flag per format

**DECIDED 2026-08-23 — `VerificationLevel` is anchored technically in the core,
tracked separately for Parsing, Writing and Conversion.**

```
Unsupported → Experimental → Observed → GoldenTested → HardwareVerified
```

| Level | Meaning |
| --- | --- |
| `Unsupported` | Not implemented, or understood too poorly to act on. No semantic claim. |
| `Experimental` | Implemented from a documented source; not yet reproduced against reference files. Off by default for writing. |
| `Observed` | Reproduced consistently across reference files, no documentary confirmation. |
| `GoldenTested` | Round-trip and golden-file tests pass against the reference corpus. |
| `HardwareVerified` | Confirmed on the real K5000S / Gotek and logged in `HARDWARE_ACCEPTANCE.md`. |

Rules:

- Each format module exposes a descriptor carrying the three axis levels plus an
  evidence reference. The axes move independently — parsing routinely leads
  writing, and conversion is gated by the weaker of its two endpoints.
- The GUI and the export log derive their wording from the descriptor. Nothing
  below `GoldenTested` is presented as plain "supported".
- **Write paths below `GoldenTested` are disabled unless explicitly enabled** by
  the user, and every such export is logged with its level.
- `k5000cli formats` prints the full table, so the reviewing agent can diff
  claimed support against actual test coverage in one command.
- A test asserts that every `GoldenTested` claim has a corresponding round-trip
  and golden test, and every `HardwareVerified` claim has a dated row in
  `HARDWARE_ACCEPTANCE.md`. The level cannot be raised without evidence.

---

## Q5 — Prototype contradicts the specification on Bank A/D layout

**DECIDED 2026-08-23 — The specification wins. Bank A and Bank D are shown
simultaneously from 1920 px; below that, and at Detailed card density, the view
falls back to a switchable single-bank workspace. Multi remains its own top-level
navigation destination.**

Background: specification §2 requires *"left: Library / imported presets, center:
Bank A and Bank D, right: Inspector"* with both banks visible at 1920×1080. The
approved prototype v3 (`prototype/gui/GUI_HANDOFF.md`) instead described a single
central workspace switching between Bank A / Bank D / Multi. The prototype's
switch is retained as the narrow-viewport and high-density fallback rather than
as the primary model.

Multi is **not** a third tab of the bank workspace — §2 lists `Multis` as its own
section of the main navigation.

Consequence: [`UI_SPEC.md`](UI_SPEC.md) is unblocked.

---

## Q6 — Test framework

**DECIDED 2026-08-23 — Catch2 v3 via CMake `FetchContent`, pinned to a fixed
release tag.**

Pinned to **v3.7.1**. Changing the pin is a deliberate, committed change, never
a floating branch — golden tests must not shift underneath a release because a
dependency moved.

`FetchContent` is declared with `FIND_PACKAGE_ARGS`, so a Catch2 already
installed on the machine is used instead of a download. `K5000_FETCH_CATCH2=OFF`
disables the download path entirely for offline builds; tests are then skipped
with an explanatory message rather than failing configuration.

Recorded in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). Catch2 is a test
dependency only and is not linked into the shipped application.

---

## Q7 — Repository visibility and license

**DECIDED 2026-08-23 — The repository is hosted privately on GitHub as
`Kawai-K5000-Library-Editor` and is licensed **MIT**.**

This supersedes the earlier provisional decision to ship no `LICENSE` at all.
The intent recorded with the change is that the project will be freely
available to everyone, and MIT is the licence that delivers that with the least
friction: any use, including commercial, in exchange for keeping the copyright
notice.

Consequences:

- Private hosting is an access decision, not a licensing one. The MIT grant is
  already in place, so making the repository public later needs no licence
  change and no history rewrite.
- Q2 stays in force regardless: the preset corpus is third-party, partly
  commercial, and is never committed. The MIT licence covers this project's
  source code only, which `LICENSE` states explicitly.
- Qt remains under the LGPL and is unaffected. See `THIRD_PARTY_NOTICES.md`.
- The copyright holder is recorded as `sscheidl`, taken from the git
  configuration. Replace it with a full legal name if the project is ever
  published or distributed in a context where that matters.

---

## Q8 — Scope and sequence amended by the owner's work order

**DECIDED 2026-12-17 by the repository owner, in
[issue 3](https://github.com/sscheidl/Kawai-K5000-Library-Editor/issues/3).
This reopens Q1's sequence and three exclusions of specification §22. It does
not loosen Q2, Q3 or Q4.**

What changes:

| Topic | Before | Now |
| --- | --- | --- |
| Direct MIDI / SysEx transfer | Reserved for Version 1.5 (§22, §23) | Part of Version 1, as stage E4. The device **codecs and protocol rules** are built and tested against a fake transport first; a real port adapter waits for a separate owner decision. No real MIDI port is enumerated, opened or written to in this work order. |
| ME-1 banks E and F | Out of scope (§22) | In scope for stages E2 and E4 **where evidenced**. Not every model has an ME-1, and a bank is not assumed to hold 128 fully usable slots. |
| K5000W bank B | Not addressed | Not promised. The target stays K5000S/R. |
| Sequence | Q1: `KA1 → KAA → workspace → Single SysEx → FAT12 → IMG → Deep Extract → KC1 → KCA → Multi → integration` | Five stages, each delivered as its own small pull request and reviewed before the next begins. |

The stages:

```
E0  revision audit and source inventory
E1  first usable offline patch library: import, list, search/sort, Bank A/D
    workspace with Undo/Redo, byte-identical KA1 export
E2  offline preset/bank management and format conversion: KA1/KAA writers,
    KC1/KCA, banks A/D/E/F, workspace persistence, batch import/export
E3  Gotek / FDD-emulator images: 1.44 MB FAT12 IMG open, extract, create, edit
E4  K5000 SysEx device protocol: codecs, fake transport, native <-> SysEx
E5  integration and hardening
```

What does **not** change:

- **Q1's "no guessing" clause.** A stage ships only what the evidence supports.
  If KC1/KCA or a SysEx variant does not reach `GoldenTested`, its write path
  stays disabled and the release notes say so.
- **Q4.** No write path below `GoldenTested` is enabled by default, and no level
  is raised without the code and tests behind it. Stage E1 adds no serializer:
  its KA1 export is a byte-exact copy and every writing level is still
  `Unsupported`.
- **Q2.** The reference corpus stays private and read-only; public CI runs on
  synthetic fixtures.
- **Q3.** Unverified capacity limits warn; only verified ones gate.
- Hardware claims. Nothing is `HardwareVerified` until a dated row exists in
  `HARDWARE_ACCEPTANCE.md`.

Where Q1's order and the stage order disagree — Multi (KC1/KCA) now comes in E2,
before the disk-image work of E3 — the stage order wins. Within a stage, a
format blocker means switching to an independent part and reporting it, not
guessing.

Still excluded from Version 1: a graphical additive/harmonic/formant editor,
cloud services, automatic categorization, audition.

---

## Q9 — The real MIDI port: TAUREON MIDI Engine, receiving and sending together

**DECIDED 2026-12-30 by the repository owner.** This is the "separate owner
decision" Q8 left open for the real port adapter.

- **Backend:** the owner's own TAUREON MIDI Engine (MIT), from the
  [TAUREON Synth Tool V4](https://github.com/sscheidl/TAUREON-Synth-Tool-V4)
  repository: its Qt-free core and its WinMM transport. It is fetched at
  configure time and pinned to one commit (`K5000_MIDI_ENGINE_REVISION` in
  `cmake/Dependencies.cmake`), because the engine promises no compatibility
  between revisions. RtMidi and a WinMM adapter of our own were the
  alternatives; neither was chosen.
- **Platform:** Windows only, because the engine has no transport for another
  system. A build elsewhere, or with `K5000_ENABLE_MIDI=OFF`, has no MIDI port
  and says so on the SysEx page; everything else is unchanged.
- **Scope:** receiving and sending are delivered together, not in two steps.

What does **not** change: Q4. Sending uses the `Experimental` SysEx encoders, so
it needs the per-session *Enable Bank and SysEx Writing* switch, and each send is
confirmed. Nothing about the port is `HardwareVerified`; the rows to fill are in
`HARDWARE_ACCEPTANCE.md`.
