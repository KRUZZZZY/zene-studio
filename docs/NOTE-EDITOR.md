# The note editor (0.5.0)

The reworked piano roll, and the content of the shell's **Note Editor** panel (`detail`): below
the arranger in the Arrange view, in the centre in the Edit view (`docs/UI-SHELL.md`). The
owner asked for it on 2026-10-02 ("rework the piano roll, I want it based kind of on Bitwig").
It borrows the interaction patterns and none of the assets.

## 1. Layout

```
[clip name] [draw select slice erase audition] [grid v] [Q] [fold scale] [fold used] [scale v] [ghosts] [fit]
          +-----------------------------------------------------------------------------+
          | 1        2        3   <- bars; the accent bar is the clip's loop region      |
  +-------+-----------------------------------------------------------------------------+-+
  | keys  | notes: rows (scale rows tinted), grid, ghost notes, notes coloured by       | |
  |       | velocity, the clip end marked in the accent, the playhead                   | |
  +-------+-----------------------------------------------------------------------------+-+
  | lane v| expression lane: one stem per note (velocity / pan / chance / timbre /       |
  |       | pressure / micro-pitch)                                                       |
  +-------+-----------------------------------------------------------------------------+
```

## 2. One implementation for the user and the agent

Every edit the editor makes is a registered command. The editor and an agent on the socket
therefore make the same call, leave the same transaction record and share one undo history
(SPEC A11):

| Gesture | Command |
|---|---|
| Draw a note (click, or drag for its length) | `note.add` |
| Move, transpose or resize a selection (either edge); nudge with the arrow keys; Alt+wheel velocity or nudge; mute stroke; the properties box | `note.edit`: one batch, one undo step |
| Delete (a right-drag, a Delete-tool stroke, the Delete key) | `note.remove_many`: one undo step |
| Slice (the Slice tool's line, or a right-drag from an empty row) | `note.slice`: one undo step |
| Copy, cut, paste, duplicate (Ctrl+C, Ctrl+X, Ctrl+V, Ctrl+B) | `note.copy` (no undo step: the clipboard is not project state), `note.cut`, `note.paste`, `note.duplicate` |
| Paint stroke | `note.add_many` |
| Select (click a note, Ctrl-click, Ctrl-drag, Ctrl+Shift to add, Ctrl+A, Escape) | `note.select` |
| Velocity, pan or chance lane | `note.edit` (one batch per stroke) |
| Timbre, pressure or micro-pitch lane | `note.expression_set` per note |
| Note-tools menu: MPE pitch ramp... (asks the bend at the note's end, writes a `{0:0, len:value}` pitch stream, keeps the other axes), Clear MPE expression streams | `note.expression_stream_set` per note (one undo step each; the clear skips notes with no stream) |
| Quantise | `groove.quantize` |
| Scale and root | `scale.set`, `scale.root_set` (read back with `scale.get_state`) |
| Drag the end of the loop region | `clip.resize` |
| Tool, grid, fold, lane, ghosts, zoom, fit, open a clip | `window.note_editor_set` (view state, not journalled); `window.get_state` reports the same object as `note_editor` |
| Step input: the header's Step input toggle, then a MIDI key or a computer key | `note.step_input`: one note (or chord) at the step cursor, the cursor advancing by the grid, one undo step each (§3a) |

`note.edit` is new in 0.5.0. Several notes' `position`, `key`, `length`, `velocity`, `pan`
and `probability` change as **one** edit, so a drag of a forty-note selection is one undo step,
not forty. Before 0.5.0 no command could set a note's key; `note.transpose` only moves a whole
scope by a fixed amount. The whole batch is validated first, and one bad entry refuses it and
changes nothing. The inverse is `note.edit` with each note's previous values, and one MidiClip
journal checkpoint covers the batch.

**Selection** is the notes' own flags (`Note::selected()`), which `note.select` now sets as
well as its index store (BUGS_FOUND 11.33): before 0.5.0 a selection made over the socket
never reached an editor, so an agent could not select what the user would then drag.

The editor repaints from the clip's own `dataChanged` signal. Every note command emits it, so
an agent's edit shows at once.

## 3. Tools and gestures: FL Studio's piano roll

The owner decided on 2026-10-03 that the editor follows FL Studio's piano roll
(`research/reviews/bughunt-2026-10-03/ux-research/FL-PIANO-ROLL-SPEC.md`). The tools take FL's
letters; **1** to **7** still pick them, in the order draw, select, slice, delete, play, paint, mute.

| Tool | Key | What it does |
|---|---|---|
| Draw (the default) | P | Add, move, resize and delete notes |
| Paint | B | Lay a note on every grid cell the drag crosses |
| Delete | D | Click or drag to delete notes (one undo step per stroke) |
| Mute | T | Click or drag to mute notes (the first note crossed decides mute or unmute) |
| Slice | C | Drag a line; every note it crosses is cut where it stands |
| Select | E | Click or drag a rectangle to select; drag a note to move it |
| Zoom to selection | Z | Fit the selected notes, or the whole clip when none is selected |
| Play | Y | Press a note or a row to hear it; drag to scrub |

With the Draw (and Select) tool:

- **Left click** on an empty row draws a note of the last note's length: the last one drawn,
  touched or resized. **Left drag** from an empty row draws it and sets its length.
- **Left drag** on a note moves it (the selection with it); on its right edge it resizes it;
  **Shift-drag on its left edge** resizes it from the start.
- **Right click or drag** deletes every note the pointer crosses, whatever the tool; a right
  drag that starts on an empty row is the slice tool for that stroke.
- **Double-click** a note to open its properties: key, start, length, velocity, pan, release
  velocity, Mod X and Mod Y (the note's MPE timbre and pressure), chance, slide, mute and the
  note's **recurrence** - the pass pattern's length and which passes play. OK writes the changes
  as one `note.edit`. A double-click that draws a note does not open it.
- **Recurrence** (ED-133, `recur_length` / `recur_mask`) makes a note repeat predictably across
  the passes of a loop. *Recurrence (passes)* is the pattern's length; 0 means every pass, and
  a positive length with a mask of no ticked passes plays none. One box per pass ("1" is the
  first pass of the pattern) ticks the passes it plays: length 2 with pass 1 ticked plays passes
  0, 2, 4... and skips 1, 3, 5.... A pass is a **song transport loop wrap**, so seeking does not
  advance the pattern; a MIDI clip's own loop repeats the notes within a pass but does not
  advance the mask either. The boxes read the pair back from the note, and the length and mask
  travel together in one undo step (a new length cuts the mask to its pattern).
- **Ctrl**-click selects one note, Ctrl-drag a rectangle; **Ctrl+Shift** adds to the selection.
- While dragging, **Shift** locks the pitch and **Ctrl** the timing; **Alt** turns the snap off.
- **Alt+wheel** over a note changes its velocity by 5 (Ctrl+Alt by 1); **Shift+Alt+wheel**
  nudges it a grid step. The selection follows when the note is part of it. The wheel alone
  scrolls; Ctrl zooms, Shift scrolls sideways, Alt over an empty row changes the row height.
- The **middle button** drags the view both ways; a middle-button vertical drag on the key
  column zooms the rows.
- **Ctrl+C, Ctrl+X, Ctrl+V, Ctrl+B** copy, cut, paste and duplicate the selection (the whole clip
  when nothing is selected); a paste lands where the notes were copied from, and a duplicate
  just after them; both leave the new notes selected. **Delete** removes the selection (the
  Notes > Edit > Delete entry follows the menu's scope instead, so with nothing selected it
  removes every note of the clip); the arrow keys move it by a grid cell or a semitone
  (Shift+Up / Shift+Down: an octave; Shift+Left / Shift+Right walk the notes and extend the
  selection). The Notes menu's Edit
  submenu has the same verbs. On macOS Ctrl reads as Command and Alt as Option.
- **New Note Length** (the Notes menu, or a right-click on the grid box) fixes the length a new
  note takes instead of the last note's.

## 3a. Step input

The header's **Step input** button (a toggle, `window.note_editor_set` `step_input`) enters notes one key at a
time, which is how a phrase is written when it cannot be played in time. Both entry sources go through
`note.step_input`:

- a **MIDI keyboard**: the clip track's `midiNoteOn` - the signal the classic roll's record pass listens to as
  well - received on a queued connection, so the note is written on the GUI thread like every other command;
- the **computer keys** the instrument window's piano plays: Z S X D C V G B H N J M (with `,` L `.` `;` `/`
  above them) and Q 2 W 3 E R 5 T 6 Y 7 U I O P (with 9 0 above them), mapped by the logical Qt key so the same
  letter plays the same pitch on every platform this build supports.

Each key puts one note - or a chord, when the command is given `keys` - at the clip's **step cursor** and moves
the cursor on by the editor's **grid**, with the note length the editor draws with (`new_length` when one is set,
else the last note drawn), the velocity it draws with, and the new notes selected. One step is one
`note.step_input` and **one undo step**; `control.undo` takes that step's notes back and leaves the cursor where it
was, because the cursor is edit state, not project state.

The cursor is per clip (`include/ControlStepInput.h`). Arming puts it at the playhead inside the clip, snapped to
the grid; `window.note_editor_set`'s `step_cursor` puts it anywhere, and `window.get_state.note_editor.step_cursor`
reads it back. It is not saved with the project, so an old project opens and renders exactly as before.

A step is written on the key's **note-on**, so nothing is pending afterwards: a key held across a transport stop
writes nothing more, disarming drops the track's connection, and a clip change (or a closed clip) drops it too - no
key pressed afterwards can write into a clip the editor no longer holds.

Two limits are deliberate. While Step input is on the piano keys win over the tool letters (P, B, D, T, C, E, Y
and 1..7 all play a note): the tools stay one click away, and turning the mode off gives the letters back. And the
on-screen key column still auditions without entering a step - it plays through the piano model, not through the
track's MIDI input - so only a MIDI keyboard and the computer keys enter notes. Live (transport-time) recording is
§3b.

## 3b. Recording

The **Record** button beside Step input (a toggle, `window.note_editor_set` `record`) records what you play into
the clip while the transport runs. Step input and Record are exclusive: arming one disarms the other, because a
step is written where the cursor is and a recorded note where the playhead is.

- A key **down** is one `note.record_on`: the note starts at the playhead inside the clip, snapped down to the
  editor's grid (`step`), in the velocity the editor draws with, and the editor follows the playhead so the note
  arrives as it is written.
- Its **up** is one `note.record_off`, which closes it where the playhead is then - the length you played, at
  least one grid step. A release with nothing open writes nothing.
- The whole take is **one undo step**: the first `note.record_on` of a take takes the clip's journal checkpoint and
  nothing later in the take adds another, so `control.undo` takes the phrase back in one go and `control.redo`
  puts it back.
- The take **ends** on the transport's stop (the command layer's own `Song::stopped` listener, so an agent's take
  ends the same way), when Record is disarmed, and with `note.record_end` - and an open `control.undo` or
  `control.redo` ends it first, so no checkpoint is unwound under a held key. A key still held at the stop keeps
  the one grid step it had already written.
- A clip change, a closed clip or the panel going away drops both MIDI connections (`dropRecord`), so a key still
  down writes nothing more and a later key reaches no editor.

Both MIDI edges arrive on queued connections - the emitter can be the MIDI input thread - and the commands that
write the note run on the GUI thread with every other command, so nothing here touches the audio thread.

Limits: no punch region, no loop-pass take lanes and no count-in of its own - those are the classic roll's (§7);
a key shorter than one grid step is recorded one grid step long; and Record is editor state, not saved with the
project.

## 4. Rows, scale and folding

- **Scale highlight:** rows in the scale context's scale (`scale.get_state`) are tinted, and the
  key column marks them with an accent bar. The tonic's rows read stronger than the other in-scale
  rows - a deeper tint in the grid, a wider bar on the key - so the root is findable at a glance.
- **Key names:** the key column names a key the track names (Notes > Key Names) at any row height,
  every key once the rows are 16 px or taller, and the C of each octave below that, so a short column
  does not become a wall of text. When no row shown whole would be named that way - a fold or a scroll
  position whose visible rows hold no C - the first row shown whole carries the name, so a pitch
  reference is always in view; a row clipped by an edge does not count, since its own label can fall
  outside the column (gui-1201).
- **Fold to scale:** shows only those keys. **Fold to used keys:** shows only the keys the clip
  plays. Folding hides rows, never notes. A fold with nothing to show, such as no scale set or an
  empty clip, shows every key instead and is reported as no fold - `window.get_state`'s
  `note_editor.fold` is `none` and the header's fold button is unchecked, since the fold did not
  take; ask again once there is something to show. A drag in a folded view moves by visible rows, so
  a move stays in the scale.
- **Ghost notes:** the other MIDI clips on the same track are drawn as outlines at their
  arrangement offset.

## 5. Expression lane

The lane shows one stem per visible note for the chosen value:

| Lane | Range | Notes |
|---|---|---|
| Velocity | 0 to 200 | the engine's note volume |
| Pan | -100 to 100 | |
| Chance | 0 to 100 % | play probability |
| Timbre | 0 to 127 | MPE CC74 |
| Pressure | 0 to 127 | MPE |
| Micro-pitch | ±4800 cents | drawn over ±200 |

Drag across stems to draw values. With a selection, only selected notes take the value, so a
ramp can be drawn over a chord.

**Controller lanes (ED-130).** Below the per-note values, the same chooser lists the clip's
controller curves - the curves it plays as MIDI: the five common ones first (mod wheel, breath,
volume, expression, sustain), then pitch bend, aftertouch and program change, then **every other
controller number from CC 0 to CC 127**, named where MIDI names it ("Cutoff (CC 74)"). Choosing
one shows its curve; a stroke writes it with one `clip.controllers_set`. A lane chosen by command
(`window.note_editor_set` with `controller_lane: "cc:<n>"`) shows in the chooser as well.

The playhead (the song position inside the clip, refreshed at 30 Hz while the song plays) is drawn
across the expression lane and the controller lane as well as the note area, as one line in the
same place (2026-10-07; `NoteEditor::showPlayhead`, `lanescale::paintPlayhead`;
`LaneReadoutTest::theLanesShowThePlayhead`). When the song stops it leaves all three together.

The brief also names a **gain** lane, but this engine has no per-note gain separate from
velocity, which is the note's volume. Adding one would mean a new note attribute, a new
project-format field and a change to the render path. That was not done; it is listed in §8.

## 5a. Articulations

An instrument track has an **articulation map**: named entries, each saying what to send just before a
note that asks for it - a **keyswitch** key (a sample library's key, held briefly and then let go), a
**program change**, and/or a **control change** (controller and value). A note names its articulation by the entry's
1-based number (`note.edit` `articulation`; the note editor's right-click Articulation menu).

- **Editor:** Track menu ▸ Articulations..., or the note editor's Articulation ▸ Edit Articulations....
  One row per entry: name, keyswitch, program, controller, value (0-127, blank for "not that"). New,
  Duplicate, Move Up/Down and Remove edit the list; typing in a cell edits it. Names are unique
  (not case-sensitive), at most 64 entries.
- **Same command as the agent:** every edit is one `track.articulations_set` (undo is one step), so the
  map the editor leaves is the map the command leaves (`ArticulationMapEditorTest`). Moving or removing an
  entry passes `from` - the old position of each new entry, 0 for a new one - and the notes follow their
  articulation: a note whose entry moved takes the new number, one whose entry was removed asks for none
  (the reply's `notes_remapped` counts them; undo restores map and notes together). Without `from` the
  notes keep their numbers.
- **Saved with the project** as the `articulations` attribute of the track element, only when the map is
  not empty; projects without a map are byte for byte as before.
- **Playback:** the note carries what its articulation sends (copied out of the map when the note is
  triggered, so the audio thread never reads the map), and its play handle sends it in the period the note
  actually starts in, at the note's own frame offset and just before its note-on: program change, control
  change, then the keyswitch key. A note that swing, the MIDI offset or the track's delay holds back brings
  its articulation with it. The keyswitch is a plain MIDI key to the instrument and the MIDI output (no note
  of its own, no play handle); it is let go a period later, or with the note if that ends first. Every layer
  that plays the note gets the same events on its own instrument; an instrument a layer zone leaves out of
  the note gets none. With the track's **arpeggiator** on, each arpeggio step is its own sounding note and
  sends the articulation just before its note-on, at the step's offset (the base note sends no note-on of
  its own); with **chord stacking** the note - or the arpeggio step - sends it once, before the chord's
  first key, and every stacked voice follows it. The path reuses the note's own handle: it adds no allocation, lock or Qt signal on the
  audio thread (`ArticulationPlaybackTest` counts allocations and reads the events, frame offsets and held
  keys an instrument is handed). Allocation the note's handle itself makes is outside this feature.
- **Not done:** per-articulation timing (a lead time before the note), and an articulation's own colour or
  note-head. A map is per track, not shared between tracks; copy it with `track.articulations` and
  `track.articulations_set`.

## 6. Performance

A frame draws only what is on screen:

- **Notes:** the visible ones are found by binary search over the position-sorted note list,
  starting one longest-note length to the left of the view.
- **Grid:** thins out as you zoom out.
- **Ghost clips:** those outside the view are skipped whole.

Zoom is continuous (Ctrl+wheel, anchored under the pointer) rather than stepped.
`PianoRollBenchmarkTest` measures this editor beside the classic piano roll at 1k, 5k, 10k
and 50k notes, at the default zoom and fully zoomed out.

Measured on the development box (2026-10-02, RelWithDebInfo, offscreen, 1600 × 900 window,
median of five frames, two runs):

| Notes in the clip | Note editor, default zoom (ms) | Note editor, widest zoom (ms) | Notes on screen at widest | Classic roll, default (ms) | Classic roll, 12.5 % (ms) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 000 | 2.9-3.3 | 4.0-4.3 | 1 000 | 4.4 | 13.1 |
| 5 000 | 2.8-3.2 | 8.4-9.0 | 5 000 | 4.2 | 13.4 |
| 10 000 | 2.8 | 9.2-9.4 | 6 259 | 4.3 | 13.6 |
| 50 000 | 2.7-2.8 | 9.2-9.3 | 6 259 | 4.5 | 13.5 |

- **At default zoom** the new editor's frame is about two thirds of the classic roll's, and
  it is flat in the clip's size. Notes off screen cost nothing.
- **With the same ~1 000 notes on screen**, it draws them in about 4 ms, where the classic roll
  takes 13 ms. The test asserts this comparison, which holds on any machine (new ≤ classic).
- **Zoomed out it reaches further:** 6 259 notes on screen, which the classic roll's 12.5 %
  floor cannot show, still fit a 60 fps frame (9.3 ms against 16.7 ms).
- **Two changes bought most of that** (measured, from 24 ms at 6 259 notes):
  - The velocity colour ramp is a 201-entry table instead of a mix per note.
  - The lane draws its dots only when the stems are far enough apart to tell them apart, and
    notes only a few pixels wide skip their edge band and label.

The +20 % regression gate stays opt-in per machine (`ZENE_BENCH_BASELINE`). The keys are
`ne:<n>` and `ne:<n>@widest` (`docs/PIANO-ROLL-BENCHMARK.md`).

## 7. The classic piano roll

The classic editor (`PianoRollWindow`) still exists, for what the new editor does not do yet: chord
stamping, detuning automation, and recording passes with a punch region, loop take lanes and a count-in (the new
editor records one take at the playhead, §3b). It opens
as a floating window from View ▸ Classic Piano Roll, and `window.toggle` accepts the name
`classic_piano_roll`. Opening a clip sets it in both editors.

## 8. Not done, stated

- **Not in the new editor yet:** chord stamping and detuning automation - step input (§3a) and live recording
  (§3b) are here. Use the classic piano roll (§7) for the rest.
- **Gain lane:** there is no separate per-note gain lane (§5).
- **Not measured:** clips of several thousand notes with the expression lane open; the lane
  uses the same visible range as the note area.
