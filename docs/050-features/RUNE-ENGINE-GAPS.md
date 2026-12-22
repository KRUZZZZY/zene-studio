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

## 2. Save and undo tell the truth (Q050-512 gaps 1-3)

**Decision (maintainer, 2026-11-29): a save stays an undo step.** The Rune lane proposed taking saves off
the undo stack. That would reverse the A16 contract (`docs/A16-REVERSIBILITY.md`: a save over an existing
file is undone by dispatching `project.restore_revision`; the FIRST save to a path is `reversible:false`
with an empty inverse, which `AGENTS.md` lists as by design), which `ReversibilityUndoTest`,
`RevisionTimelineTest` and `control-reversibility-transcript.py` hold. The contract is kept; what was
wrong is that the surface around it did not tell the truth, and that is what changed:

- **`can_undo` is what `control.undo` would do.** `control.undo_depth` (and the `can_undo` of the
  `control.undo` / `control.redo` / `control.set_undo_depth` replies) said `true` after a first save while
  `control.undo` refused `irreversible`. The refusal rules now live in one function
  (`undoRefusal`, `src/core/ControlCommandsControl.cpp`) used by both. New, additive, on
  `control.undo_depth` and `control.set_undo_depth`: `journal_can_undo` (the journal's own answer - what
  the GUI's Ctrl+Z would unwind), and, only while `control.undo` would refuse, `undo_refused_by` (the
  command, e.g. `"project.save"`) and `undo_refusal` (the message it would answer).
- **Undoing a save marks the session modified.** The undo restores the previous file; the session keeps
  its newer state, so the file and the session differ. `project.restore_revision` (which the undo
  dispatches) now marks the session modified whenever it restores the session's own file.
- **The lost redo step was `track.add`'s redo**, not the save: the redo built a NEW track (new `trk-<n>`,
  new journal ids), so every later step recorded against the original - a rename, a mute - named a dead
  object and its redo was skipped. `track.add`'s undo now captures the track's document and the redo
  rebuilds that same track (same id, state and row, on the channel the add made). Measured with
  `track.add`, `track.rename`, undo x2, redo x2: the rename came back as `redone:true` with the old name.
- **`project.save {path:"b.txt"}`** wrote `b.txt.mmpz` but answered `file: b.txt, bytes: 0`, rotated
  revisions of a file it never wrote and set the session's file to `b.txt`. The handler now resolves the
  name the writer really uses first (`DataFile::nameWithExtension`: `.mmpz`, or `.mmp` with
  `app/nommpz`): `file` is the file written, `bytes` its size, and the new `requested_path` (present only
  when an extension was added) the name as given.

`project.restore_revision` / `revisions.*` remain the explicit route to any retained file revision.

**Tests:** `first-save-undo-truth`, `save-undo-modified`, `redo-after-track-add`, `save-extension`
(each red on `257fc420d1`, green after).

## 3. Arming never overwrites an existing take file silently (Q050-514 gap 1)

**Was:** `track.set_arm {file:<existing>}` truncated the file to a fresh WAV header (a 1,004-byte file
became 44 bytes) without a word.

**Now:** a `file` that already exists is refused (`kind: refused`, the message names the file) and the
file is not touched; the new argument `overwrite: true` replaces it. Without `file` the engine names a new
take file, as before. `record.arm_track` (arming a route by number) is unchanged and still overwrites:
several existing tests arm it onto a prepared file, and the Rune UI does not use it. Open item.

**Test:** `arm-keeps-file` (red on `00be65c523`'s parent binary, green after).

## 4. Every child the binary starts of itself inherits --config (Rune W5)

**Was:** d8c929cbe0 gave `render.render` and the render queue's child the instance's `-c <config>`, but
`render.stems` (`runCliStemExport`), `range.bounce` / bounce in place / freeze (`BounceInPlace`'s
`runCliRender` and `renderArguments`, also used by `BatchFreeze` and the queue's bounce), the bus freeze
(`MixerBusFreeze`) and `project.audible_diff`'s renderer (tools/mmpz-git) still started without it. In a
build tree such a child adopts the development config, whose working directory is the user's real one, and
writes its session markers there - out of a sandboxed engine.

**Now:** one helper, `startSelfChild()` / `selfChildArguments()` (`src/core/SelfProcess.h`), appends the
inherited `-c <file>` unless the arguments already name a config, and every self-start in the tree goes
through it. tools/mmpz-git appends `$MMPZ_GIT_RENDERER_ARGS` to its renderer command, and the engine sets
it to the inherited config when it names itself as the renderer.

**Test:** ctest `SelfExecConfigGate` scans `src/` and `plugins/` and fails on any use of
`QCoreApplication::applicationFilePath()` outside the helper (red on `bf5421df70`, where it names
every hand-written start); `SelfExecConfigGateSelfTest` proves the
scanner catches a hand-written start. Not run: a dynamic proof that a stem child read the sandbox config
(it would mean letting a child write into the real working directory).

## 5. Read-backs the UI could not show state without (Rune W2, W3, W4, Q050-515)

All additive; every name below is a new reply field.

| Read | New fields | Was |
|---|---|---|
| `clip.get_state`, `clip.list` (each row) | `locked` (the clip's own lock), `track_locked`, `loop_ticks` (a MIDI clip's content loop, 0 none), `loop_start_frame`, `loop_frames`, `loop_offset_frames` (an audio clip's loop in source frames, all 0 none) | only `project.locks` and `clip.set_loop`'s own reply |
| `track.get_state`, `track.list`, `arrangement.get_state` tracks, `track.add` / `track.remove` / role-replacement replies | `locked` | only `project.locks` |
| `mixer.get_state` channel `sends[]` | `pan` (`mixer.send_pan`), `enabled` (`mixer.send_enable`) | only `routing.matrix` / snapshots |
| `automation.get_state` points | `curve` (`clip`, `hold`, `linear`, `smooth`, `bend` - `automation.set_curve`'s names), `bend` | never reported |
| `note.list` rows | `slide` (`note.slide_set`), `lyric` (`note.lyrics`, `""` none) | never reported |
| `dsp.get_state` devices and instrument; `plugin.editor_open` / `editor_close` replies | `plugin_name`: the plug-in's own name (a hosted plug-in's key name, e.g. "LMMS CLAP Test Gain", where `display_name` / `name` say "CLAP"); devices also `delta` (`plugin.delta`'s switch) | wrapper name only; delta unreadable |
| `controller.surface_state` and the controller verbs' replies | `display_name` (the model's own name), `track` + `parameter` (its `plugin.param_set` address) when it has one | a `controller.map` target on an instrument was not found at all (`control: ""`): the lookup walked only the song's QObject tree; it now falls back to the journal's objects, so `control` carries the name too |
| fade shapes (`clip.set_fade`, `clip.crossfade`, `clip.get_state`, ...) | `fade_in_shape` / `fade_out_shape` / `shape` / `in_shape` / `out_shape` are schema enums (`linear`, `exponential`, `logarithmic`, `s_curve`, `equal_power`) | names only in description text |

`clipState()` itself (shared by `clip.add`, `clip.split` and many replies with fixed result schemas) is
unchanged; the lock and loop are added by `fullClipState()` (clip.get_state) and clip.list only.

Adapted assertion (additive key): `tests/control-plugin-editor-parent.py` "open without placement: reply
keys unchanged" now expects `plugin_name` beside the four keys it listed.

**Not done in this item:** parameter display text / unit / choice names (VST3/CLAP value-to-text) - see
the report.

**Tests:** `readback-locks-loops`, `readback-sends`, `readback-points`, `readback-notes`,
`readback-devices`, `readback-surface` (all red on `f8857491cb`, green after).

## 6. Honest declarations (Rune W1, W2, W3, W4, W6)

- **`requires: ["interface"]`.** A new requirement value beside `display`, `device` and `human`: the Qt
  main window. Every command whose handler answers `requires` without the main window (the GUI layer's
  `noInterface()` / `noArranger()` refusals and the two that spell the same message: 67 commands - every
  `window.*` view command, `app.about`, `app.help`, `shortcuts.*`, `task.show`, the arranger's
  `set_tool` / `zoom*` / `nudge` / `fit_tracks` / `scroll`, ...) now declares it in
  `control.commands_list`, and the registry refuses it up front in serve mode with the same message the
  handler gave (`command '<id>' requires an interface: this instance has no main window`). With a main
  window nothing changes. The list is one table (`src/core/ControlInterfaceRequirement.cpp`); the
  `serve-interface` check scans `src/gui` for those refusals and fails on an id missing from it.
- **Undoing a preference no longer marks the project modified.** `settings.set`, `audio.device_set` and the
  settings presets record their undo steps as session-only (`ProjectJournal::markTopStepSessionOnly`):
  their undo and redo leave the project's `modified` flag alone. A merge of steps is session-only only when
  every merged step is.
- **`mixer.channel_eq` refuses an out-of-range band** (`invalid_args`, from the schema: low / mid / high
  -18..18 dB, mid_freq 100..10000 Hz) instead of clamping it silently. Not on the by-design list.
- **`automation.mode_set` is one undo step.** It emitted `project_changed` but left no step, so a
  client's history and the engine's disagreed. The mode is still runtime state (not saved); a change is now
  an action step that sets the mode back (reversibility class `true_inverse`, was `irreversible`), and a
  request for the mode in force records nothing.

**By design, not changed:**
- `workflow.run` / `workflow.resume` are `mutating: false`: each step is a registry command that records
  (and undoes) as itself; the run itself writes nothing. `workflow.record_start` only starts listening
  (interface state) and `task.cancel` stops a background job (session state, the project is untouched),
  as their reversibility rows say.
- `crash.enable` / `crash.disable` leave no journal step on purpose: their inverse is the paired COMMAND
  (`applies: command`), which `control.undo` dispatches; the reporter's signal dispositions are process
  state no checkpoint can hold.

**Tests:** `serve-interface`, `settings-undo-clean`, `channel-eq-refuses`, `mode-set-undo` (red on
`c5760110df`, green after; `serve-interface`'s second half - that the commands answer `requires` - held
before too: it is the evidence the declaration is right).
- **A no-op edit is never journalled.** `groove.quantize` / `groove.apply` that change nothing take their
  checkpoint back (`ProjectJournal::withdrawTopStep`) and claim no inverse, as the note commands' no-ops
  already did - so a client that counts `control.undo_depth` before and after an edit gets one rule. The
  checkpoint is pushed before the change is known, so a no-op still empties the redo stack (as any edit
  does); that is the one remaining difference from a call that never ran. Test: `groove-noop`.

## 7. Events instead of polling (Q050-514 gap 4, Q050-512 gap 4, W1)

- **`take_landed`** (interface event, to every subscriber): `clip`, `track`, `frames`, `dropped_frames`,
  `lane` (the take went to a take lane: a loop pass, or a take of an earlier arming), `recording_continues`.
  Published on the main thread from `SampleClip::acceptRecordedTake` - the audio path is untouched.
- **`transport`**: `state` (`playing`, `paused`, `stopped`), `recording`, `mode` (`song`, `pattern`,
  `clip`, `automation_clip`, `none`), `ticks`. A 50 ms timer on the UI thread, started by the first
  `events.subscribe`, compares the song's flags with the last ones it saw; a seek alone is not an event.
  Realtime rule: nothing is added to the audio thread (no signal from it is connected).
- **`project.recent` in serve mode:** a `project.save` now records the file as a recent project, as the
  interface's own save does; in serve mode nothing else saved, so the list stayed empty (an opened file
  was recorded already, and the list leaves out the session's own file by design).

- **`project.set_undo_history`**: `setting` is a schema enum (`on`, `off`, `default`), not only description
  text (W5). Test: `undo-history-enum`.

**Not done:** parameter-change events from a plug-in's own editor or from automation playback (no
rate-limited, audio-thread-free source exists yet; a poll of every parameter on the UI thread was judged too
costly for this pass); MIDI learn without the Qt window (`midi.learn_toggle` drives the GUI's learn mode,
which lives in the knob widgets).

**Tests:** `events-take-transport`, `recent-after-save` (red before, green after).

## 8. Second list (2026-12-02, Rune wave 3 and the bar)

Each has a check in `tests/control-rune-engine-gaps2.py` (red before, green after), against the interface
build and `zene --engine`.

- **A child of this binary leaves its parent's session markers alone.** A render or bounce child shares the
  instance's working directory (section 4); it read the safe-start marker as a crashed predecessor, rewrote
  it and removed both markers on exit. A child (`ZENE_SELF_CHILD`) now begins no crash session and installs
  no safe-start module. Test: `child-keeps-markers`.
- **`settings.set` on `paths/*`** (W12) writes the folder the engine uses (working directory, VST, LADSPA,
  GIG, SF2, STK, default SoundFont, theme, background picture), not only the config map the save then
  overwrote. Test: `settings-paths`.
- **`track.add` with `carlarack` / `carlapatchbay` and no Carla runtime** (W9) answers instead of killing the
  engine: the module returns no instrument when the stand-in library has no native plug-in. Test:
  `carla-without-runtime`.
- **`project.notes_get` / `project.notes_set`**: the project notes as `html` and `text`; `notes_set` takes
  exactly one of the two (at most 1 MiB) and is one undo step. Without the interface the engine keeps the
  text itself and saves it in the same `<projectnotes>` element. Test: `project-notes`.
- **`note.audition_start` / `note.audition_stop`** (W4): one key of the track's keyboard, through its
  instrument and channel, transport stopped or not; `duration_ms` releases it by itself. Not project state:
  no undo step. Test: `note-audition`.
- **`revisions.restore {reload: true}`** (W11) reloads the session from the restored file when it is the open
  project, and says so (`reloaded`, or `reload_note` with the reason it did not); one undo puts the file and
  the session back; without `reload` the file changes and the session does not, as
  before, and the reply now says that too. Test: `revisions-restore-reload`.
- **The Pattern Editor's own tracks** (W3): `pattern.get_state` lists them with the clip each pattern plays;
  `pattern.track_add` and `pattern.track_remove` are one undo step each; `note.list`, `note.add`,
  `note.remove`, `note.move`, `note.resize`, `note.velocity_set`, `note.edit`, `note.step_get_state`,
  `note.step_set` and `roll.get_state` accept a pattern clip's id. Every other clip and note command still
  resolves song clips only. Test: `pattern-tracks`.
- **`mixer.meters` play head** : the tick and the frame offset inside it are read as one value
  (`Timeline::playHead`); the two were written separately on the audio thread and a reader could pair a new
  tick with the old offset. Tests: `TimelinePlayHeadTest`, `tests/control-meters-frame.py`.

**Not a defect:** `freeze.bus` freezes a parallel bus (`bus.create`); a regular channel - the one
`track.add_to_new_bus` makes included - is refused by design.

**Not done:** a read of a parallel chain's devices; the instrument window's and the sample track's own knobs;
the song's controllers (LFO, peak).

## 9. Third list (2026-12-03, Rune wave 4)

Each has a check in `tests/control-rune-engine-gaps3.py` (ctest `ControlRuneEngineGaps3`; red before, green after),
against the interface build and `zene --engine`.

- **`project.notes_set` with the text the notes already hold** (W16) answers `changed: false` and records nothing.
  It recorded a transaction with an inverse and no journal step, which `control.undo` refuses as `irreversible`,
  so the undo of the last real change was blocked until another edit. With the interface the notes editor rewrites
  markup into its own document form; the command remembers what its last write gave and what the notes then read
  as, so the same text again is no change there either. Test: `notes-unchanged-undo`.
- **`project.notes_set`'s limit is 512 KiB** (524288 bytes of the html given; it was 1 MiB) (W16). The control
  server caps a request LINE at 1 MiB and answers a longer one `invalid_args` under id -1 before any command sees
  it, then closes the connection (by design: `tests/control-oversized-request-line.py`). At 1 MiB the notes limit
  was the same number, so notes near it could only get that id -1 answer - which a client matching replies by id
  reads as silence - and the command's own refusal was unreachable. Now notes at the limit are written, one byte
  over is refused `invalid_args` under the caller's id, and the description names both bounds. A client should
  still treat an id -1 reply as the answer to the line it just sent. Test: `notes-size`.
- **A refused `track.set_routing` leaves no undo step** (W13). The handler recorded its step before the folder
  refused ("a routing folder needs at least one child to sum"), so the refusal cost an undo step and emptied the
  redo stack. The refusal known up front is now made first (`TrackFolder::routingRefusal`); one only the attempt
  can find (the mixer gives no channel) takes the recorded step back. Test: `routing-refusal-step`.
- **`clip.set_snap_point` is readable** (W13): `clip.get_state` and each `clip.list` row carry `snap_ticks` (0: the
  clip's start). A set to the point the clip already has is no undo step; the reply's new `changed` says which.
  Test: `snap-point`.
- **A controller lane does not make a link group divergent** (W13). The group's fingerprint took every child of
  the clip's export - the controller lanes (0.5.0 L07) with the notes - while a link shares, and a sync copies,
  the note list only: a group whose reference had a lane read `divergent` for good and every `clip.link_sync`
  rewrote the same notes and left another undo step. The fingerprint is the `<note>` elements now, and a
  `clip.link_sync` that writes nothing records nothing (it recorded an inverse with no step, the `irreversible`
  trap of the first bullet). Controller lanes stay each clip's own; sharing them through a link would be a
  feature, not this fix. Test: `link-sync-controllers`.
- **`track.get_state`, `track.rename`, `track.set_mute`, `track.set_solo` reach the Pattern Editor's tracks** (W3)
  by the ids `pattern.get_state` lists (`control::resolveSongOrPatternTrack`). `track.get_state` says which
  container the track is in (`container`: `song` or `pattern_editor`; `index` is the row there); a solo is among
  the tracks of the track's own container, and `track.set_solo`'s `tracks` and undo step are that container's;
  `pattern.get_state` rows and `pattern.track_add` report `soloed` beside `muted`. Every other `track.*` command
  still resolves song tracks only (most move, remove or restructure a track, with song-scoped undo), and for a
  Pattern Editor id its `not_found` now says so instead of "no track trk-N". Test: `pattern-track-commands`.
- **`rack.get_state` lists each chain's devices** (W3): `chains[].device_list`, in slot order, the rows
  `dsp.get_state` reports (fx-<n> id, plug-in, names, enabled, wet, parameters with their values); `devices` stays
  the count. Chain 0 is the channel's own chain. Not done: addressing a parallel chain's device from
  `plugin.param_set` / `plugin.bypass` (an optional `chain` in the shared device resolver; about forty commands
  use it). Test: `rack-chain-devices`.
- **A track's own knobs: `track.param_list` / `track.param_get` / `track.param_set`**: an instrument track's
  volume, panning, pitch, pitch range, base note, first and last key and master-pitch switch, and a sample
  track's volume and panning, by the names the project file uses (`vol`, `pan`, `pitch`, `pitchrange`,
  `basenote`, `firstkey`, `lastkey`, `usemasterpitch`). A write is one undo step (the model's journal checkpoint),
  none when the value is the one it has; a value outside the range is refused. Pattern Editor tracks are reached
  too. Not done: the envelope / LFO tab, arpeggio and chord stacking, the MIDI CC knobs. Test: `track-params`.
- **The song's controllers: `songcontroller.list` / `add` / `remove` / `param_set` / `connect` / `disconnect`**
  (the Controller Rack; nothing in the surface read `Song::controllers()`). A controller is addressed by `index`,
  its place in the list - the number a saved connection names. `add` makes an LFO controller; `remove` takes an LFO
  no parameter is connected to (refused otherwise: the removal would drop the connections with no way back), and
  its undo makes it again from its saved form at the same place (`Song::insertController`). `param_set` writes an
  LFO's `base`, `speed`, `amount`, `phase`, `wave` or `multiplier`; `connect` takes a parameter as `automation.*`
  addresses it (track + parameter) or by name (`target`) and refuses one that already has a connection or a MIDI
  mapping; `disconnect` takes it off. Each write is one action step that finds the controller by index and the
  parameter by its address, never by pointer. Not done: renaming a controller, moving a
  controller in the list, and a peak controller's own knobs (they are its effect's: `plugin.param_get`). A journal
  step the Qt interface recorded on a controller's knob does not survive an undo of that controller's `add`
  followed by a redo (the redo makes a new object). Test: `tests/control-song-controllers.py` (ctest
  `ControlSongControllers`).

## 10. Fourth list (2026-12-21, engine lane 3)

The design decisions are D1 to D23 of `plans/RUNE-ENGINE-DESIGN-DECISIONS-2026-12-03.md` (program workspace). Each
bullet has a check in `tests/control-rune-engine-lane3.py` (ctest `ControlRuneEngineLane3`; red before, green after).

- **The instrument window's other pages are the track's knobs** (D10): `track.param_*` reach `filter.*`,
  `env.vol.*` / `env.cut.*` / `env.res.*` (with `lfo.*` inside each), `chord.*`, `arp.*`, `midi.*` and `tuning.*`.
  The first eight names are unchanged and still come first; a selector's row carries `choices`. Each owner names its
  models itself (`namedModels()`, `include/NamedModel.h`), so there is one list and no second table to keep. A MIDI
  port's receive and send switches keep no journal checkpoint, so their write is an action step that finds the track
  and the knob again. Test: `window-params`.
- **A Pattern Editor track's clips and devices** (D11): `clip.list {track}` and every `plugin.*` / `dsp.*` command
  that takes a track resolve the ids `pattern.get_state` lists. `clip.list` without a track is still the
  arrangement's list. Test: `pattern-devices`.
- **`songcontroller.rename` and `songcontroller.move`** (D12): one undo step each, none when nothing changes. A
  connection is by object while the song is open and by place in the file, so it survives a move and a save.
  Test: `controller-order`.
- **Tracks as text** (D4): `project.copy_tracks` answers a `payload` that `project.paste_tracks {payload}` takes, so
  a front end without a clipboard, or a second instance, can paste. The payload is at most 1,000,000 characters (the
  control server's request line is capped at 1 MiB); `clipboard` in the reply says whether the clipboard has it too.
  Test: `track-payload`.
- **`mixer.meters` carries the post-fader peak** (`peak_left`, `peak_right`) beside the RMS, and **`meter.scope`**
  answers one channel's newest stereo frames and their correlation (D5). There is one tap in the engine, so one
  channel is watched at a time: asking for another moves it, asking without a channel lets go, and it is refused
  while the interface's own phase window holds the tap. Test: `scope-and-peak`.
- **`browser.favorites_list` / `_add` / `_remove`** and **`browser.query {hidden}`** (D13), on the same list the
  interface's file browser keeps. Test: `favorites`.
- **Two reads that wrote** (D22): `track.set_routing` to the mode a folder has records nothing (it blocked the next
  `control.undo` as `irreversible`), and `view.announcements` without `level` reports it. Tests:
  `routing-unchanged`, `announcements-read`.

- **A render's encoder and loop options** (D9): `render.render`, `render.queue_add` and `render.stems` take `bit_rate`
  (mp3, ogg), `compression_level` (flac, 0 to 8) and `loop_repeats`; the first two also `as_loop` (no tail bar; for
  stems that is `tail_bars: 0`). A render preset stores the first two, `export.get_settings` reads them back, and a
  render's own argument wins over the preset's. An option the format has no use for is refused by name; the preset's is
  put aside instead, because one preset serves every format. A render child reads the project's loop points now (it
  played the default one-bar loop: nothing had ever asked it to repeat). It has `--compression` and
  `--loop-repeats` for it. There is no `vbr`: neither encoder here has one to switch (LAME runs at a constant rate, and
  Vorbis takes the rate as its quality). Test: `tests/control-render-options.py` (ctest `ControlRenderOptions`).

- **A MIDI client for tests** (D6): with `audioengine/mididev` set to `Test (in-process, no device)` the engine opens
  no port of the machine; `midi.test_inject` plays bytes into it as a device would and `midi.test_sent` reads what the
  engine sent. Both are refused under any other client, none configured never means this one, and the settings dialog
  does not offer it. `midi.device_list` has `clients`, the ones the build can run (what `settings.set
  audioengine/mididev` takes). Test: `tests/control-midi-test-client.py` (ctest `ControlMidiTestClient`).
- **MIDI learn without the interface** (D7): `midi.learn_start` with the arguments of `controller.map`,
  `midi.learn_cancel`, `midi.learn_get_state`. `controller.map` itself makes the mapping, so it is that command's undo
  step and arrives as its `project_changed` event: there is no event of its own. Test: `learn`, `feedback`.
  Fixed with it: undoing `controller.map` on an instrument's parameter left a dead controller on it (and a controller
  template never found one), because the search by name looked in the song's object tree only, where an instrument's
  parameters are not. Every such search is now `ControllerSurface::findModel`.
- **Step entry from a MIDI keyboard without the interface** (D8): `note.step_input_set` / `_get` beside the
  `note.step_input` that was there. A rest and a step back are `position` (the cursor), so there is no command for
  either. Keys held together are one step, a chord, each with its own velocity (`note.step_input` takes `velocities`
  beside `keys`); the step goes in when the first of them is let go. Tests: `step-input`, `step-chord`.
- **An LFO controller's own knob takes a MIDI controller** (2026-12-22): `controller.map`, `unmap`, `soft_takeover`,
  `feedback` and `midi.learn_start` take `index` + `param`, as `songcontroller.param_set` does, and
  `controller.surface_state` names such a mapping the same way. Before, these knobs could be reached only by a display
  name, which two LFOs share. Test: `control-midi-test-client.py` (lfo-knobs), which also learns the song's tempo by
  `target`.
- **An LFO's user wave** (2026-12-22): `songcontroller.wave_set {index, file}` and `track.lfo_wave_set {track, param, file}`
  set the wave file and choose the user wave, one undo step for both; the wave knob's row has `file`. Test:
  `tests/control-rune-engine-knobs.py` (wave-file).

- **An amplifier model on a slot** (D16): `plugin.open_file` takes `plugin` (`fx-<n>`; default the instrument), so a `.nam`
  opens in Neural Amp Modeler on any channel, track or clip. The load runs in the background: `dsp.get_state` has
  `model_path`, `model_state` (`none`, `loading`, `loaded`, `failed`) and `model_status` for such a device.
- **A tour's steps** (D17): `app.tour_get {name}`, in serve mode too. `target` is a control's object name in the Qt
  interface; Rune maps it to its own.
- **One video frame** (D19): `video.frame {ticks | seconds, max_width}` writes a PNG and answers its path. A preview at a
  modest rate: the picture is decoded on the interface thread, and no rate has been measured.
  Test for the three: `tests/control-rune-engine-previews.py` (ctest `ControlRuneEnginePreviews`).

- **The interface commands, answered by Rune** (D1): in serve mode a front end calls `events.subscribe`, then
  `interface.attach {name, handles, actions?}`; each command in `handles` that anybody else sends arrives as an
  `interface_request` event, and `interface.reply {request, result | error}` is the caller's answer. `interface.get_state`
  lists what can be handed over (`delegable`): the commands that require the interface and are not mutating. Two
  mutating ones stay refused: `window.header_set` and `arrangement.fit_tracks`, which write what the Qt window keeps. No answer in 5 s is `busy`: the error
  kinds are a closed set, so there is no `timeout` kind as D1 had it. Test: `tests/control-interface-delegation.py`
  (ctest `ControlInterfaceDelegation`). Rune does not attach yet.

- **Shortcuts without a window** (D2): `shortcuts.*` works on the `actions` the front end gave at attach (`command`, added to
  D1's three fields, is how a shipped map finds them) and on every other stored id, which is kept. A
  `shortcuts_changed` event follows each change, its undo and its redo. Settings as before: one undo step each.
- **A front end's own layouts** (D3): `window.layout_save` / `layout_project_save` take `kind` and `data`; `layout_list` has
  `kinds`, and the new `window.layout_get` reads one back. `layout_apply` goes through D1 with its name only: the front end
  reads the data itself. The Qt window refuses another front end's layout. Test for both: `ControlInterfaceDelegation`.

**Already there, no work:** a parallel chain's devices answer to their own `fx-<n>` ids with the channel as target
(ids are unique across the rack), so section 9's "not done" about a `chain` argument is closed (D15);
`note.list` has `slide` and `lyric` (D14).

## 11. Fifth list (2026-12-22, from the Rune device windows, W17)

| Gap | Now |
|---|---|
| `track.param_set` and `songcontroller.param_set` were a step a call, so a knob could not be sent while it was dragged | a run on one knob is one step (docs/UNDO-BOUNDS.md) |
| after an undo a knob's `default` was the restored value, so Reset went there | an undo leaves the default alone; a project load still sets it, as before |
| a track's own knobs could not be connected to a controller | `songcontroller.connect` / `disconnect` take `track` + `param` |
| nothing said which parameters a controller drives | `drives` in the controller's row |
| an LFO's wave had no `choices` and a `max` one past the last wave; four switches had no display name | named, and the last wave is the maximum |
| `plugin.move` on a parallel chain's device answered success and moved nothing | it is refused, with the number to pass as `chain`; with that number it moves |
| `oop.get_state` left the parallel chains out | they are listed, with `chain` |
| `freeze.bus` in a song with no clips said "the bus render failed (exit 1)" | the refusal says there is nothing to render |

Open: `clip.move`, `clip.resize` and `clip.delete` do not reach a pattern's clips; `track.move` and `note.audition_start` refuse
Pattern Editor tracks. Checks: `tests/control-rune-engine-knobs.py`.

**Found by the front-end link (W20):** `shortcuts.set` took keys it could not read as an unbind; it refuses them now.
`shortcuts.list` without a window lists the plug-ins bound to keys. `window.layout_save` replaces a layout of another
`kind` only with `replace` true. Checks: `ControlInterfaceDelegation`.

**Found by the piano-roll tools (W18):** `note.glue` joins notes that meet in one step, by the Qt tool's rule (it was
`note.resize` and `note.remove_many`, two steps). Check: `NoteToolsTest`. Still open: importing and exporting an `.xpt` clip,
a slide in one `note.add`, and a pitch curve per note in one call.

**Found by the device windows (W19):** `controller.map`, `controller.unmap`, `midi.learn_start` and
`songcontroller.connect` / `disconnect` take a track's own knob (`track` + `param`) and a mixer channel's fader or pan
(`track` its `ch-<n>` id, `param` volume or pan). Their undo steps find the knob by id: by name, a second track of the
same name could be the one changed. `controller.surface_state` lists each mapping with that address, and
`controller.soft_takeover` / `feedback` take it. A new mapping keeps the knob's value until the device moves (it went to
the bottom of its range), and soft takeover waits at that value, on a logarithmic knob too. Check:
`control-midi-test-client.py` (own-knobs, faders). A device on a parallel chain or among
the post-fader inserts is a mapping target too, and `automation.*` reach its parameters by the same id. A knob a MIDI
controller moves is the event `parameter_moved` (`ControlControllerEvents.h`; check: moves). Still open: a project load
puts mapped knobs at the bottom until the device moves, an event when an amp model has loaded, `render.sections` with a bit
rate or compression level.
