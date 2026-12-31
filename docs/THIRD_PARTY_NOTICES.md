# Third-party notices

Per specification §1, every dependency beyond the pre-existing toolchain is
recorded here with its purpose and license.

## Runtime dependencies

| Component | Version | License | Purpose |
| --- | --- | --- | --- |
| Qt 6 (Core, Gui, Widgets) | >= 6.5 | LGPLv3 / commercial | Desktop GUI |
| [nlohmann/json](https://github.com/nlohmann/json) | 3.11.3 (pinned, SHA-256 checked) | MIT, Copyright (c) 2013-2022 Niels Lohmann | Reading and writing project files. Header-only, compiled into the library; its MIT notice must travel with binaries, which this file does. |

| [TAUREON MIDI Engine](https://github.com/sscheidl/TAUREON-Synth-Tool-V4) | commit `d96d252` (pinned) | MIT, Copyright (c) 2026 TAUREON | The MIDI port on Windows: the engine core and its WinMM transport, built from the TAUREON Synth Tool V4 sources and linked statically. Nothing else of that project is built or shipped. By the same owner as this project. Its licence text is in the Windows package as `LICENSE-TAUREON-MIDI-ENGINE.txt`. |

Qt is used under the LGPL. The application links Qt dynamically and ships the Qt
DLLs produced by `windeployqt`; Qt sources are not modified.

## Build and test dependencies

| Component | Version | License | Purpose |
| --- | --- | --- | --- |
| CMake | >= 3.25 | BSD-3-Clause | Build system |
| MSVC Build Tools 2022 | 17.14 | Microsoft | Compiler toolchain |
| Catch2 | v3.7.1 (pinned) | BSL-1.0 | Test framework (OPEN_QUESTIONS Q6). Fetched via CMake `FetchContent`, or used from a local install. Test-only — not linked into the shipped application. |
| Qt Test | same as Qt | LGPLv3 / commercial | GUI tests on the offscreen platform. Part of the Qt installation, not a separate download. Test-only. |
| `jurplel/install-qt-action` | v4 | MIT | CI only: installs Qt on the build runners. |
| GNU mtools | system package | GPL-3.0 | Test only: an independent FAT implementation that builds reference images for the FAT12 tests. Run as an external program, never linked or distributed. |
| dosfstools (`fsck.fat`) | system package | GPL-3.0 | Test only: checks images built by this project. Run as an external program, never linked or distributed. |

## Documentation sources

Format research draws on publicly available documentation and prior community
work, cited in [`FORMAT_NOTES.md`](FORMAT_NOTES.md) with the revision consulted:
the digitalsynth.net analysis of K5000 patch data files; Edisyn (Apache-2.0);
KnobKraft-orm's K5000 adaptation and its three captured bank dumps (AGPL-3.0);
k5ktools and KSynthLib (MIT); and Jens Groh's 1999 `kaatoka1` / `kaanalyz` tools
as archived in forum posts. They were read for facts about file and message
layouts, which were then re-implemented and tested here. **No third-party source
code, and none of the captured dumps, is copied into this repository**; the
tests use synthetic data built from the documented layouts.

## Vendored code

None. No third-party source code is copied into this repository. The TAUREON
MIDI Engine is downloaded at configure time at the commit pinned in
`cmake/Dependencies.cmake`.
nlohmann/json is downloaded at configure time from its release archive, whose
SHA-256 is pinned in `cmake/Dependencies.cmake`; an installed copy of 3.11 or
later is used instead when present.

- **Catch2** and **Qt** are consumed as external dependencies, not vendored.
  Catch2 is fetched at configure time; Qt is linked from a system installation.
- **`prototype/gui/`** is self-contained HTML, CSS and JavaScript, authored by
  the project owner with ChatGPT as the assisting tool, and confirmed as such.
  No third party holds rights in it. It loads no external library, contacts no
  remote host, and its only script tag points at its own `app.js`. It is
  interaction and design reference only and is not built into any shipped
  artefact.
- The K5000 format knowledge was derived from published documentation and from a
  reproduced `kaanalyz` output listing, then verified against files. The
  historical utilities' source code was **not** read and none of it is
  reproduced here. File formats are facts, not expression.

## Reference material

The Kawai K5000 preset corpus used for golden testing is third-party content —
partly commercial — held locally and **not redistributed** by this repository. See
[`OPEN_QUESTIONS.md` Q2](OPEN_QUESTIONS.md).

## This project's own license

**MIT**, per [`OPEN_QUESTIONS.md` Q7](OPEN_QUESTIONS.md) (2026-08-23). See
[`../LICENSE`](../LICENSE).

The grant covers this project's source code only. It does not extend to the Qt
libraries above, which stay under the LGPL, nor to the Kawai preset corpus,
which is third-party content held outside the repository.
