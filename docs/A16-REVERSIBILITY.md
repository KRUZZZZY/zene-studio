# SPEC A16 - the reversibility contract of the agent surface (task #623)

**Status:** implemented and tested on `post-alpha/reversibility`, branched from the gate-clean
integrated tree `post-alpha/agent-surface-integration` @ `149068c06`.

**Extended (2026-09-13, lane `030/w11-undo-depth`, base `8effd96ae`):** the undo stack is now BOUNDED
(two caps, both reported) and its drags COALESCE (a run of the same command on the same target is one
step), with three new `control.*` commands and a per-command coalescing declaration in the table below.
See §10 and `docs/UNDO-BOUNDS.md` for the two decisions the extension makes.

This is the DESIGN + IMPLEMENTATION record. The measured baseline it starts from is
`docs/specs/A16-STATUS-MEASURED.md` (36 mutating commands exercised, 17 `reversible: true`); where
this table disagrees with that measurement, the row says so and section 2 argues it.

---

## 1. The classification table for EVERY registered command

One row per registered command. The table is DATA, split across three files by WHAT THE INVERSE IS
(`ControlReversibilityTable.cpp` = `true_inverse`, `ControlReversibilityTableSnapshot.cpp` =
`snapshot`, `ControlReversibilityTablePassive.cpp` = `irreversible` + `not_mutating`; the file split
exists because this fork's file-length ratchet measures a file as a unit). It is still ONE table:
`ReversibilityTable`'s constructor assembles the three blocks, so it can be reviewed as a table and so
an anti-drift test (`tests/src/core/ReversibilityContractTest.cpp`) can compare it against the
registry in both directions: every registered command has a row, and every row names a registered
command.

The wire names are `true_inverse`, `snapshot`, `irreversible` and `not_mutating`. This page is the
CONTRACT's argument; the table's SIZE is published in exactly one place - the `A16-HISTOGRAM` block in
`docs/RELEASE-NOTES-v0.3.0-alpha.md`, which the registered ctest re-checks against the live table on
every run (board card #677). The measurement below is the one this lane took of its own tree and is kept
as that record, not as the release's figure. **Re-measured on the
`030/w11-undo-depth` tree (2026-09-13, base `8effd96ae`): 111 commands are registered and the table has
111 rows, one per command** — 108 at the base plus the three this lane adds (`control.undo_depth`,
`control.set_undo_depth`, `control.set_undo_coalescing`, §10). The counts in the original version of
this paragraph (70/71) were measured before eight more command groups landed and are superseded; the
figures below are the ones this tree produces.

The three classes SPEC A16 names apply to the 64 rows that write something. The other 47 write nothing
— a read-only inspector, a refused handler, or `control.undo` itself — and are classed `not_mutating`,
because a command that changes no project state is not "reversible", it is *not a mutation*. Grouping
counts, per block as the tree ships it:

| class | rows |
|---|---|
| `true_inverse` | 54 |
| `snapshot` | 7 |
| `irreversible` | 3 |
| `not_mutating` | 47 (of which 3 are declared-mutating refusals and 2 are selection commands) |
| **total** | **111** |

(That is the 111-command measurement this section was written against. Q050-044 (2026-10-09) moved `project.open` and
`script.run` from `irreversible` to `snapshot`: the published current figure, which the contract test re-checks, is
the `A16-HISTOGRAM` block in `docs/RELEASE-NOTES-v0.3.0-alpha.md`, `snapshot` +2 and `irreversible` -2 there.)

### 1.1 `true_inverse` - a live checkpoint on the engine's own undo stack

Three flavours of ONE checkpoint, all unwound by `ProjectJournal::undo()` - the same call the GUI's
Edit->Undo (Ctrl+Z) makes:

* **plain** - one object's serialized XML (a Track, a Clip, an `AutomatableModel`, the `Song`);
* **composite** - several objects restored together in ONE pop, so a command that writes N objects
  still costs one Ctrl+Z (`track.set_solo`);
* **action** - a recorded inverse OPERATION, for a change with no live state to put back (a created
  or deleted Track/MixerChannel/AutomationTrack/Effect, a scalar in a subsystem the engine does not
  journal, a config value, a file revision).

| command | rev | reason | mechanism the engine provides | fallback |
|---|---|---|---|---|
| `audio.device_set` | yes | the preference is a scalar in the config file, not in the project | action checkpoint: the recorded undo step writes the previous device name back and saves the config file | - |
| `automation.add_point` | yes | the point lives on an AutomationClip, which is a JournallingObject - EXCEPT on the call that has to create the AutomationClip first | ProjectJournal (AutomationClip checkpoint); on the creating call, an action checkpoint that removes the automation track the command created, so the first point is one undoable step like every later one. DISAGREEMENT with A16-STATUS-MEASURED.md, which records the creating call as reversible:false | - |
| `automation.clear` | yes | the point list is the clip's own state | ProjectJournal (AutomationClip checkpoint) | - |
| `automation.remove_point` | yes | the point list is the clip's own state | ProjectJournal (AutomationClip checkpoint) | - |
| `clip.add` | yes | the clip is created inside a Track, and a Track checkpoint carries every clip it holds | ProjectJournal (Track checkpoint) | - |
| `clip.delete` | yes | same container: the clip list is part of the Track's serialized state | ProjectJournal (Track checkpoint) | - |
| `clip.duplicate` | yes | the duplicate is a second clip in the same Track | ProjectJournal (Track checkpoint) | - |
| `clip.move` | yes | position is a Clip property and the Clip is a JournallingObject | ProjectJournal (Clip checkpoint) | - |
| `clip.resize` | yes | length is a Clip property | ProjectJournal (Clip checkpoint) | - |
| `clip.set_mute` | yes | the muted flag is a BoolModel, i.e. a JournallingObject of its own (0.5.0 Q050-040: the song editor's clip mute dispatches this same command) | ProjectJournal (Clip mute BoolModel checkpoint) | - |
| `clip.split` | yes | the split rewrites the clip list of one Track | ProjectJournal (Track checkpoint) | - |
| `mixer.add_channel` | yes | a created MixerChannel has no before-state; the mixer is a JournallingObject but restoring its checkpoint would destroy and recreate every channel, and a MixerView holds those pointers - the same GUI-safety reason the TrackContainer checkpoints are commented out upstream. DISAGREEMENT with A16-STATUS-MEASURED.md, which records this as reversible:false | action checkpoint: the recorded undo step deletes the channel it created (Mixer::deleteChannel), through the same code path mixer.remove_channel uses; a fresh channel carries only defaults, so removing it restores the mixer exactly | - |
| `mixer.set_volume` | yes | the fader is a FloatModel, i.e. a JournallingObject | ProjectJournal (MixerChannel volume model checkpoint) | - |
| `mixer.set_pan` | yes | the channel pan is a FloatModel, i.e. a JournallingObject (a typed refusal until `MixerChannel::m_panModel` existed, 2026-09-29) | ProjectJournal (MixerChannel pan model checkpoint) | - |
| `note.add` | yes | the note list belongs to the MidiClip, which is a JournallingObject | ProjectJournal (Clip checkpoint) | - |
| `note.move` | yes | note position is part of the clip's saved note list | ProjectJournal (Clip checkpoint) | - |
| `note.remove` | yes | same clip-owned list | ProjectJournal (Clip checkpoint) | - |
| `note.resize` | yes | note length is part of the clip's saved note list | ProjectJournal (Clip checkpoint) | - |
| `note.velocity_set` | yes | note volume is part of the clip's saved note list | ProjectJournal (Clip checkpoint) | - |
| `plugin.bypass` | yes | the On/Off control is the Effect's enabled model | ProjectJournal (Effect enabled-model checkpoint) | - |
| `plugin.param_set` | yes | the parameter is an AutomatableModel, i.e. a JournallingObject | ProjectJournal (parameter model checkpoint) | - |
| `plugin.preset_load` | yes | same as plugin.state_load: the preset replaces the device's parameters and the previous settings are captured first | action checkpoint: the recorded undo step restores the captured state XML | - |
| `plugin.state_load` | yes | the load replaces the device's settings, and the device's PREVIOUS settings are captured in the transaction's before-state | action checkpoint: the recorded undo step restores the captured state XML through the same controlRestoreDeviceState path plugin.state_load itself uses | - |
| `project.restore_revision` | yes | a revision restore is a file write; before it runs, the file it replaces is rotated into the same bounded revision set | action checkpoint: the recorded undo step restores the revision the restore replaced | - |
| `settings.set` | yes | ConfigManager is not a JournallingObject, so there is no object checkpoint - but the previous value is a bounded scalar | action checkpoint: the recorded undo step writes the previous value back and saves the config file, exactly as the command does | - |
| `track.add` | yes | a created Track has no before-state to restore, so the inverse is the operation, not a snapshot. DISAGREEMENT with A16-STATUS-MEASURED.md, which records this as reversible:false (no checkpoint exists) | action checkpoint: the recorded undo step removes the created track through the product's own TrackContainerView::deleteTrackView path (the path whose checkpoint upstream left commented out); a fresh instrument track carries only defaults, so removing it restores the container exactly. The project-scoped next-id counter is monotonic and is NOT rewound: a re-add gets a fresh trk-<n>, which is the documented limit of this inverse | - |
| `track.remove` | yes | a deleted JournallingObject's journal id resolves to nullptr, so a checkpoint cannot bring it back. DISAGREEMENT with A16-STATUS-MEASURED.md, which records this as reversible:false | action checkpoint: the track's own XML (Track::saveState into a JournalData DataFile) is captured before the delete and the recorded undo step recreates it with Track::create(element, song) - the same call TrackContainer::loadSettings makes. The capture is bounded like the device-state snapshot (64 KiB) | - |
| `track.rename` | yes | the name is part of the Track's own serialized state | ProjectJournal (Track checkpoint) | - |
| `track.set_mute` | yes | the muted flag is a BoolModel, i.e. a JournallingObject of its own | ProjectJournal (Track mute BoolModel checkpoint) | - |
| `track.set_solo` | yes | the action is NOT one object: the solo flag rides the solo BoolModel and Track::toggleSolo (driven from the solo model's dataChanged) writes EVERY other track's mute. DISAGREEMENT with A16-STATUS-MEASURED.md, which records this as reversible:false ("partial: one checkpoint covers one object") | COMPOSITE checkpoint: every track of the song container is snapshotted as ONE checkpoint (ProjectJournal::addJournalCheckPoint(QVector)), so one control.undo and one Ctrl+Z restore the solo flag and every mute together. This is SPEC A16 deliverable 3 | - |
| `transport.seek` | yes | the play head is engine state, not project state, and is not a JournallingObject - so no object checkpoint exists for it | action checkpoint: the recorded undo step calls Song::setPlayPos with the tick the transaction's before-state holds | - |
| `transport.set_tempo` | yes | one scalar on the Song, which is a JournallingObject | ProjectJournal (Song checkpoint): Song::saveState carries the tempo | - |

### 1.2 `snapshot` - the inverse is a bounded recorded state, not a live object

`rev=no` means the recorded state is a MANUAL fallback: an undo attempt is refused, typed, and the
refusal names the fallback rather than pretending.

| command | rev | reason | mechanism the engine provides | fallback |
|---|---|---|---|---|
| `mixer.remove_channel` | no | the channel's full state is in the transaction's before-state, but there is no command that recreates a channel WITH state: mixer.add_channel always makes a default channel | bounded container snapshot: before-state holds the removed channel's name, gain, mute/solo, sends and effects, so the state is not lost - only the automatic replay is missing. DISAGREEMENT with A16-STATUS-MEASURED.md in one respect: the doc lists this command under "not exercised", so its class was unmeasured; this row is the measurement | recreate the channel with mixer.add_channel and re-apply name, gain, mute/solo and sends from before; the effects must be loaded again with plugin.load and their state XML re-applied |
| `project.open` | yes (per call) | loading a project replaces the whole session. A session with UNSAVED changes is captured whole first (Q050-044), so the open is one undo step; a session with none is already held by its file | snapshot: the displaced session is captured as the document a save would build (audio files by reference, never copied) before anything loads, bounded by the undo stack's byte budget (`control.set_undo_depth`). Over the budget the open is REFUSED (typed `refused`) before either project changes. One undo step restores the displaced session and its file name; redo opens the project again. Recorded PER CALL: a session with no unsaved changes, or a partial load, registers no step and reports `reversible: false` with the reason, and the record still names the displaced file and its hash | when `reversible` is false: reopen the file named in `before.previous_file`. The displaced session's own earlier undo steps are not carried back |
| `script.run` | yes (per call) | a Lua script mutates the engine through its own bindings, so the registry cannot know what it wrote. The project is therefore captured whole before the run (Q050-044) | snapshot: the project as it was before the script (audio files by reference), bounded by the undo stack's byte budget; over the budget the run is REFUSED before the script executes. Everything the script changed - including what it did through `zene.command` - is ONE undo step that restores the exact pre-script project; redo reapplies the run's result. The finer steps the script pushed (Lua `addCheckPoint`) are replaced by it. Recorded PER CALL: a script that changed nothing, or ran where no snapshot can be taken (a partial load), registers no step and reports `reversible: false` with the reason | when `reversible` is false: nothing changed, or the project is a partial load - save the project first. A script's effects OUTSIDE the project (files it writes, the console) are not undone |
| `plugin.load` | no | two branches: appending an EFFECT has an exact inverse (the instance is new and carries only defaults), but REPLACING an instrument does not - the replaced instrument and its parameter values are gone | the effect branch pushes an action checkpoint that unloads the device it created (plugin.load of an effect is therefore one undoable step). The instrument branch records the replaced plugin NAME only and is NOT reversible: replacing an instrument destroys its state | the instrument branch: reload the previous instrument by dev-<n> (the transaction's before.plugin names it); its parameter values are NOT restored, so treat an instrument replacement as destructive |
| `plugin.preset_save` | no | the command writes a file OUTSIDE the project; the replaced revision is recorded in before.previous_content (bounded) | file-level snapshot: the replaced revision is in before.previous_content | write before.previous_content back with plugin.preset_save, or delete the file when before.replaced was false |
| `plugin.state_save` | no | the command writes a file OUTSIDE the project; the project is untouched, and the file's previous revision is recorded in before.previous_content (bounded) | file-level snapshot: the replaced revision is in before.previous_content, bounded like every other state snapshot | write before.previous_content back with plugin.state_save, or delete the file when before.replaced was false |
| `project.save` | yes | the engine writes the project file in place and keeps no previous revision by default. DISAGREEMENT with A16-STATUS-MEASURED.md, which records this as reversible:false with no file-level inverse | file revision: before the write, the existing file is rotated into a named retention set (keep-3: <file>.rev0, .rev1, .rev2, each capped at 8 MiB, 24 MiB per project). The recorded inverse is the command project.restore_revision, which control.undo dispatches. File-level commands are deliberately NOT put on the GUI undo stack - see docs/A16-REVERSIBILITY.md - because a file is not project state | - |

### 1.3 `irreversible` - no inverse exists in this engine, by nature of the command

An undo attempt on one of these FAILS with the typed `irreversible` error, naming the command, its
class, the engine's own reason and the documented fallback. It never undoes an older command
instead.

| command | rev | reason | mechanism the engine provides | fallback |
|---|---|---|---|---|
| `plugin.unload` | no | the removed Effect's state XML is captured when it fits the snapshot cap, but recreating the instance would need plugin.load by catalogue id plus a state restore, and the instance id (fx-<n>) is position-derived - the inverse is not one operation the registry can run | none. before holds the device's state XML when it is at most 64 KiB, plus its plugin name and chain index; over-limit state has empty state_xml and state_truncated=true | only when state_truncated is false, write before.state_xml to a file, plugin.load the same dev-<n> onto the same target, then plugin.state_load that file. Over-limit state cannot be restored from this snapshot. The chain ORDER is not restored |
| `project.new` | no | a new project replaces the whole session, exactly as project.open does, and no snapshot of what it replaced is kept | none | save first, then reopen that file with project.open |
| `project.save_as_template` | no | it replaces the user's default template file and keeps no copy; the session is not modified | none | copy default.mpt aside first; `replaced` says whether one existed |
| `project.import` | no | the import filters add tracks with the journal paused, so control.undo has no checkpoint | none | save before importing, or track.remove the added tracks (the reply counts them) |
| `project.save_version` | no | it writes a NEW file (the next free -NN version) and makes it the project's file; nothing is overwritten | none | the previous version is untouched on disk; delete the new file by hand |

### 1.4 `not_mutating` - nothing to reverse

Read-only inspectors, the three handlers that refuse every call (declared `mutating` but never
writing), the two selection commands, the undo/redo commands themselves, `control.quit`, the
transport run state, and `render.render` (an output artefact).

| command | rev | reason | mechanism the engine provides | fallback |
|---|---|---|---|---|
| `app.version` | no | reads the build identity | no write | - |
| `arrangement.get_state` | no | reads the model | no write | - |
| `audio.device_list` | no | reads the device table | no write | - |
| `automation.get_state` | no | reads the model | no write | - |
| `automation.mode_set` | no | declared mutating, but the handler REFUSES every call: this build has automation modes in the engine but no way to select or persist one (docs/KNOWN-LIMITATIONS.md) | no write happens, so no transaction is recorded | use automation.add_point to write a curve instead |
| `clip.select` | no | selection is control-surface view state: it is not serialized, the GUI keeps its own copy in QGraphicsItem state, and no engine checkpoint can hold it | nothing to inverse in the project. The registry records NO transaction for this command (mutating is false), so a select cannot block or shadow the undo of a real edit; the previous selection is reported in the result so a client can restore the view itself | - |
| `control.commands_list` | no | reads the registry | no write | - |
| `control.ping` | no | liveness probe | no write | - |
| `control.quit` | no | process lifecycle, not a project edit; the response reports whether unsaved changes were discarded so the caller is not surprised | no project state is written | - |
| `control.redo` | no | the inverse of the undo; it re-applies a step, it is not project state | the engine's ProjectJournal | - |
| `control.surface_report` | no | reads the menu/toolbar reflection | no write | - |
| `control.transactions` | no | reads the transaction record | no write | - |
| `control.undo` | no | it IS the inverse applier: it is the thing that reverses another command, so classifying it as a command to be reversed would recurse | the engine's ProjectJournal | - |
| `control.version` | no | reads the version strings | no write | - |
| `dsp.get_state` | no | reads the device chains | no write | - |
| `midi.device_list` | no | reads the MIDI client | no write | - |
| `midi.learn_toggle` | no | the armed flag is GUI/engine mode state (MidiLearn's own enabled flag), not project state: no model, no serialized field and no journal checkpoint is written, so the registry records no transaction | nothing to reverse: calling midi.learn_toggle again is the operation a client calls, and setArmed() keeps the Edit menu tick in step | - |
| `mixer.get_state` | no | reads the mixer | no write | - |
| `note.select` | no | same view state, per note | same: no transaction, the previous selection is reported in the result | - |
| `plugin.list` | no | reads the device catalogue | no write | - |
| `plugin.param_get` | no | reads a parameter | no write | - |
| `plugin.preset_list` | no | reads a preset directory | no write | - |
| `project.get_state` | no | reads the project state | no write | - |
| `render.render` | no | it writes an OUTPUT ARTEFACT; the session it renders is not modified (it serialises to a temp file and removes it) | the project is unchanged; the rendered file is an output, not project state, and overwriting it is the caller's decision | - |
| `roll.get_state` | no | reads the note list | no write | - |
| `script.list` | no | reads the scripts directory | no write | - |
| `settings.get` | no | reads one config value | no write | - |
| `track.get_state` | no | reads one track | no write | - |
| `track.list` | no | reads the track container | no write | - |
| `track.set_arm` | no | declared mutating, but the handler REFUSES every call: arm state lives on the prototype MultiTrackRecorder, not on lmms::Track | no write happens, so no transaction is recorded | none needed: the command is a typed refusal |
| `transport.get_state` | no | reads the transport | no write | - |
| `transport.play` | no | the transport run state is engine state, not project state, and the registry has never recorded a transaction for it | nothing to reverse: transport.stop is the operation a client calls, and it is available directly | - |
| `transport.stop` | no | same engine run state | nothing to reverse: transport.play is the operation | - |
| `project.export_midi` | no | it writes a MIDI file at the caller's path; the session is unchanged | no write | - |
| `transport.set_metronome` | no | monitoring state: the project file does not carry it | no write (set `previous` back) | - |
| `window.fullscreen` | no | interface state | no write | - |
| `window.detach_all` | no | interface state | no write (window.attach_all) | - |
| `window.attach_all` | no | interface state | no write (window.detach_all) | - |
| `window.settings` | no | it only shows the Settings dialog; its OK is settings.set's write | no write | - |
| `window.command_palette` | no | it shows the palette; what it runs is that action's or command's own write | no write | - |
| `window.screenshot` | no | it renders a window to a PNG at the caller's path | no write to the session | - |
| `app.about` | no | it shows the About dialog | no write | - |
| `app.online_help` | no | it hands the documentation URL to the desktop browser | no write | - |

---

## 2. Reconciliation with `A16-STATUS-MEASURED.md`, and where this disagrees

The measurement recorded 36 exercised mutating commands: 17 `reversible: true`, 19 `false`. This
table keeps the true half and moves 7 of the false half (plus the two selection commands) to
an honest inverse, or to a typed refusal with a named fallback. Every row that moved:

| command | measured baseline | this implementation |
|---|---|---|
| `automation.add_point` | true_inverse | measured: with A16-STATUS-MEASURED.md, which records the creating call as reversible:false | this table: **true_inverse**, reversible=yes |
| `mixer.add_channel` | true_inverse | measured: with A16-STATUS-MEASURED.md, which records this as reversible:false | this table: **true_inverse**, reversible=yes |
| `mixer.remove_channel` | snapshot | measured: with A16-STATUS-MEASURED.md in one respect: the doc lists this command under "not exercised", so its class was unmeasured; this row is the measurement | this table: **snapshot**, reversible=no |
| `project.save` | snapshot | measured: with A16-STATUS-MEASURED.md, which records this as reversible:false with no file-level inverse | this table: **snapshot**, reversible=yes |
| `track.add` | true_inverse | measured: with A16-STATUS-MEASURED.md, which records this as reversible:false (no checkpoint exists | this table: **true_inverse**, reversible=yes |
| `track.remove` | true_inverse | measured: with A16-STATUS-MEASURED.md, which records this as reversible:false | this table: **true_inverse**, reversible=yes |
| `track.set_solo` | true_inverse | measured: with A16-STATUS-MEASURED.md, which records this as reversible:false ("partial: one checkpoint covers one object" | this table: **true_inverse**, reversible=yes |

The classes the measurement listed as "what it would take to make each class reversible" map onto
this design as follows:

| measurement's class | this design's answer |
|---|---|
| no checkpoint exists (`track.add`, `track.remove`, `mixer.add_channel`, the first `automation.add_point`) | **implement the inverse as an operation**: an ACTION checkpoint on the engine's own stack. A created object carries only defaults (remove it); a deleted one is recreated from its own captured XML through `Track::create(element, song)`, the call `TrackContainer::loadSettings` makes. Upstream's commented-out `TrackContainer` checkpoint was NOT the answer: restoring a `TrackContainer` calls `clearAllTracks()` (src/core/TrackContainer.cpp:85-91), which invalidates every `TrackView` a GUI holds - a crash, not an undo. |
| partial: one checkpoint, many objects (`track.set_solo`) | **composite checkpoint**: every song track snapshotted as ONE step. |
| view state (`clip.select`, `note.select`) | the commands are **no longer `mutating`**: they record no transaction, so a select cannot shadow or block the undo of a real edit. The previous selection travels in the result instead. |
| not a `JournallingObject` (`transport.seek`, `settings.set`, `audio.device_set`) | action checkpoints: the scalar inverse is recorded and runs on undo. |
| file-level (`project.save`, `plugin.state_*`, `plugin.preset_*`) | `project.save` keeps a named, bounded revision set and its inverse is the command `project.restore_revision`, which `control.undo` dispatches. `plugin.state_load` / `plugin.preset_load` are action checkpoints (the device's previous XML is restored). `plugin.state_save` / `plugin.preset_save` stay **not reversible automatically**: they write a file outside the project; their previous revision is recorded (`before.previous_content`) and the fallback names how to put it back. |
| replacement / removal (`plugin.load`, `plugin.unload`) | split by branch. **Effect append** is an action step (unload the instance it created; it carries only defaults). **Instrument replacement** is NOT reversible (the replaced instrument's parameter values are gone) and says so. `plugin.unload` is **irreversible**, as the task requires. |
| out-of-band mutation (`script.run`) | **snapshot** (Q050-044): the whole project is captured before the run, bounded by the undo stack's byte budget, and everything the script changed is one undo step (`control.undo` / `control.redo`). It was `irreversible` until then, with Lua `addCheckPoint()` as the only fallback. |

---

## 3. The transaction record (deliverable 2)

One record per successful mutating command, built by the registry from the handler's
`__transaction` payload after the handler returns (on the UI thread - see section 7).

```
{ "command": "track.set_solo",
  "class": "true_inverse",      <- stamped from THE table, never from the handler
  "before": { ... },            <- the before-state snapshot
  "inverse": { "op": "...",     <- the inverse descriptor
               "applies": "journal" | "command",
               "args": { ... } },
  "reversible": true,           <- the CALL's verdict
  "mechanism": "...",           <- how it is reversed, or why it cannot be
  "bytes": 412,
  "commands": 200,              <- how many COMMANDS this one undo step covers
                                <-   (1 normally; a coalesced drag is one step)
  "step": 41 }                  <- the serial of the journal step it describes,
                                <-   0 when the inverse is a command
```

**Bounds, eviction, and what happens at the cap.**

| | value |
|---|---|
| record count cap | follows the journal's current step cap (`ProjectJournal::maxUndoStates()`, at most `MaxUndoStateLimit`); **100** (`control::MaxTransactionRecords`) only when no journal exists. A record naming a retained journal step is never evicted by the count |
| record byte cap | follows the journal's current byte budget (`ProjectJournal::maxUndoBytes()`, at most `MaxUndoByteLimit`); **16777216** (16 MiB) is the no-journal fallback and default journal budget (`ProjectJournal::DefaultMaxUndoBytes`). Retention is reconciled whenever `setMaxUndoStates()`/`setMaxUndoBytes()` changes the limits (cluster new-p8-80) |
| per-field caps inside `before` | 64 KiB for a device state XML (`ControlCommandsPlugin.cpp`), 64 KiB for a captured track XML (`MaxTrackSnapshotChars`) |
| eviction policy | **FIFO - oldest first, but only records whose non-zero step has left journal retention** (plus unanchored step-0 records). A record naming a retained step (undo or redo stack) is never evicted by the count or byte limits; the newest record (the one `control.undo` reads) is never the one dropped |
| at the cap | when live-step records exceed the byte policy, older records have their payloads reduced by the boundary allocator (before-state truncated first, inverse kept when it fits) instead of dropping the record; evictions, reductions and refusals are counted and reported, never hidden: `control.transactions` returns `count`, `retained_bytes`, `cap_records`, `cap_bytes`, `evicted`, `capped` and `refused` |
| **one record bigger than the whole cap** (cluster 5020) | the newest record cannot be evicted and the cap is on what is retained, so the record is **BOUNDED before it is retained** by one budget allocator: the command id and a CONSTANT explanation are the fixed cost (prose is never appended after the measurement - the round-3 finding), the inverse - the way back - is kept whole when it fits and replaced by a `state_not_retained` marker that says `applies: journal` when it does not, the before-state keeps what remains and, when that is less than it weighed, is **truncated** to a `state_truncated` marker carrying `requested_bytes`, the kept `retained_text` and `truncated_bytes`, and the mechanism text is cut to a constant allowance with `mechanism_truncated_bytes`. The record keeps its command, class, step serial and command count, so `control.undo` still finds the step; a record whose inverse WAS the way back stops being reported reversible, so undo refuses it typed instead of claiming an inverse it no longer holds. The record is re-measured after the allocation: `bytes` is what it costs, `retained_bytes` never exceeds `cap_bytes`, and a record that cannot be made to fit at all (only its own command id can do that) is **REFUSED** - not retained, and counted in `refused` |
| **one record per undo step** (0.3.0, task #623) | a COALESCED run of commands extends the record it started instead of appending one per call, and the count is readable per record as `commands`. `step` is the serial of the journal step the record describes: the stack's caps are SETTABLE (`control.set_undo_depth`), so a client that lowers them can make the stack evict a step the record list still holds, and `control.undo` REFUSES, typed, when `step` is older than the stack's oldest retained step instead of unwinding a later edit. The direction that must never happen - a record evicted while its step is still undoable - is prevented because retention follows the journal's current limits and the setter reconciles the record list. See `docs/UNDO-BOUNDS.md` §Decision 1 |

**Invariant enforced by the registry, not by convention:** the `class` is stamped from the table.
A handler may record LESS than its class allows (an instrument replacement inside `plugin.load` is
`reversible: false` although the command's class is `snapshot`), and may never record more: if a
handler claims an inverse for a command the contract calls `irreversible`, the claim is dropped and
the mechanism says so.

---

## 4. Aggregation: one agent command is ONE undoable step (deliverable 3)

Two mechanisms, and the SECOND one is the one that makes the rule general. Both are
`ProjectJournal` (the engine's own stack, which the GUI's Edit->Undo drives), so the agent and the
human share one history at one granularity.

**4.1 `ProjectJournal` gained two additive checkpoint flavours** (`include/ProjectJournal.h`):

* `addJournalCheckPoint(const QVector<JournallingObject*>&)` - one checkpoint, N objects, one pop;
* `addJournalAction(undo, redo)` - one checkpoint that runs an operation instead of restoring an
  object.

**4.2 And the registry MERGES the window a command produced into one step.**
`ProjectJournal::undoDepth()` marks the stack before a mutating handler runs;
`ProjectJournal::mergeCheckpointsFrom(mark)` merges everything it pushed into ONE checkpoint (for
each object, its EARLIEST capture wins - that is the pre-command state; every recorded action is
kept in push order).

This is not belt-and-braces, it is the load-bearing part, and it was found by measurement rather
than assumed: **`AutomatableModel::setValue()` pushes a checkpoint of its own on every
non-automated write** (`src/core/AutomatableModel.cpp:303`). So a command that writes N models
leaves N checkpoints - `track.set_solo` writes the solo flag and every other track's mute - and the
explicit checkpoint the handler takes is buried UNDER them. Before the merge, one `control.undo`
after `track.set_solo` restored exactly one track's mute and left the rest of the action in place:
the contract test failed with all three tracks still muted. The merge is what makes the rule hold
for a command the author of the command never thought about.

**The partial case, made honest.** `track.set_solo` writes the solo flag *and* every other track's
mute (`Track::toggleSolo`, driven from the solo model's `dataChanged` on a display; called directly
headless). With the merge, ONE `control.undo` (or one Ctrl+Z - the same call) restores the whole
action. The test asserts on **every** track's mute+solo, not on the one the command named, and
proves the action changed something before it proves the undo restored it - otherwise the test
would pass on a no-op.

**What redo does at a step with no reverse.** An action step whose inverse action is unknown (the
creating call of `automation.add_point`, which would have to rebuild an AutomationTrack) empties the
redo stack instead of leaving an older entry in place: a redo that replays the wrong step is worse
than no redo. The transaction's mechanism says so for the command in question.

**4.3 The one exception this rule has, and the reply that declares it (BUG-CTL-4, 2026-09-24).**
One `control.undo` unwinds one undo STEP, and a step is one command EXCEPT where the coalescing rule
(§10, `docs/UNDO-BOUNDS.md` Decision 2) merged a run: `plugin.param_set 0.5` → a NON-journaled
`dsp.get_state` → `plugin.param_set -0.16` inside the window is ONE step, so one `control.undo`
restores the value from BEFORE the first set and the second edit is not separately reversible. That is
the declared drag rule working - `UndoBoundsTest`'s 200-call drag is the same rule, and the window is
fixed at 400 ms by `control::UndoCoalesceWindowMs` and is settable (`control.set_undo_coalescing`;
`0` = per-call granularity). Read against the spec row it is measured by - SPEC §7 A16
(`research/ableton-gap/SPEC-zene-studio.md`): *"Every command is reversible. ... The registry records
a transaction per mutating command - before-state plus the inverse operation - so `control.undo` /
`control.redo` reverse it"* - the reconciliation is that "reverse it" is per undo STEP under the
declared window, per COMMAND at window 0 or whenever any other step-producing command intervenes, and
that the reply now says which of the two it was: `undone_commands` (1 normally, the merged count for a
coalesced span) beside `undone_command`. Before this fix the reply was the singular name and nothing
else, so an agent - and the QA sweep's undo-correctness check - read a two-edit span as a one-command
inversion. Proof: `tests/control-reversibility-transcript.py` section D asserts both windows.

**The one deliberate asymmetry.** File-level commands (`project.save`) are NOT on the GUI stack: a
file is not project state, and reverting the user's file behind their back on a Ctrl+Z would be a
surprise. Their inverse is a COMMAND (`project.restore_revision`, `inverse.applies: "command"`),
which `control.undo` dispatches. So `control.undo` after an agent save restores the previous file
revision, while a GUI Ctrl+Z after the same save behaves exactly as it did before this change
(nothing about the file). This is a decision, recorded here, not an oversight.

---

## 5. File-level reversibility (deliverable 4)

`ProjectRevisions.{h,cpp}`, policy **`keep-3`**, applied by `project.save` before it writes:

```
<file>.rev0   the revision the last save replaced
<file>.rev1   the one before that
<file>.rev2   the one before that
```

* **disk bound, two-sided:** one revision is never larger than **8 MiB**
  (`ProjectRevisionPolicy::MaxRevisionBytes`); the set for a project is therefore bounded by
  **3 x 8 MiB = 24 MiB**. A project file over the per-revision cap is NOT copied - a truncated
  project file is a corrupt revision, which is worse than none - and the result reports
  `revision_kept: false` with `revision_skipped` naming the cap.
* the rotation shifts `rev(n-1) -> rev(n)`, stores the file about to be replaced as `rev0`, and
  trims anything past the three slots.
* **the restore path is a command of the surface:** `project.restore_revision {path?, revision}`
  (revision 0-2). It rotates the live file in as the new `rev0` first, so a restore is itself
  recoverable, and it records an action checkpoint whose undo restores what it replaced.
* the recoverable set is **reported, not assumed**: `project.get_state` and both save/restore
  results carry `revisions: {policy, revisions[], count, retained_bytes, max_revision_bytes,
  max_total_bytes}`.
* **a first save has no inverse, and the reply says so (BUG-CTL-6, 2026-09-25).** The inverse is
  the revision the save REPLACED; on a save to a path that has no earlier revision there is
  nothing to replace, `rotateProjectRevision` keeps nothing, and no `rev0` exists. The reply
  therefore reports `revision_kept: false` with `revision_skipped` naming the first save, and the
  recorded transaction carries **no** `project.restore_revision` inverse and `reversible: false`,
  so `control.undo` refuses it typed (`irreversible`) instead of dispatching a
  `project.restore_revision {revision: 0}` that answers `not_found`. This is the contract's own
  allowance for a handler to record **less** than its class (`ControlRegistry::stampContract`); the
  `project.save` row stays snapshot/reversible because a save OVER an existing revisioned file does
  keep a revision and does offer the working inverse. Both cases are asserted by
  `tests/control-reversibility-transcript.py` (sections B and B2).
* `control.undo` after `project.save` dispatches `project.restore_revision` (see section 4).

---

## 6. Irreversible-by-nature commands and their honest fallbacks (deliverable 6)

`control.undo` reads the LAST transaction and:

1. if there is none, unwinds the engine journal (the historical behaviour);
2. if the last recorded command is **not reversible**, FAILS with
   `error.kind = "irreversible"` - a new member of the closed error set in `ControlRegistry.h` -
   whose message names the command, its class, the engine's own reason and the documented
   fallback. **The journal is not touched**, so an irreversible command can never make
   `control.undo` silently unwind an older one;
3. otherwise undoes it - by dispatching the recorded inverse command when the inverse is a command,
   else by unwinding the engine's `ProjectJournal`.

The irreversible commands that remain, and what an agent should do instead (`project.open` and `script.run` left
this list with Q050-044: they are `snapshot` rows now, reversible per call - see their rows in section 1.2):

| command | fallback |
|---|---|
| `plugin.unload` | only when `before.state_truncated` is false, write `before.state_xml` to a file, `plugin.load` the same `dev-<n>` onto the same target, then `plugin.state_load` that file. Over-limit state returns empty `state_xml` with `state_truncated: true` and cannot be restored from that snapshot. The chain ORDER is not restored. |

`plugin.state_save` / `plugin.preset_save` are ALSO refused an automatic undo (class `snapshot`,
`reversible: false`) - they write a file outside the project - and their fallback is to write
`before.previous_content` back with the same command.

---

## 7. Scope fences honoured

* **No audio-realtime change.** The transaction hook lives entirely in
  `ControlRegistry::invoke()` -> `runOnUiThread()`, i.e. the UI thread, and runs *after* the handler
  returns. The undo actions run from `ProjectJournal::undo()`, which the GUI drives from a menu slot
  (UI thread). Nothing in this change is reachable from the audio thread, and no path here allocates
  or locks in the audio callback. The audio engine's realtime paths are untouched.
* **No readiness/quit change (#626), no id change (#628), no shared vocabulary change.** The id
  grammar, `objectSchema` and the property helpers stay in `ControlVocabulary.{h,cpp}`; this change
  includes that header and adds no copy. The only `ControlRegistry.h` additions to the wire are the
  new error kind and the transaction record's `class`/`bytes` fields.
* `include/ProjectJournal.h` and `src/core/ProjectJournal.cpp` are UPSTREAM-INHERITED and are
  declared, with reasons, in `tests/upstream-modifications.txt`. The change is additive.

## 8. Honest limits (what this does NOT do)

1. **Undo depth is bounded, and the bound is DECLARED and READABLE** (task #623's second half; §10 and
   `docs/UNDO-BOUNDS.md`): a count cap (100 steps by default, `ProjectJournal::MAX_UNDO_STATES`) **and** a
   byte budget (16 MiB by default) over the serialised checkpoints, evicting oldest-first with the newest
   step never dropped. `control.undo_depth` reports both caps, the bytes retained and how many steps were
   evicted; `control.set_undo_depth` sets them. The records evict at the count cap of 100 as before, and a
   record whose journal step a bound has evicted makes `control.undo` REFUSE, typed, rather than unwind an
   older step. Neither the stack nor the record survives a restart.
2. **`track.remove`'s inverse is bounded at 64 KiB of track XML.** A larger track refuses the
   inverse (typed, with the reason) rather than keeping a truncated one - its before-state names
   what was removed and the fallback is a project revision.
3. **`track.add`'s inverse does not rewind the project id counter.** Re-adding a track assigns a
   fresh `trk-<n>`; the removed id is not reused. Recorded in the transaction's mechanism.
4. **`track.set_solo` does not restore `Track::mutedBeforeSolo`** - it is a transient C++ field, not
   part of the project file, and it is re-derived on the next solo action.
5. **A revision restore does not reload the session.** `project.restore_revision` rewrites the file;
   the in-memory session is untouched until `project.open`. Said so in the command's description.
6. **`plugin.unload` cannot be replayed by the registry** even though its state XML is captured
   (see section 6). The typed refusal is the honest form of that fact.
7. **`plugin.load` of an INSTRUMENT is destructive** (the replaced instrument's values are lost) and
   is recorded `reversible: false` even though the command's declared class is `snapshot`.
8. **`mixer.remove_channel`, `automation.mode_set`, `track.set_arm` and `mixer.set_pan` were NOT
   exercised by the measured baseline** (that doc lists them as "not exercised"); their rows here
   are this lane's measurement, and the two refusal rows record the measured refusal text.
9. **A merged step is only as good as the window it merges.** If a command spawns work that runs
   outside its handler (a queued slot, a worker thread) and that work pushes checkpoints later,
   those land ABOVE the merged step and cost a second undo. Nothing in the current surface does
   that - every handler mutates synchronously - but it is a property to keep, not a guarantee the
   engine can enforce.
10. **The merged step is not persisted** by default. Close the app and the undo history is gone, as
    it was before this change - unless the project opts into WF-033 (`docs/UNDO-HISTORY-PERSISTENCE.md`),
    which saves the newest steps as whole-project snapshots; a merged step is saved as ONE step.

## 9. Defects found while doing this (all measured, all fixed here)

1. **`Track::m_mutedBeforeSolo` was never initialised** and `saveTrack` writes it to the project
   file as an int. The SAME fresh track therefore saved as `mutedBeforeSolo=1` in one run and 48 in
   the next: `StableTrackIdsTest` failed intermittently (2 of 3 runs at one point) and the
   serializer's byte-determinism promise was broken. Fixed in `src/core/Track.cpp` (declared in
   `tests/upstream-modifications.txt`).
2. **`restoreProjectRevision` rotated the live file BEFORE reading the revision it was restoring**,
   so revision 0 after the rotation was the file the restore was meant to discard - the first
   version restored the wrong bytes. The contract test caught it (the byte comparison came back as
   the second save's content). Fixed by staging the revision out first.
3. **A captured track was being taken from the wrong element.** `DataFile`'s root is the project
   element, so `content().firstChildElement()` was `<head>`, not the `<track>`: the "restored" track
   was a phantom built from the head element. Fixed with an explicit snapshot root element.
4. **`control.undo` used to unwind an OLDER checkpoint when the last command had none of its own**,
   which is the pretending SPEC A16 forbids. It now refuses, typed, and the refusal names the
   fallback.

---

## 10. Bounded undo and coalescing (the second half of task #623) — added 2026-09-13

`docs/UNDO-BOUNDS.md` is the decision record; this section says what the contract table and the command
surface gained, so the two documents agree.

**Three new commands in `control.*`** (rows in §1, schemas and reversibility metadata as for every other
command):

| command | class | what it does |
|---|---|---|
| `control.undo_depth` | `not_mutating` | reads the depth, the two caps, the bytes retained, the eviction count and the coalescing rule in force |
| `control.set_undo_depth` | `snapshot` (reversible only when no steps are dropped) | sets the count cap and/or the byte budget; the previous caps are the before-state and the recorded inverse is the command itself (`applies: command`). When lowering a cap drops history (`dropped` reports how many), the record is irreversible and `control.undo` refuses it because the evicted steps cannot be restored |
| `control.set_undo_coalescing` | `not_mutating` | sets the window a same-command-same-target run is grouped in; `0` disables grouping, which reproduces the pre-0.3.0 behaviour exactly |

**One new column in the table below, as DATA:** `RC(id, cls, rev, reason, mechanism, fallback, target)`
declares that a run of that command on the named target argument(s) is ONE undo step. Five rows use it —
`clip.move` (`clip`), `clip.resize` (`clip`), `mixer.set_volume` (`channel`), `plugin.param_set`
(`target,plugin,name,index`), `rack.macro_set` (`channel,macro`) — and every one of them is
`true_inverse`, because a step can only be merged into another step when both restore live state.
`ReversibilityContractTest::coalescingIsDeclaredOnlyForCommandsWithALiveCheckpoint` asserts both the
class and that the declaration is reachable through `control.undo_depth`.

**Three behaviours the contract now states rather than implies.** (1) A coalesced run is ONE record, with
the count in `control.transactions`' new per-record `commands` field: `before` and `inverse` still
describe the state before the gesture and still revert the whole of it. (2) `control.undo` on a record
whose journal step a bound has evicted FAILS with the typed `irreversible` error naming the caps —
the same "never pretend" rule as §6, now also covering the case the bound itself creates. (3) The undo
reply carries that count too: `undone_commands` beside `undone_command` (§4.3), because a merged step
answered with the singular name alone reads as a one-command inversion.

**What did NOT change.** The inverses of existing commands are unchanged: a merged step keeps the
EARLIEST capture of each object, which is the pre-gesture state, so one `control.undo` (or one Ctrl+Z,
the same stack and the same call) still returns the object to where the gesture started. The GUI's own
gestures were already one step each (a checkpoint at mouse-press, journalling off during the drag —
`ClipView`, `Fader`, `AutomatableSlider`), and nothing about that path changed.

---

> **2026-09-15 / 0.3.0 (recording engine surface, feature rows 14/16/64).** `track.set_arm` is no longer a
> refusal: it arms a REAL capture on the record route a song track's position maps to, and its row has moved
> out of the `not_mutating` refusal block into the new group file
> `src/core/ControlReversibilityTableRecording.cpp` as `snapshot` with a paired-command inverse
> (`track.set_arm` with `armed: false`). The refusal row quoted in the table above is that lane's
> measurement of the tree it described and is kept as written; the live table, the counts and the release
> notes carry the new class, and `ReversibilityContractTest`'s histogram and its documented-refusal list were
> updated in the same commit. The other three refusals (`mixer.set_pan`, `automation.mode_set`,
> `crash.upload_report`) are unchanged.

> **2026-10-20 (cluster new-p8-81-port-port, the recording arm verbs).** `track.set_arm` and
> `track.set_arm_many` have moved again: both rows are now `irreversible` with `reversible=false`, in the
> group file `src/core/ControlReversibilityTableRecording.cpp`. The reason is the same on both rows - the
> capture writes a take WAV (and a take journal) beside the recovery file, and that take stays on disk once
> the capture stops, outside the project state a checkpoint could restore. The recorded inverse the single
> arm used to carry (this command with `armed: false`) only STOPPED the capture and retired the journal: it
> left the take behind, so `control.undo` claimed to reverse an arming whose recorded state it could not
> restore. The arming now records no inverse at all, and `control.undo` refuses both commands with a typed
> `irreversible` error that names the command and its fallback (`track.set_arm` with `armed: false`, or
> `record.disarm_track`, stops the capture; the take is kept or deleted by hand at the path the reply
> names). The measurement above is that lane's record of the tree it described and is kept as written; the
> live table, the counts (`snapshot=40 irreversible=24`), the release notes and the command descriptions
> carry the current class, and `ReversibilityContractTest`'s histogram checks them on every run.
