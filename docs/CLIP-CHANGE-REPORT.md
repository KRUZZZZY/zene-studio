# What a structural clip edit changed — the `changes` report (Q050-520)

**Status:** implemented on `feat/050-Q050-520-fable` (Rune engine item E4). The rule in short form is the
class comment of `include/ControlChangeReport.h`; the code is `src/core/ControlChangeReport.cpp`; the
proof is `tests/control-change-report.py` (ctest `ControlChangeReport`, also run with
`ZENE_HARNESS_ENGINE_SERVE=1`).

## Why

Before this, `clip.move` answered `{clip, position}` and nothing else, although the arranger's modes can
make one move trim, split, delete or (with ripple) shift other clips, and `project_changed` events carried
only the request's arguments. A front end had to reread the track after every structural edit to learn
what happened to the neighbours.

## The shape

On success, every command in the declared set answers an ADDITIVE field (every field it answered before
is unchanged):

```json
"changes": {
  "created":  ["clip-31"],
  "removed":  ["clip-11"],
  "modified": ["clip-10", "clip-12"],
  "states":   {"clip-31": ["trk-9", 3292, 92, 96],
               "clip-10": ["trk-9", 3168, 192, 0],
               "clip-12": ["trk-9", 3072, 96, 0]},
  "tracks":   {"created": [], "removed": ["trk-9"]}
}
```

* `created` / `removed` / `modified` name arrangement clips by their stable `clip-<n>` id, sorted, each
  clip **exactly once**. A clip is *modified* when any of its four facts changed: track, position,
  length, start offset (the content window). A clip whose four facts are what they were is not named -
  even the command's own target, when the command did not move it.
* `states` maps every created and modified clip to `[track, position, length, start_offset]` (ticks), so
  a client applies the edit without rereading: drop `removed`, upsert `states`.
* `tracks` appears only when the set of tracks changed (an undo or redo of `track.add`, say); the clips of
  a removed track are in `removed`.

**The declared set** (`control::changes::reportingCommands()`): `clip.add`, `clip.move`, `clip.resize`,
`clip.trim`, `clip.split`, `clip.split_at`, `clip.delete`, `clip.duplicate`, `clip.import_file`,
`clip.join`, `clip.repeat`, `clip.consolidate`, `clip.slip`, `clip.time_scale`, `clip.speed`,
`clip.remove_silence`, `clip.crossfade`, `range.clear`, `range.crop`, `range.delete`, `range.duplicate`,
`range.insert_time`, `range.paste`, `range.split`, `range.consolidate`, `range.bounce`,
`arrangement.nudge`, and the three that unwind or replay a change: `control.undo`, `control.redo`,
`control.history_jump`. Each declares `changes` in its `resultSchema`; a command that had no result schema
(and so was never checked) gains an OPEN one that declares only this field.

## How it is built - one seam, not per command

The overlap and ripple rules are applied in more than one place (`clip.move`'s handler,
`arrangement::afterUserMove` for the canvas, `ControlCommandsClipArrange.cpp`'s ripple for delete and
duplicate, the `range.*` edits, a Track checkpoint's restore under undo). Instrumenting each would miss the
next one. Instead `ControlRegistry::runHandler` constructs a `control::changes::Recorder` before the
handler runs: for a command in the set that is not nested in a mutating command, it photographs every
arrangement clip (`id -> track, position, length, start offset`, via `enumerateClips()`) and every track
id; after the handler (and after the call's transaction record, which keeps the handler's own report) it
photographs again and inserts the difference into the reply, before the reply is held to its schema. The
same object is handed to `ControlEventHub::commandFinished`. So the report is complete by construction for
whatever code ran.

**Thread and cost.** Both photographs and the difference are built on the control (UI) thread inside the
registry dispatch, where handlers run; nothing is added to, allocated on or locked on the audio thread.
The cost is two walks of the arrangement's clips per reporting call: O(clips), measured negligible beside
the edit itself for the 200-clip ripple in the socket test.

**A nested call** in a mutating command is part of that command's change: only the outermost reports. A
call nested in a non-mutating wrapper (`arrangement.nudge` -> `clip.move`) reports for itself, as its own
event does.

## Dry runs

A preview (`dry_run: true`, e.g. `clip.delete`'s) carries **no** `changes` field: it changed nothing, and
the photographs cannot say what it would change. Computing the would-be effect means running the overlap
and ripple rules against a copy, which is not cheap in general; the field is absent rather than an empty
object that would read as "nothing would change".

## The event, and its bound

`project_changed` for a reporting command carries the same `changes` object. An event line is bounded at
16 KiB (`ControlEventHub::MaxEventLineBytes`). The fallback, applied in order and only while the line is
still too long (`control::changes::fitEvent`):

1. drop `args` (`args_omitted: true`) - the rule before this change;
2. drop `changes.states` (`changes.states_omitted: true`) - the ids remain, so a client knows exactly
   which clips to reread;
3. replace the report with counts (`changes_omitted: true`, `changes.counts: {created, removed, modified}`)
   - the client rereads.

**Measured:** a `clip.move` with ripple on a track of 200 clips (all 200 modified) produces a
`project_changed` line of **9,158 bytes** with every state carried (`tests/control-change-report.py` prints
it: `measure: ...`, the same figure in the application and in serve mode). That is about 44 bytes per
modified clip (an id in `modified` plus its state) over a fixed ~350 bytes, so - derived from that per-clip
size, not measured separately - states fit up to roughly 360 modified clips per event, the ids alone to
roughly 1,400, and past that the counts. The fallback order itself is proved at 1,000 clips by
`ClipMoveUndoTest::anOversizedEventFallsBackInOrder`. Replies are not bounded this way (the reply to a
request is the client's own answer), so a reply always carries the full report.

## Undo and redo

`control.undo`, `control.redo` and `control.history_jump` carry `changes` from the same mechanism: the
photograph before the journal moves and the one after. An undo of a run of moves whose fourth move deleted
a neighbour answers, e.g., `created: [the neighbour], modified: [the moved clip]` with their restored
states. A Track checkpoint's restore re-creates every clip of the track with its own id
(`docs/UNDO-BOUNDS.md`, "The id a re-load must give back"), so clips that come back exactly as they were
are, correctly, not named.

## Proof

`tests/control-change-report.py` keeps two client-side models of the arrangement - one fed only by reply
`changes`, the other (a second connection) only by event `changes` - through a scripted session (moves over
neighbours in trim mode including a delete and a split, crossfade and free overlap, ripple, split, delete
and its dry run, duplicate, undo, redo, a 200-clip ripple) and compares both with `clip.list` at every
checkpoint: zero differences, in the application and in serve mode (`zene --engine`).
