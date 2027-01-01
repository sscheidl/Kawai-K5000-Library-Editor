# Hardware acceptance log

Automated tests are necessary but not sufficient (specification §38). Every row
records an **actual observed result** on the real Kawai K5000S with the installed
Gotek/FlashFloppy. Nothing is marked passed on the basis of assumption.

## Environment

| Item | Value |
| --- | --- |
| Instrument | Kawai K5000S |
| Firmware version | _to record_ |
| Gotek firmware | FlashFloppy _version to record_ |
| Transfer medium | USB stick, _model to record_ |
| Application version | _to record per test session_ |

## Log

| Date | Item | Artefact | Expected | Observed | Result |
| --- | --- | --- | --- | --- | --- |
| 2026-12-30 | MIDI: identity | `k5000cli midi-identify`, ESI M8U eX, unit channel 1 | reply names model and ME-1 | `F0 7E 00 06 02 40 00 00 0A 02 04 00 04 01 F7` after 8 ms: K5000S, ME-1 installed; no reply on unit channel 5 | passed |
| 2026-12-30 | MIDI: receive one Single | `midi-get A 1` twice | the preset, same bytes each time | 2854 bytes in 0.92 s, `Valid`, both reads byte-identical; wrong unit channel: no reply | passed |
| 2026-12-30 | MIDI: receive a bank | `midi-get A all` | 100 presets, nothing lost | 105782 bytes in 33.8 s, 100 presets, all `Valid`, no data loss; three reads byte-identical. First bytes 5-8 s after the request, then 16 KiB pieces 5.2 s apart | passed (after raising the bank timeouts, see changelog) |
| 2026-12-30 | MIDI: send one Single | `midi-send`: A001 unchanged; then the data of A002 to A001; then A001 restored | instrument holds what was sent | each time reply `F0 40 00 40 00 0A F7` (write complete); read back byte-identical to what was sent; original restored and verified | passed |
| 2026-12-30 | MIDI: send a bank | `midi-send`: Bank A as received, unchanged | bank as before | 105782 bytes sent in 35.5 s without pacing, reply write complete; bank read back byte-identical. A bank request sent about 20 s later got no reply, the next one did | passed |
| 2026-12-30 | MIDI: the SysEx page itself | `k5000_gui_hardware_tests` (clicks the page's buttons, real ports) | every step as from the command line | connect; identify (K5000S, ME-1); A001 received, placed and read again identically; wrong unit channel: no reply; A001 sent, write complete, read back identical; Bank A received, 100 presets placed; Bank A sent **as this application encodes it**, write complete, read back byte-identical to what was received. 9 of 9 cases, 119 s | passed |
| 2026-12-30 | MIDI: Bank D | `midi-get D 1`, `D 10`, `D 127`, `D 128`, `D all` twice; `midi-send` D001 unchanged | Bank D answers like Bank A | D001: 1876 bytes in 0.6 s, sent back, write complete, read back identical. Bank D: 130852 bytes in 41.8 s, twice byte-identical; the tone map announces 126 patches, and 508 more bytes follow the last one. D127 and D128 each answer a one-Single request with 264 bytes (254 of patch data, named `--------`), which is the size of the surplus. D010 has a wrong ADD wave kit checksum in the instrument itself: the same in the bank dump and in its own dump | passed; the surplus and the checksum are properties of the instrument's data |
| 2026-12-30 | MIDI: empty slots, banks E and F | `midi-get` for F001, F126, F127, A127, A128, E001; `E all`, `F all` | an empty slot gives no reply | no reply on each of them; Bank E: 28 bytes, empty tone map; Bank F: empty tone map and one patch (F128) | passed |
| 2026-12-30 | MIDI: slots 127 and 128 | a patch written to F127; Bank F dumps holding one patch with the bit of slot 127, of slot 128, and with no bit; Bank D read with the new decoder | see `FORMAT_NOTES.md` | the instrument reads the bits and never sends them; an empty tone map is acknowledged and ignored; Bank D now reads as 128 presets. Bank F is as it was before the test (dump byte-identical) | passed |
| 2026-12-30 | MIDI: *Receive Bank* completes the last slot | `k5000_gui_hardware_tests` with `K5000_HW_LAST_SLOT_BANK=F` (Bank F holds only F128) | the patch is placed in F128 | the page asked for F127 and F128, saved the answer behind the bank dump and placed the patch in F128 | passed |
| 2026-12-30 | MIDI: Multis | `midi-raw` with both spellings of the requests; *Receive Multis* on the real page (`k5000_gui_hardware_tests`) | the bank of 64 Multis | one Multi: 112 bytes in 41 ms; bank: 6600 bytes in 2.1 s; the page saved it and listed 64 Multis. The spellings without the extra `00` get no reply | passed |
| 2026-12-31 | MIDI: sending Multis | `midi-get … M`, `midi-send` with one Multi and the bank, unchanged and with Multi 2's data under number 1; the Multis page (`k5000_gui_hardware_tests`) | the instrument's own 64 Multis | every write answered write complete; read back byte-identical; changed Multi read back as written; original restored and the bank verified identical to the first capture | passed |
| 2026-12-30 | MIDI: dump from the panel, sound check | — | — | not tested (nobody at the instrument) | open |

## Required items (specification §38)

**KA1** — generated KA1 loads successfully on the K5000S.

**KAA** — generated KAA loads successfully; verify names, slot order, several ADD
presets, and mixed ADD/PCM presets.

**Multi** — generated Multi data loads correctly and referenced Singles resolve
correctly.

**IMG / Gotek** — the generated image:

1. is recognized by FlashFloppy
2. can be selected on the installed Gotek
3. is readable by the K5000S
4. lists the expected files
5. loads the generated KAA successfully
6. loads the generated KCA successfully where applicable
7. can receive a save operation from the K5000
8. can subsequently be reopened by this application

Images built by stage E3b add these checks, in this order, with a copy of the
USB stick's contents kept first:

- an image made with *New Disk Image* + Add Files, holding one KAA, loads on
  the K5000S through FlashFloppy (items 1-5 above);
- an existing K5000 disk image, opened, one file added, saved as a new image:
  the K5000S still reads the original files from it;
- after the K5000S saves to such an image, this application reopens it
  without problems and the saved file extracts.

Until these rows exist, image writing stays `Experimental`.

Renamed singles from stage E2b add these checks:

- a KA1 renamed with this application (a short name, and a full 8-character
  name with punctuation) loads on the K5000S, shows the new name, and sounds
  the same as the original;
- the same preset placed in a bank, saved by the K5000S, reopened here: the
  name reads back and the patch checksum is valid;
- a name that the K5000's own panel cannot enter (for example `{`, `~` or
  lower case, if the panel lacks them): how the display shows it.

Until these rows exist, KA1 writing stays at `GoldenTested` and behind its switch.

Stages E2c-E4 add these checks (owner's go-ahead needed for each; keep a
backup of the instrument's banks first - a bank load replaces RAM):

- a bank built by *Save Bank as KAA* from presets of an existing bank loads on
  the K5000S through FlashFloppy, every slot sounds and is named as before;
- the same for a bank at a different base address than the original;
- a bank on E or F with an ME-1 fitted, and the error shown without one;
- a KCA from the corpus loads, and its Multis play the sections the Multis page
  predicts;
- over MIDI (SysEx page, decision Q9), in this order - receiving first, because
  it changes nothing in the instrument:
  - *Identify Instrument* answers, and names the model and the ME-1 correctly;
  - *Receive Single* for an occupied slot gives that preset; an empty slot gives
    "no reply"; a wrong unit channel gives "no reply";
  - *Receive Bank* gives every preset of the bank at its slot, without "MIDI
    data was lost" (if it does lose data, note the interface and the bank size);
  - *Wait for a Dump from the Panel* takes a dump started at the K5000;
  - after saving what the instrument holds: *Send Slot* reaches the working
    memory and sounds as in the file; *Send Bank* replaces the bank as described;
  - whether write replies (`0x40`...) are sent at all.

Until these rows exist, KAA, SysEx and Multi handling stays `Experimental`.
