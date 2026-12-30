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
| — | — | — | — | — | not started |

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
