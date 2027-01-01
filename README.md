# K5000 Librarian & Gotek Builder

Offline librarian, bank builder, format converter and Gotek/FlashFloppy disk-image
manager for the **Kawai K5000S / K5000R**.

![Preview of the K5000 Librarian and Gotek Builder](https://taureon-music.de/images/taureon/dev_lab/KAWAI_K5000_librarian.png)

> This is **not** a synthesizer parameter editor. Additive/harmonic editing is
> explicitly out of scope — see [`docs/MASTER_SPECIFICATION.md`](docs/MASTER_SPECIFICATION.md) §22.

**Status: a first usable offline patch library (stage E1).** The native Qt 6
desktop application imports KA1 files, KAA banks and whole folders read-only,
lists the presets with their provenance, searches and sorts them, arranges them
in a Bank A / Bank D workspace with Undo/Redo, and exports any preset as a
byte-identical KA1 to a new file.

Since stage E2a the session can be saved as a project (`.k5kproj`) and opened
again. A project stores references to the preset files, not the presets.
Since stage E3a 1.44 MB FAT12 disk images (`.IMG`, as used with a Gotek) can be
opened, checked, and their files copied out byte for byte. Since E3b images can
be created and edited and saved as new files - an experimental feature that is
off until switched on, and not yet tried on a Gotek.
Since E2b a preset can be renamed: a copy is written to a new KA1 in which only
the 8-character name and the checksum differ. This writer is `GoldenTested`
against the corpus but not tried on a K5000, so it is still off until switched
on for the session (Edit menu, or `k5000cli ka1-rename --experimental`), and a
damaged preset is never renamed.

Since the remaining stages (E2c-E5): banks E and F for an ME-1; SysEx files
imported into the Library; workspace banks saved as KAA or SysEx bank dumps and
single slots as SysEx; disk images built from the workspace banks; Multis (KCA,
KC1, SysEx) shown read-only with what each section plays; Deep Extract from an
image; and the K5000 dump protocol.
Each of these writers is `Experimental` and off until switched on for the session.

On Windows it also talks to the K5000 over MIDI (SysEx page): receive one Single
or a whole bank into a `.SYX` file and the Library, and send a workspace slot or
bank to the instrument's working memory, behind the same switch. Multis are
received and sent the same way. This was checked on one K5000S with ME-1
(`docs/HARDWARE_ACCEPTANCE.md`); nobody has listened to the result yet. The MIDI
port is the TAUREON MIDI Engine (decision Q9).

What it does **not** do yet: write or edit a Multi file, change any part of a
preset other than its name, or read KRA files. No file it wrote has been loaded
on a real K5000 from a disk or a Gotek.
Against the private corpus, 32 of the 33 golden tests pass; the last one needs
mtools and is skipped on Windows.
See [`docs/KNOWN_LIMITATIONS.md`](docs/KNOWN_LIMITATIONS.md).

Work proceeds in the stages fixed by [decision Q8](docs/OPEN_QUESTIONS.md),
each in its own small pull request:

```
E1 offline library  →  E2a projects  →  E3a/E3b disk images  →  E2b KA1 rename  →  E2c-E5 banks, Multis, SysEx, integration (this)
→  E3 Gotek / FAT12 disk images  →  E4 K5000 SysEx protocol  →  E5 integration
```

## What it will do (Version 1)

| Area | Scope |
| --- | --- |
| Single presets | KA1, KAA, K5000 Single SysEx — import, export, conversion |
| Multi presets | KC1, KCA, Multi SysEx where verified |
| Bank workspaces | Bank A and Bank D, 128 slots each, full editing + Undo/Redo |
| Mass import/export | Recursive directories, Explorer drag-and-drop, per-slot filenames |
| Disk images | 1.44 MB FAT12 `.IMG` create / open / edit / validate, Extract All, Deep Extract |
| Gotek | Build a ready-to-use FlashFloppy image from the current workspace |

The table is the target, not the current state. Direct MIDI/SysEx transfer was
pulled into Version 1 as stage E4 by decision Q8; preset audition stays reserved
for Version 1.5.

## Technology

- C++20, CMake ≥ 3.25
- Qt 6 Widgets (desktop GUI; not QML)
- MSVC / Windows 11 x64 as the primary target
- Core libraries build and test **without** Qt

See [`docs/TOOLCHAIN.md`](docs/TOOLCHAIN.md) for the verified local environment
and what still needs installing.

## Build

```bash
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
```

The application is `build/windows-msvc-debug/bin/Debug/K5000Librarian.exe`.
`ctest` also runs the GUI tests, on Qt's offscreen platform, so they need no
display.

Without a Qt 6 installation the GUI target is skipped automatically; core, CLI and
tests still build:

```bash
cmake --preset core-only
```

CI builds the application with MSVC in Debug and Release and attaches a portable
test folder (`K5000Librarian-windows-x64-test-build`) to each run. That folder is
a reviewer convenience, not a release.

## Repository layout

```
src/core/            diagnostics, verification levels, generic undo/redo stack
src/formats/         ka1/ kaa/ (read-only parsers); kc1/ kca/ sysex/ not started
src/disk/fat12/      FAT12 / 1.44 MB IMG reader and builder
src/library/         preset library, import, Bank A/D workspace, safe KA1 export
src/gui/             Qt 6 Widgets UI (no binary parsing code lives here)
src/cli/             k5000cli — diagnostic/test executable on the same core
src/app/             desktop application entry point
tests/               unit/ integration/ golden/
testdata/            reference material (see docs/TEST_MATRIX.md)
prototype/gui/       approved non-functional HTML/JS interaction reference
docs/                specification and working documentation
```

## Documentation

| Document | Purpose |
| --- | --- |
| [`docs/MASTER_SPECIFICATION.md`](docs/MASTER_SPECIFICATION.md) | The authoritative V1 specification |
| [`docs/OPEN_QUESTIONS.md`](docs/OPEN_QUESTIONS.md) | Decisions required before implementation |
| [`docs/TOOLCHAIN.md`](docs/TOOLCHAIN.md) | Verified build environment |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | Layering and module boundaries |
| [`docs/FORMAT_NOTES.md`](docs/FORMAT_NOTES.md) | Binary format research, verified vs. unverified |
| [`docs/UI_SPEC.md`](docs/UI_SPEC.md) | GUI specification (Phase B) |
| [`docs/TEST_MATRIX.md`](docs/TEST_MATRIX.md) | Coverage per format and operation |
| [`docs/KNOWN_LIMITATIONS.md`](docs/KNOWN_LIMITATIONS.md) | Honest limitations |
| [`docs/AUDIT_2026-09-12.md`](docs/AUDIT_2026-09-12.md) | Audit of the KA1/KAA subsystem |
| [`docs/STATUS_2026-12-17_E0.md`](docs/STATUS_2026-12-17_E0.md) | Stage E0: revision audit, reference sources, work packages |
| [`docs/HARDWARE_ACCEPTANCE.md`](docs/HARDWARE_ACCEPTANCE.md) | Real K5000S / Gotek test log |
| [`docs/THIRD_PARTY_NOTICES.md`](docs/THIRD_PARTY_NOTICES.md) | Dependencies and attribution |

## Core rule

Parsing and reserialization must never silently alter musical data. Imported files
are read-only source material. Unknown and reserved bytes are preserved, not
normalized. Malformed input is reported, never auto-repaired.

## License

**MIT** — see [`LICENSE`](LICENSE). Free for any use, including commercial, as
long as the copyright notice travels with it.

The licence covers this project's source code only. The Kawai K5000 preset
material used for testing is third-party content, is never committed, and is not
redistributed by this repository ([Q2](docs/OPEN_QUESTIONS.md)). Qt is used under
the LGPL — see [`docs/THIRD_PARTY_NOTICES.md`](docs/THIRD_PARTY_NOTICES.md).
