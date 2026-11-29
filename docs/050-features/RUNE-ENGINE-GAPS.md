# Engine gaps found by the Rune UI lanes (2026-11-29)

The Rune front end (Q050-506..516 and Wave 1, lanes W1-W4) found engine behaviour that loses data, lies
about state, or keeps a UI from showing state it needs. This file records each fix as it landed on
`feat/050-rune-engine-gaps-fable`: what was wrong, what changed on the wire, and the test that proves it.
Every check named here is in `tests/control-rune-engine-gaps.py` (ctest `ControlRuneEngineGaps`, also run
in serve mode by `tests/serve-mode-suite.py`).

## 1. A recorded take survives undo, redo and save (Q050-514 gaps 2 and 3)

**Was:** `clip.add`, `clip.set_record true`, a recording, `clip.resize`, `control.undo` x3,
`control.redo` x3: the third redo answered `redone:false` (the resize was gone), the clip was left
ARMED, and `project.save` wrote no `<sampleclip>` for it although the session still held its frames.
A render (whose child loads a saved copy) left it out as well.

**Three defects, three fixes:**

- `Clip::saveState` wrote nothing while the clip's journalling switch was off - and a clip keeps that
  switch off for as long as it is armed to record (and during a GUI drag). So any save, render or
  track checkpoint taken while a clip was armed dropped the clip and whatever audio it held. A clip is
  now always written; the switch still withholds undo steps, never persistence.
- `ProjectJournal::undo()`/`redo()` replayed a step's recorded actions with journalling ON (object
  restores already ran with it off). An action that journals - re-arming a clip checkpoints its track -
  pushed a new step mid-redo, which emptied the redo stack. Replayed actions now run with journalling
  off (`ProjectJournal::replayAction`): replaying a step never records one.
- `clip.set_record`'s redo armed the clip again even when the recording it started had already landed.
  The take that ends an arming now marks the step (`SampleClip::setArmEndWitness`), and the redo leaves
  the clip as the recording left it: disarmed, holding the take (the track capture the arm journals
  already put the take back).

**Wire:** no new fields. `control.redo` answers `redone:true` for every step; `clip.set_record`'s
`record_before` after such a redo is `false`; the saved file has the clip with its `data`.

**Tests:** `take-undo-redo-save`, `take-render`, `armed-clip-saved` (red on `d8c929cbe0`, green after).
