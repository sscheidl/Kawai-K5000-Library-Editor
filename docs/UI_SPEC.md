# UI specification (Phase B)

Layout question resolved by [`OPEN_QUESTIONS.md` Q5](OPEN_QUESTIONS.md)
(2026-08-23): the specification wins over the prototype where they disagreed.

The interaction model here is binding for implementation. Sections marked
*to be written* are still open, but nothing already stated may be changed
silently.

## Implementation status (stage E1, 2026-12-17)

What the application does today, against this document. Nothing below changes
the specification; it records how far the code has come.

| Item | Status |
| --- | --- |
| Visual direction (graphite, gold accent, standard desktop behaviour) | implemented, colours taken from `prototype/gui/styles.css` |
| Main navigation, five destinations | all five are enabled. In a build without a MIDI port the `SysEx` page says so and offers nothing |
| Singles: Library / Bank A + D / Inspector | implemented |
| Responsive rule (dual from 1920 px, single below or at Detailed) | implemented, with a View-menu override |
| Inactive bank as drop target in single-bank mode | hovering a drag over the `A` / `D` switch brings that bank forward |
| Card model and three densities, `Ctrl + Wheel` | implemented |
| Capacity on the bank header, warning when exceeded (Q3) | implemented as a warning; there is no export to gate |
| Format confidence wording from `VerificationLevel` (Q4) | Inspector and Help → Format Support read the descriptors |
| Keyboard | `Ctrl+N` `Ctrl+O` `Ctrl+S` `Ctrl+Shift+S` (project), `Ctrl+I` `Ctrl+Shift+I` (import), `Ctrl+E` `Ctrl+F` `Ctrl+C/X/V` `Ctrl+Z/Y/Shift+Z` `Ctrl+A` `Delete` `Esc`. `F2` renames the selected preset as a new KA1 (off until enabled). `Delete` clears bank slots, or removes Library entries when the Library has focus |
| Project files (E2a) | New / Open / Open Recent / Save / Save As; `*` in the title for unsaved work; Save / Discard / Cancel before anything is lost; a report listing presets that open as placeholders |
| Selection: Ctrl-click, Shift-click, lasso | provided by the views (extended selection, rubber band) |
| Mouse 4 / 5 navigation history | implemented: Back / Forward over the destinations visited, also `Alt+Left` / `Alt+Right` and the View menu. It changes no data |
| One command path for every entry point | implemented, see `ARCHITECTURE.md` |
| File-manager drop on the Library | implemented |
| File-manager drop on a bank | on a slot: imported, then placed in consecutive slots from there as one undoable step - whole or not at all, never over an occupied slot (the presets are then in the Library only). A file the Library already holds is placed from there. Between the cards: imported only |
| Dropping a KAA offers "open as bank / insert / add to Library" | implemented for one KAA dropped on a bank slot: *Open as Bank* puts every preset in the slot number it has in the file, *Insert* in consecutive slots from the drop slot, *Library Only* places nothing; Cancel imports nothing. A KAA dropped on the Library is added to the Library without a question |
| Drag-out to the file manager | Library rows and bank slots carry byte-exact KA1 copies (written to a temporary folder of the session when the drag starts; up to 128 presets per drag). Inside the application the internal payload wins. Dropped on the Disk Images page they are added to the image |
| File-manager drop on Multis and Disk Images | Multis: the files are opened like *File → Open Multis*. Disk Images: one `.img` is opened, anything else is added to the open image |
| Rename (E2b) | *Edit → Rename as New KA1...* (`F2`, Library context menu): one preset that reads as `Valid`; asks for a name (1-8 printable ASCII characters, asked again with the reason when refused) and a new file; writes a copy in which only the name and the checksum differ and adds it to the Library. Off until *Edit → Enable Experimental Preset Renaming* for the session |
| Disk Images workspace (E3a, E3b) | one image at a time: file table (name, bytes, clusters, fragmented, start, status), used/free space, diagnostics; Extract Selected / Extract All; New, Add Files (also by drop from the file manager), Replace, Rename, Remove, Save Image As (new file only, behind *Enable Experimental Image Writing*). The title shows unsaved changes or why an image is read-only |
| Multis workspace (E2d) | read-only table of opened KCA/KC1/SysEx Multis; each section shows what it plays in the current workspace, empty targets marked; File → Open Multis / Close Multis |
| Bank writing (E2c, E4) | Bank menu: Enable Experimental Bank and SysEx Writing (per session), Save Bank as KAA, Save Bank as SysEx, Export Slot as SysEx, SysEx Unit Channel; Disk menu: New Image from Workspace Banks, Extract All into the Library |
| Banks E/F (ME-1) | Bank menu: ME-1 Memory Expansion Installed; adds E/F switch buttons and Add to Bank E/F; dual layout shows the pair of the shown bank |
| Settings workspace | the per-session writing switches and the ME-1 switch (the same actions as the menu entries), card density, bank layout, SysEx unit channel. It stores nothing itself |
| SysEx (device) workspace | MIDI input and output, Connect, Identify Instrument; bank and slot address; Receive Single / Receive Bank / Wait for a Dump from the Panel (saved as a new `.SYX`, imported, optionally placed in the same slot - never over an occupied one); Send Slot / Send Bank (behind the SysEx writing switch, each confirmed); Cancel; a log. One exchange at a time, on a worker thread. Checked on a K5000S, except Wait for a Dump from the Panel |

Two terms the application keeps apart, because confusing them loses work:

- **View sorting** is the Library's column sort and its search field. It
  reorders a list. No slot changes and nothing is added to Undo.
- **Slot changes** happen only in a bank: place, move, copy, swap, clear, close
  gaps, and *Sort Slots by Name*, which renumbers presets, asks first, and can
  be undone. The bank grid itself is always in slot order; it has no view sort.

## Approved visual direction

From `prototype/gui/GUI_HANDOFF.md`:

- modern dark graphite UI, restrained gold accent
- no retro-LCD imitation, no 1990s dense-librarian aesthetic
- conventional Windows desktop application behaviour, not a bespoke shell

## Main navigation (specification §2)

Five top-level destinations:

`Singles` · `Multis` · `Disk Images` · `SysEx` · `Settings`

`Multis` is a **top-level destination**, not a third tab inside the Singles bank
workspace. The prototype grouped Bank A / Bank D / Multi into one switch; that
grouping does not survive Q5.

## Singles screen

### Layout (Q5)

Three columns:

| Region | Content |
| --- | --- |
| left | Library / imported presets |
| center | Bank A **and** Bank D |
| right | Inspector |

**Responsive rule.** The center column has two modes, chosen automatically and
overridable by the user:

| Condition | Center column |
| --- | --- |
| Viewport width ≥ 1920 px **and** density is Compact or Normal | **Dual-bank**: Bank A and Bank D side by side, both fully visible |
| Viewport width < 1920 px, **or** density is Detailed | **Single-bank**: one workspace with an `A` / `D` switch |

Dual-bank is the default at the target resolution of 1920 × 1080. The switch
from the prototype survives only as this fallback.

When the layout collapses to single-bank, the inactive bank remains a live drop
target via the `A` / `D` switch header, so cross-bank drag-and-drop does not
require a mode change first.

### Card model (specification §7)

Each slot card shows at minimum:

- slot identifier in `A001` / `D001` form
- preset name
- compact source information (originating file / container)
- compact size or capacity contribution where useful

Density levels, cycled with `Ctrl + Wheel`:

| Density | Intent |
| --- | --- |
| **Compact** | Maximum slots visible; identifier and name only |
| **Normal** | Default; identifier, name, source |
| **Detailed** | Adds size/capacity and validation state — forces single-bank layout |

Capacity state is displayed on the bank header at all densities, per
[Q3](OPEN_QUESTIONS.md): used/free budget always visible, and a warning banner
when an unverified capacity model is exceeded.

### Format confidence in the UI (Q4)

Wording is derived from the format module's `VerificationLevel`, never
hard-coded. Anything below `GoldenTested` is labelled experimental at the point
of action — in the export dialog and in the log, not only in an About box. Write
actions for formats below `GoldenTested` are disabled unless explicitly enabled
in Settings.

## Interaction (specification §13, §14)

### Keyboard

`Ctrl+C` `Ctrl+X` `Ctrl+V` `Ctrl+Z` `Ctrl+Y` `Ctrl+Shift+Z` `Ctrl+A` `Ctrl+O`
`Ctrl+S` `Ctrl+Shift+S` `Ctrl+F` `F2` `Delete` `Esc`

`Cut` is safe: pressing `Ctrl+X` never destroys the source. Removal happens only
as part of a successful paste/move transaction.

### Selection

Ctrl-click for discontinuous selection, Shift-click for ranges, lasso selection
by dragging on empty canvas.

### Mouse

| Input | Action |
| --- | --- |
| Wheel | Scroll |
| Shift + Wheel | Horizontal scroll where applicable |
| Ctrl + Wheel | Change card density |
| Mouse 4 / Mouse 5 | Navigation history Back / Forward |
| Middle button | Unassigned in V1 (reserved for audition in V1.5) |

Ordinary wheel movement never modifies stored data. No destructive action is
bound to an auxiliary mouse button.

### Command dispatch

Keyboard, context menu, toolbar and drag-and-drop dispatch the **same** command
objects. There is no second implementation for any entry point — see
[`ARCHITECTURE.md`](ARCHITECTURE.md). This is what makes Undo/Redo behave
identically regardless of how an action was triggered.

### Drag-and-drop

Windows Explorer drops are accepted by the Library, both bank workspaces, the
Multi workspace and the Disk Image workspace (specification §12). Dropping a KAA
offers explicit choices — open as bank, insert contained presets, add to Library
— rather than picking one silently. Occupied destinations are never silently
overwritten.

## Reference prototype

`prototype/gui/index.html` — open directly in a browser, no build step. It is
**interaction and design reference only**; its mock data handling must not be
ported into production code, and its single-workspace bank switch is superseded
by Q5.

## To be written

- Multi workspace layout and the dependency view
  (`Multi → Part/Zone → Bank/Slot → Single`)
- Disk Image workspace
- SysEx workspace
- Progress and cancellation presentation for long operations
- Error presentation (specification §35: source filename, detected format,
  offset, expected vs. actual — never raw exception text as the only diagnostic)
