# rune/ - the Rune front end (prototype)

A desktop UI for Zene Studio written in Rust with [Rune](https://github.com/anomalyco/rune), brought
into the product tree from `side-projects/zene-rune-prototype` (commit `37026f8`) by Q050-525 so its
platform CI runs with the product's hosted CI. It is the Phase 0 prototype: by default it shows demo
data with simulated playback and **produces no sound**. With an engine it binds the same UI to a real
Zene Studio engine through the engine link crate `link/` (Q050-506): `zene-rune --engine-bin PATH`
starts and supervises `zene --engine` (serve mode: no Qt window), `zene-rune --engine SOCKET` attaches
to a running engine. The link is a unix socket, or a named pipe on Windows (`link/src/pipe.rs`). The fake
engine serves either, so the engine tests run on Windows too; Rune has not yet run against a real Windows engine
(Q050-524).

**It is not part of the product build.** The default CMake build, the Qt application, `ctest` and
`tests/run-all-gates.sh` do not build or run anything here. Its checks are `cargo test` and the hosted
workflow `.github/workflows/rune.yml`.

## Layout

| Path | What |
|---|---|
| `app/` | the UI crate and the workspace root (`Cargo.toml`, `Cargo.lock`, `rust-toolchain.toml` pinning rustc 1.99.1, `src/`) |
| `link/` | `zene-link`, the engine link: connection, engine process supervision, link status. Std plus `serde_json`, no GUI; a workspace member, so `cargo build`/`cargo test` in `app/` cover it |
| `assets/` | the eight Kenney patterns `app/src/art.rs` embeds, the Lucide licence for the icons compiled into `app/src/icons.rs`, the songbird mark; see `NOTICE.md` |
| `scripts/` | two input scripts for `--script` frame-time runs |
| `ci/` | the hosted-CI helpers: `check_png.py`, `window_check.py`, `summarize.py` (stdlib Python) |
| `fetch-rune.sh` | clones Rune at the pinned revision into `vendor/rune` |
| `vendor/rune` | the Rune checkout, **git-ignored**; never committed, never patched |

## Rune is fetched, not vendored

`app/Cargo.toml` reaches Rune through path dependencies into `vendor/rune`. That directory is created
by `fetch-rune.sh`, which clones `https://github.com/anomalyco/rune.git` at the pinned SHA
`b53fe7236ab11225108f6aee837c2d9942f63991` (a shallow fetch of that one commit, about 180 MB) and
refuses a checkout at any other revision or with local changes. The pin lives in that script only;
CI and developers both run it. If Rune itself fails on a platform, record the failure and a minimal
reproduction; do not patch the checkout.

## Build and test

Needs a Rust toolchain (`rustup` picks up `app/rust-toolchain.toml`). On Linux the build also needs
`pkg-config`, `libxkbcommon-dev` and `libwayland-dev`.

```sh
sh rune/fetch-rune.sh
cd rune/app
cargo build --locked --profile perf     # release codegen, no incremental; binary target/perf/zene-rune
cargo test --locked                     # both crates: 229 tests on Linux (2 Phase 0 engine tests are ignored)
```

On Linux and macOS the count is 229 (Q050-514 added 12; Q050-515 added 3 link unit tests for `editors.rs`, 3 for
`app/src/plugins.rs`, 7 plug-in UI tests in `app/src/plugin_tests.rs` and 1 real-engine test in
`app/src/real_plugin_tests.rs`; Q050-513's settings fix 1 export test). Before them: 36 link unit tests (5 of them the project store's pure tests, 3 the
`changes` report, 2 the WAV measurements, 1 base64, 3 the render check and 2 the file headers and SHA-256),
13 deterministic lifecycle tests, 21 deterministic project-store tests and 3 render-job tests against the
fake engine (`link/tests/lifecycle.rs`, `link/tests/store.rs`, `link/tests/export.rs`), 7
real-engine link tests (`link/tests/real_engine.rs`) and 134 UI tests (12 on recording: 7 against the fake engine in `app/src/record_tests.rs`, 3 pure rules in `app/src/record_model.rs`, 2 real-engine tests in `app/src/real_record_tests.rs`; 5 on render and export, `app/src/export_tests.rs`, and 1 real-engine test in `app/src/real_export_tests.rs`; 10 on project files and history, `app/src/file_tests.rs`; 12 on the piano roll, `app/src/roll_tests.rs`:
10 against the fake engine, 1 frame-cost measurement, 1 real-engine test in `app/src/real_roll_tests.rs`; 6 on the link, `app/src/link_tests.rs`;
6 on live engine state, `app/src/sync_tests.rs`; 10 on the transport, `app/src/transport_tests.rs`; 9 on
arrangement editing, `app/src/arrange_tests.rs`; 5 on the engine browser, `app/src/browser_tests.rs`; 2 on
waveforms, `app/src/wave_tests.rs`; 8 on the mixer and effects, `app/src/mixer_tests.rs`; 2 frame-cost
measurements, `app/src/perf_tests.rs`; 5 play-head rules;
2 history, 2 waveform-placement and 1 library rules; 29 demo interaction checks, `app/src/tests.rs`; 5
real-engine tests: `real_sync_tests.rs`, `real_transport_tests.rs`, the two in `real_arrange_tests.rs` and
`real_mixer_tests.rs`; 2 in `real_file_tests.rs`). The 20 real-engine tests (the 7 link tests, one in `link_tests.rs`, these 7, `real_plugin_tests.rs`,
`real_roll_tests.rs`, `real_export_tests.rs` and the 2 in `real_record_tests.rs`) only print `DID NOT RUN` unless `ZENE_ENGINE_BIN` is set (below). On Windows
those are not compiled, nor are the few tests of socket files and permission bits; every other test runs there
(`MIN_TESTS` in the workflow; see "Windows" below).
The two ignored tests in `app/src/engine_tests.rs` (Phase 0 spikes S1 and S2) need a running engine;
their drivers (`spikes/s1_run.py`, `spikes/s2_run.py`) stay in the prototype and were not imported.

## The engine link (`link/`, Q050-506)

```sh
# start and supervise an engine; silent throwaway settings (own HOME, Dummy audio device: no sound)
zene-rune --engine-bin build/zene --engine-sandbox --project song.mmpz --engine-log-dir /tmp/zr-logs
# attach to an engine someone else started (closing the window never stops it)
zene-rune --engine /tmp/zene.sock
```

`--engine-bin` (or `ZENE_ENGINE_BIN`) without `--engine-sandbox` runs the engine with the user's own
settings and audio device; `--engine-config XML` passes a config. The window always opens; the chip at
the right of the status bar shows the link status (Starting, Engine starting up, Engine ready,
Reconnecting, Engine disconnected, Engine stopped, Engine failed to start) and its tooltip and the
status line say what happened and what to do. The Engine menu has Reconnect and Restart Engine.

What the link does (`link/src/session.rs` has the rules):

- Requests are sent without waiting; replies are matched by id on a reader thread; completions and
  events wait in bounded queues. A keep-alive ping beats the engine's 30 s idle close. Every line is
  kept in a protocol log (ring buffer, mirrored to `protocol.log` in the log directory).
- A supervised engine gets a private runtime directory with a short socket path. A stale socket there
  (nothing accepting) is removed; a live engine's socket or anything that is not a socket is never
  touched, and the start fails with a sentence saying so.
- Readiness is `control.ping` until `engine_ready`; a different `proto`, or a program that is not in
  serve mode (`interface` not `"none"`), is refused with the reason.
- A dropped connection to a running engine reconnects without touching the process; the UI rereads
  the project (its unsent edits go first). An engine that ends on its own is restarted (at most 3 times
  a minute) with the project's last SAVED file, and the status line says what was lost: serve mode
  keeps no autosave, so edits after the last save are gone.
- Data safety: `control.quit {save:false}` (or SIGTERM) is only sent when the user chose Discard or a
  fresh read shows nothing unsaved. "Unsaved" is the engine's `modified` flag OR any `project_changed`
  event since the last save/open, because the engine's flag misses edits (below). Closing the window
  (File > Quit, Ctrl+Q, the close button) with unsaved changes asks: Save and close, Discard changes
  and close, or Cancel. Rune cannot veto a window close, so the app runs with `keep_running` and shows
  the window again with the question. An attached engine is never stopped. A session dropped without
  a decision leaves an engine with unsaved changes running and prints how to reach it.

## Live project state (Q050-507)

The engine's project is the model. `link/src/store/` (`zene_link::store::ProjectStore`) holds it in the
engine's terms (engine ids, 48 ticks a beat, linear gain); `app/src/zene_view.rs` turns it into the UI's
model at the view edge, `app/src/zene_sync.rs` turns the UI's edits back into engine edits, and
`app/src/zene.rs` drives both once per frame without waiting for any reply.

- **One store, three writers, one rule** (`store/mod.rs` has it in full): the snapshot and rereads,
  command replies, and `project_changed` events. An edit shows at once as an overlay keyed by its
  request id; its reply confirms it (engine ids, normalised values) or reverts it with a notice; it
  retires when its own echo arrives or a reread sent after the reply lands. Each batch of rereads is
  preceded by `events.get_state`, whose `seq` is a floor of what they cover, so a late event never puts
  back state a reread already replaced, and a reread that ran before an event applied directly is
  discarded. Duplicate seqs are dropped; a gap, `events_overflow` (the session subscribes again), a
  different engine session, a reconnect or a restart means a full resync, read as one batch.
- **Bounded**: a dirty set per scope (project, transport, tracks, mixer, one track's clips, one clip's
  notes) coalesces rereads; at most 8 reads in flight (32 during a resync), at most 256 unconfirmed
  edits (past that the edit waits in the UI and is offered again next frame). Nothing is reread per
  frame: idle, the UI thread sends no request at all.
- **What the UI shows**: every engine track type (pattern, automation and unknown types read-only);
  mixer strips are the engine's channels: a track has a fader only when it alone feeds a channel, the
  master, buses and shared channels are strips of their own, and nothing is created to give a track
  one. Selection is UI state (the engine has none without its Qt window); UI ids are the engine ids'
  numbers, so it stays on the same objects across resyncs and follows a new object's local id to the
  engine's id.
- **Undo and redo** go to the engine's journal (`control.undo`/`control.redo`) through
  `app/src/zene_history.rs` (Q050-509, below); the store applies their `changes` reports. The UI's
  snapshot undo is the demo's only.
- **Telemetry** (transport, meters) is read on its own thread behind the `TelemetrySource` trait:
  `mixer.meters` (Q050-519), one request for every strip and the sub-tick play head, every 8 ms while
  playing and 50 ms while stopped (`ZENE_TELEMETRY_US`, `ZENE_TELEMETRY_IDLE_US`). An engine that answers
  `mixer.meters` as an unknown command gets per-strip polling (`transport.get_state` plus one
  `mixer.strip_get` per channel) and the status says so (Q050-508, below).
- **Waits that remain**: start-up waits up to 20 s for the engine and its first snapshot (then the
  window opens with a loading status); the close question's fresh read waits up to 2 s (exit path only).

Engine behaviour the link works around (measured on the Q050-517 build, `16111db59b`):

- `transport.set_tempo`, `track.set_mute` and `clip.add` change the project but leave
  `project.get_state`'s `modified` false (`track.rename` sets it). Their `project_changed` events do
  arrive, so the link counts those.
- `project_changed` events can arrive after the reply to a later command; before an exit decision the
  link asks `events.get_state` for the newest `seq` and waits for the events up to it.
- The engine's default project has tracks on the master channel: they show without a strip of their
  own (Q050-507 removed the Phase 0 loader's channel creation, which marked a fresh project modified).
- `clip.list` takes `limit` up to 10000 and has no offset: a track with more clips cannot be read whole.
- `transport.set_tempo` takes about 43 ms in the engine on a 19-track, 64-clip, 2,048-note project
  (measured on a bare connection), and every other client's request waits behind it.
- (Fixed by Q050-521: `transport.loop_get`/`transport.loop_set` read and set the arrangement loop.)
- `project_changed` events carry the request's arguments, not the applied value (a clamped volume echoes
  the asked value); the store clamps to the documented ranges.

## Transport, loop and playback (Q050-508)

The transport works on the engine's state: every control shows what the engine says, a change made by
another client shows within two frames of the telemetry read or event that carries it, and an
optimistic change the engine refuses reverts with its reason in the status line.

- **Play / Stop / seek / metronome** (`app/src/zene_transport.rs`): sent without waiting and shown at
  once, then held until a telemetry sample read AFTER the reply; from then on the engine's state is shown
  (another client's stop, an engine that accepted Play but is not playing). Samples read before a seek or
  a stop never move the play head. The engine has no pause, and reports the metronome only in
  `transport.set_metronome`'s reply, so the Click button shows `?` until it has been switched from here.
- **Play head** (`app/src/playhead.rs`): the engine's sub-tick `position`, run on at the tempo for at
  most one poll period past the newest sample (an engine that stops answering freezes it: tested with a
  500 ms pause); a sample a little behind what is drawn holds instead of pulling back, a real jump snaps;
  the run-on wraps in the loop and "behind" is measured round it.
- **Tempo** is whole BPM in engine mode (the engine refuses 120.5): stepped by 1, typed in the transport
  bar's field and validated (a fractional or out-of-range value is refused with the reason and the text
  kept, never rounded), shown without a decimal, "whole bpm" under it and the rule in its tooltip. The
  demo keeps 0.1 BPM steps (`TempoRule`).
- **Loop**: project state from `transport.loop_get` (snapshot, resyncs, `transport.loop_set` events),
  drawn as a band on the ruler's top strip. Set it by dragging that strip (a press near an edge moves the
  edge; committed once at the drag's end: one `transport.loop_set`, one undo step), by the inspector's
  typed Start/End fields (bar, bar.beat or bar.beat.tick) or their bar steppers; L or the Loop button
  turns it on and off. Undo goes to the engine's journal. An engine without `loop_get` shows "No loop"
  with the reason.
- **Keys**: Space play/stop, Home return to start, comma/period one bar back/on, L loop, K metronome.
  They work whenever focus is not in a text field, including a focused fader, pan or the ruler (S5 defect
  4); text fields keep their keys; a focused button keeps Space as its press. The focused ruler takes
  Left/Right (a grid step; Shift a bar).
- **Ruler clicks seek once, at the release**: `transport.seek` is an undo step in the engine.

**Playback evidence, never called audible.** In every test the engine runs on its Dummy device: no sound
is played. Playback is proven by the engine's position advancing, its meters moving, and an OFFLINE
render of the same range measured from the WAV (`zene_link::render`, `zene_link::wav`: peak, RMS,
duration, non-silent 100 ms windows at a -60 dBFS threshold). The developer flag does the same by hand:

```sh
zene-rune --engine-bin $B --engine-sandbox --project song.mmpz --render-check out.wav --render-range loop
```

It renders on a connection of its own (the engine answers `render.render` only when the render child
ends and sends that connection nothing else first) and prints the measurements as JSON.

Measured on the real engine (`real_transport_tests.rs`, 2026-11-28, Dummy device, a 6-track fixture,
debug build, a loaded 20-core machine): telemetry idle 20 requests/s, 10.6 KB/s in, 1.1 KB/s out;
playing 124 requests/s, 81 KB/s in, 6.5 KB/s out (one `mixer.meters` per read). Play head against the
engine at 60 fps, playing: p95 0.60 ticks, max 0.88 (engine ticks, 48 a beat); looping: p95 0.66, max
0.91. Longest telemetry gap while another connection rendered 4 bars (675 ms): 62 ms; while it saved a
19-track, 2,064-note project (89 ms): 97 ms (a save holds the engine's control thread for its length;
expected, not hidden). UI frames stayed under 6 ms throughout. Offline render of the looped bar: 25
windows, 24 non-silent, peak -2.7 dBFS; the same with the notes track muted: 0 non-silent.

Engine behaviour found here (proposed as engine items, see the Q050-508 report): `transport.seek` is
journalled and emits `project_changed` (Ctrl+Z after a ruler click undoes the seek; the link no longer
counts a seek as an unsaved change, since the engine reports `unsaved_changes: none` after one); stop
returns the play head to where playback started; there is no `transport.pause` and no read of the
metronome state; `transport.play`/`stop` emit no event, so another client's play is seen by telemetry.

**Terra human-use review (Q050-508): PENDING TERRA, not run** (the owner skipped it on 2026-11-28 while Terra is
reworked; it is not passed). What it needs: a perf build of this branch, the fixture
`notes.mmpz` the real-engine test writes (`$ZENE_ENGINE_EVIDENCE/real-transport/notes.mmpz`: Notes, a note
on every beat of bars 1-4, and Silent, no notes, each on a channel of its own), the launch line
`zene-rune --engine-bin $B --engine-sandbox --project notes.mmpz --engine-log-dir DIR` (Dummy device; a
real-device session must be arranged separately and safely), the scenario `rune-q050-508` in
`plans/rune-review-scenarios.json` (play, seek during playback, change tempo, set a loop, stop), and the
two reference snapshots made with `--snap` on that fixture (stopped with a loop region; playing).

### Real-engine tests

```sh
W=<workspace>; B=$W/zene-fable-rune/build/zene   # a build with serve mode (Q050-517)
export LD_LIBRARY_PATH=$HOME/.local/zene-deps/root/usr/lib:$HOME/.local/zene-deps/onnxruntime-linux-x64-1.28.0/lib:$W/zene-fable-rune/third_party/wasmtime/lib
ZENE_ENGINE_BIN=$B ZENE_ENGINE_EVIDENCE=/tmp/zl-evidence cargo test --locked -- --test-threads=1 real_engine
```

They start the engine only in a sandbox (own HOME and XDG directories, a `--config` naming the Dummy
audio device), one at a time, and write status histories, pids, exit statuses, the protocol log and
the engine's output under `$ZENE_ENGINE_EVIDENCE/<test>/`. The sync test (`real-sync/`) also saves the
representative project it builds, `metrics.json` (time to first model, resync times, requests per frame,
queue peaks, bytes per second idle and playing, edit round trips) and the protocol logs. The hosted
workflow has no engine binary, so there they print `DID NOT RUN`.

A from-scratch build writes several GB under `rune/app/target/` (git-ignored); point `CARGO_TARGET_DIR`
elsewhere to keep it out of the worktree.

Headless render and a real window (what CI checks):

```sh
B=rune/app/target/perf/zene-rune
$B --list-scenes
$B --snap out.png --size 1366x768 --scale 1 --scene piano --at 0.4
python3 rune/ci/check_png.py out.png 1366 768
python3 rune/ci/window_check.py --exe $B --timeout 90 --out window.json
$B --script rune/scripts/drag-clip.json --size 1366x768 --scale 1 --frames 110 --out frames/
```

## Browser and arrangement: the first composition flow (Q050-509)

With an engine the browser shows the engine's library and the arrangement edits the engine's clips;
the demo keeps its own library and its UI-side rules.

- **Browser** (`app/src/browser_engine.rs`, `app/src/zene_library.rs`): `browser.roots` (places),
  `browser.tags` (tag chips when there are tags), paged `browser.query` (50 a page; the next page is read
  when the list's end is laid out in view, by Down past the last row, or by pressing it), `plugin.list`
  for instruments. The kind chips are what the engine distinguishes: Instruments, Audio, MIDI, Presets
  (it has no loop/one-shot distinction, so neither has the browser). Each query has a generation; a
  page of an older one is dropped. Rows show the engine's facts (its name, kind, the file size: it
  reports no length without probing; tempo and key when it reports them) and, for audio, an overview from
  `sample.peaks` by path (bounded: 2 in flight, 256 kept; `building` asked again after `retry_ms`;
  `browser.peaks` is never used, it blocks the engine on an unread file). An item that cannot be used
  says why (the engine's reason). Audition is `browser.preview`/`browser.preview_stop`; its state is
  the engine's answer (`playing`). Nothing is audible with the sandbox's Dummy device and nothing claims so.
- **Adding content** (`engine::Intent::AddContent`, one engine undo step each): drag onto a lane (a
  ghost names the target, or why the lane refuses: wrong type, an instrument onto an existing track),
  double-click or Enter. Audio and MIDI files: `clip.import_file` onto the track, or without one onto a
  new track the engine makes. Instruments: `track.add {instrument}`. Presets: `browser.load` (a new
  instrument track). A refusal before sending, or the engine's own (a missing file, a plug-in that does
  not load), marks the row and is said; the project is unchanged.
- **Arrangement editing**: select (click, Shift-click adds or removes, Ctrl+A), move (a drag commits one
  `clip.move` per clip at its end; another track of the same type is `clip.move {track}`, the clip keeps
  its id; Shift+Up/Down and the inspector's arrows do the same from the keyboard and by click), resize
  (the right edge), duplicate (Ctrl+D: `clip.duplicate`), split at the play head (Ctrl+E: `clip.split`),
  mute (0), rename (inspector), delete (Delete). The engine applies its overlap mode (`arrangement.modes`)
  as the user set it; the store applies the reply's `changes` report (and other connections' events)
  without rereading any clip list; a refusal reverts with the engine's reason. One grid rule: a drag
  snaps to the nearest line, the keyboard nudge and the inspector's steppers go to the next line, a typed
  start is taken as typed; G turns snap off, Alt bypasses it during one drag. Clips and track rows are
  focusable, named objects (kind, track, bar and beat, length, muted, selected); Enter selects.
- **Undo and redo** (`app/src/zene_history.rs`): a UI step remembers the engine requests it sent; its
  undo sends `control.undo` until the engine reports (`undone_commands`) as many commands unwound, so a
  four-clip drag (four `clip.move`s: the engine has no command that moves a set) is one Undo that
  restores all four; steps the engine merged (same command, same target, inside 400 ms) are absorbed.
  A redo answered `redone` that changed none of the clips it was expected to is said (the engine's known
  defect after a redone `track.add`, reproduced by `real_engine_an_empty_redo_after_a_track_add_is_said`).
- **Waveforms** (`app/src/zene_wave.rs`): each visible audio clip draws `sample.peaks {clip}` at the buckets
  its width needs, placed by the mapping the reply states; once that mapping is known the clip asks for
  exactly the source frames under its start and end (the engine's default range for a clip is its whole
  source). Cached by clip, geometry, tempo and buckets (4 in flight, 4 MiB kept, least recently drawn
  evicted); a clip without its peaks yet shows a placeholder that says so, never demo art.
- **Frame cost** (U8, `app/src/perf_tests.rs`): clips, track headers and mixer strips are memoised on what
  they show, and a project with more than 48 strips builds only those near the mixer's visible part.

Emulations deleted: forcing the overlap mode to `free` and sending the UI's own trims (and restoring the
mode on exit); a lane change as delete plus recreate; the local clip gain and mute bookkeeping (now
`arrangement.get_state` and `clip.get_state`); the demo browser's items mapped onto real files; the
`browser.peaks` whole-file overviews and the flat stand-in art. What remains: tempo is whole BPM (the
engine has no fractional tempo); a multi-clip move is one command per clip (no batch command).

Engine behaviour found here (measured on the Q050-523 build, `e4b9b1a523`): `clip.move {track}` clears a
sample clip's name (an imported clip's file stem and a name set with `clip.rename`), and `control.undo`
does not bring it back; an undo that restores a track checkpoint brings its sample clips back without
their names. The link reads the moved clip's state once after a cross-track move and every clip's name
and mute (one `arrangement.get_state`) after an undo or redo, so the UI shows what the engine has.
`arrangement.get_state`'s clip entries carry mute, gain and name but not offset or file.

Measured on the real engine (`real_arrange_tests.rs`, 2026-11-28, Dummy device, debug build, this loaded
machine): drag-to-commit acks p50 0.58 ms, p95 1.5 ms (10 clip edits); 2-3 frames from a gesture's end
until nothing is in flight; 1-2 requests per edit; 0 clip lists reread across 12 structural edits and
the undo and redo walks; 4 `sample.peaks` requests (3.3 KB) while zooming and scrolling. Offline render of
the composed arrangement (`composed.wav`, never called audible): 37 windows, 17 non-silent, peak -0.15
dBFS. Headless drag frames (`cargo test --profile perf perf_`, this 20-core machine at load average 23-31):
200 lanes / 2,000 clips p95 1.5-1.6 ms with the mixer dock open (15.7 ms before this unit; target 8 ms),
40 / 320 p95 1.5 ms (6.2 ms before); runs while the machine was busier gave up to 2.3 and 6.1 ms.

**Terra human-use review (Q050-509): PENDING TERRA, not run** (skipped by the owner on 2026-11-28 while
Terra is reworked; it is not passed). What it needs: a perf build of this branch; the launch line
`zene-rune --engine-bin $B --engine-sandbox --engine-log-dir DIR` (the engine's default project; the
factory library is the engine's data directory, read only); the fixture `composed.mmpz` the real-engine
test saves (`$ZENE_ENGINE_EVIDENCE/real-arrange/composed.mmpz`: two factory audio files on tracks of their
own, a MIDI clip with four notes on an instrument track, after the edits) for the arrangement cases;
the scenario `rune-q050-509` in `plans/rune-review-scenarios.json` (search for an installed sound, add
it, place and move a clip, resize and duplicate it, mute it, undo/redo, then play/render); and the two
reference snapshots made with `--snap --settle-ms 8000` (the browser searching `bass`:
`--commands` with `browser.search bass`; the arrangement of `composed.mmpz` zoomed in, with real
waveforms and the MIDI clip). A real-device session for "hear it" must be arranged separately and safely.

## Piano roll: note editing on the engine's notes (Q050-510)

Open a MIDI clip with a double-click, P (with the clip selected) or the inspector's button; the roll
shows the engine's notes of that clip (`note.list`, the replies, other clients' events), the clip's
bounds (shaded outside, its end named), the song's grid at the current snap, a name on every C, and
the velocity lane. It follows the clip when another client moves or resizes it, and closes with a
notice when the clip is deleted (by an undo, a redo or another client). `app/src/roll.rs` is the view
and its gestures, `app/src/roll_edit.rs` the keyboard, menu and field edits, `app/src/roll_tests.rs`
and `app/src/real_roll_tests.rs` the evidence.

- **Edits** (pointer / keyboard / Notes and Edit menus / inspector): add (click an empty cell; drag right
  to set the length; N at the playhead), select (click, Shift- or Ctrl-click adds or removes, Shift-drag
  a box, Ctrl+A; Enter on a focused note), move (drag; Left/Right a grid step, Shift+Left/Right 1/48 beat;
  Up/Down a semitone, Shift+Up/Down an octave), resize (either edge; `[`/`]`), delete (Delete,
  right-click), duplicate (Ctrl+D), velocity (lane drag: a selected note's bar moves every selected note
  by the same amount; steppers; typed), cut/copy/paste (Ctrl+X/C/V; the clipboard is the UI's: the
  engine's follows its own note selection), quantise (Q), the inspector's typed pitch (C4, F#3, 60),
  start (bar.beat.tick), length (1/16, 0.5 beats, 1 bar) and velocity (1..127). Escape cancels a drag:
  nothing is sent.
- **One grid rule with the arrangement**: a drag snaps the note's SONG position to the nearest grid line,
  a nudge goes to the next line (`App::grid_step`), a typed value is taken as typed (a note in a clip that
  starts off the grid lands on the arrangement's lines). G turns snap off, Alt bypasses it for one drag.
- **Bounds**: notes stay inside their clip and the key range (0..127); a drag or key that would leave is
  held at the edge and the status says so; a typed value outside is refused with the reason, never
  clamped. (The engine itself accepts a note past its clip's end and keeps the clip's length: measured.)
- **Protocol: committed at the gesture's end, not streamed.** The engine journals every `note.edit` as an
  undo step of its own: it declares no coalescing for it (`control.undo_depth`'s `coalescing.commands`),
  measured 30 streamed calls = 30 undo steps, and its journal keeps 100. A streamed 600-frame drag (snap
  off) sent 502 `note.edit`s and pushed older history out of the journal (depth grew 51 to the cap). So a
  note gesture is held in the UI (shown at once, nothing sent) and committed once: a move, transpose,
  resize, quantise or velocity change of any number of notes is ONE `note.edit` and ONE engine undo step;
  a paste or duplicate one `note.add_many`; a cut or multi-delete one `note.remove_many`; the contract's
  §2.3.2. `ZENE_STREAM_NOTES=1` streams for measurement, one `note.edit` per clip in flight, the newest
  values replacing what waited.
- **The store** applies an own note edit from its reply (the engine refuses out-of-range values rather
  than clamping, keeps note ids through `note.edit` and names new ones in `note.add`'s reply: measured)
  and skips its event, so own edits reread nothing; another client's note event rereads that one clip's
  notes. A `note.edit` that changes nothing after rounding answers `edited: 0`, sends no event and makes no
  undo step: its overlay goes at the reply and the history does not count it (its Undo says there is
  nothing to undo instead of unwinding an older edit).
- **Undo and redo** are the engine's (`zene_history`); note ids survive them (a removed note comes back
  under its id: measured), so the selection stays on the same notes; a note no longer there is dropped
  from the selection and the status says how many.
- **Audition** (A): `transport.audition_start {position, track}` (play the clip's track alone from the
  selected note) and `transport.audition_stop`; the engine has no single-note preview. The state shown is
  the engine's answer; the demo says audition is not available. Nothing is ever called audible.
- **Accessibility**: notes are focusable `list-item`s named "Note C4 at bar 1 beat 2" with the value
  "C4, starts 1.2.000, length 1/8, velocity 100"; selection and focus differ; the roll is a named grid.
- **Velocity units**: 1..127 in the UI, the engine's 0..200 (100 = full) at the view edge; engine values
  above 100 show as 127 and are not written back unless edited.

Measured (2026-11-28, engine `0.4.0-alpha.8818+fac498f`, Dummy device, debug build unless stated, a loaded
20-core machine, load average 25-28): every edit step's `note.*` ack p50 0.40 ms, p95 0.70 ms (19 steps), each
exactly one engine undo step, 0 differences against `note.list` after each of 57 steps (edits, the undo walk
to the empty clip, the redo walk); another connection's note edit shown in 2 frames (3 of 3); a 600-frame
drag: one `note.edit` (ack 1.7-45 ms across runs), UI frame p95 7.8-9.3 ms; streamed (snap off): 502
`note.edit`s, ack p50 0.20 ms, p95 0.99 ms, max 4.8 ms. 2,000-note clip on the engine: 32 notes built on
screen, open 8.4 ms, scroll/zoom p95 11 ms, 600-frame drag p95 10.7 ms; streamed `note.edit` ack p50 0.21 ms,
p95 14.3 ms, max 118 ms (the engine re-sorts the clip's 2,000 notes per edit). Release build, demo model
(`perf_piano_roll_2000_notes`): open 3.6 ms, scroll/zoom p95 1.9 ms, a one-note drag p95 1.3 ms, all 2,000
notes dragged p95 1.9 ms. Offline renders of the edited clip (eight A3 notes): 35 of 35 windows non-silent,
peak -3.9 dBFS; an octave up halves the autocorrelation period (18.2 ms to 9.1 ms, ratio 2.0). Save and
reopen in a fresh engine: the clip's notes equal the UI model. Evidence: `$ZENE_ENGINE_EVIDENCE/real-roll/`.

Not done here: Shift-click extending a range (Shift-click adds one note), a note context menu, the
engine's own clipboard and note selection (UI-side instead), streaming as the default (see above), MPE,
probability and the other `note.edit` fields beyond position, length, key and velocity.

**Terra human-use review (Q050-510): PENDING TERRA, not run** (skipped by the owner on 2026-11-28 while
Terra is reworked; it is not passed). What it needs: a perf build of this branch; the fixture `roll.mmpz`
the real-engine test saves (`$ZENE_ENGINE_EVIDENCE/real-roll/roll.mmpz`: a TripleOscillator track with a
two-bar MIDI clip of eight A3 notes); the launch line `zene-rune --engine-bin $B --engine-sandbox --project
roll.mmpz --engine-log-dir DIR` (Dummy device; a real-device session for "hear it" must be arranged
separately and safely); the scenario `rune-q050-510` in `plans/rune-review-scenarios.json` (open the clip,
add and move notes, change length and velocity, undo and redo, then play/render); and the two reference
snapshots made with `--snap --settle-ms 8000 --size 1366x768 --scale 1` on that fixture: the piano roll with
the notes selected and the velocity lane (`--commands` with `window.note_editor_set 10` and `select.all`;
10 is the clip's id when a fresh engine opens the file) and the same clip in the arrangement
(`select.clip 10`).
## Mixer, routing basics and effects (Q050-511)

With an engine the mixer is the engine's: strips are its channels (the Q050-507 rule: a track has a
strip when it alone feeds a non-master channel; the master, buses and shared channels are strips of
their own), and every control shows engine state, including another connection's changes, undo and
redo, and refusals (optimistic, reverted with the engine's reason).

- **Strips** (`app/src/mixer.rs`, the dock's Mixer tab): name, pan, volume fader with its dB value,
  meter (the engine's post-fader RMS from `mixer.meters`, at display rate from that one read), mute,
  solo, a clip light `C` (the engine's latched clip and held pre-fader peak; pressing it is
  `mixer.clear_clips`, meter state with no undo step), the effect count (`2 FX, 1 off`), the output.
  `Add` makes an empty channel. Past 48 strips only those near view are built (U8), with the new
  controls (`perf_mixer_frames_with_moving_meters_and_a_fader_drag`).
- **Gestures**: a fader drag (Shift for fine moves; double-click resets to 0 dB, one undo step), arrows
  on a focused fader (1 dB) or pan (5%), and typed entry in the inspector (`Type dB`: -60..+6 or `-inf`;
  `Type pan`: C, 30L, 30R, -100..100; a value out of range is refused with the reason and the text kept,
  never clamped). Faders and pans STREAM: at most one request in flight per control, a newer value
  replaces a waiting one (`zene_sync::Sync::streamed`), and the engine merges a same-command
  same-channel run inside 400 ms into ONE undo step; a fader held still during a drag is sent again
  every 250 ms so the drag stays one step (`ZeneEngine::keep_run`). Two separate drags less than 400 ms
  apart are merged by the engine; the UI's history absorbs the earlier step (Q050-509's rule).
- **Mute and solo** are one command path from the strip, the track header, the inspector and the M/S
  keys. The engine's track solo is exclusive (soloing one unsolos the others) and mutes the other
  tracks *by solo*: M shows the track's own mute (`muted_own`), and a track silenced by another's solo
  shows that apart (`BY SOLO` on its strip, a dimmed name, the mute button's name says whose solo, a
  line in the inspector), from the engine's `muted_by_solo`. A channel's (bus, master) mute and solo
  are `mixer.set_many`; the engine's channel solo is exclusive too and rewrites other channels' mutes,
  shown as the engine reports them.
- **Channels and routing** (inspector): `Give it its own channel` for a track on the master or a shared
  channel (`mixer.add_channel` then `track.set_mixer_channel`: two engine undo steps, one Undo); `Feeds`
  steps the track through every channel, the master included (`track.set_mixer_channel`, one step);
  `Sends to` lists the channel's sends with amounts (read only); `Remove this channel` on a bus strip
  (its tracks go to the master). Rename is the inspector's name field (`mixer.rename_channel` for a bus
  or the master).
- **Effects** (`app/src/fx_panel.rs`, inspector): the selected strip's device chains from
  `dsp.get_state`, the track's own effects and its channel's inserts. `Add` opens the engine's effect
  list (`plugin.list {kind: effect}`; an entry the engine cannot load is listed with its reason and
  cannot be picked); each device has On/Off (`plugin.bypass`), earlier/later (`plugin.move`), its
  parameters and remove (`plugin.unload`; Undo puts it back with its settings). Each action is one
  engine undo step; the chain follows other connections (`plugin.*` events reread that chain) and
  undo. The parameter list (`fx_panel::params`: values in the engine's range, steppers by the engine's
  step, `plugin.param_set`, refused outside the range) is the seam Q050-515 replaces; no editor windows
  are made here.
- **Accessibility**: the mixer is a region named Mixer (F6 reaches it), each strip a group named
  "<name> channel strip", a fader says "-6.0 dB", a pan "pan 20% left", M/S/C carry the strip's name
  and pressed state, the clip light says the held peak; every focusable node has a name (tested).

Not in this unit (contract items left open): a send's level, creating or removing sends and returns
(`mixer.send_*`, `mixer.create_return`), routing a channel's output to a bus (`mixer.route_to` adds a
send beside the master rather than replacing it), the channel's strip settings (`mixer.set_strip`:
trim, width, polarity, meter mode), the solo mode switch (`mixer.solo_mode`), arm/monitor on strips,
track colour (`track.set_color` takes `#rrggbb`; the UI palette is not mapped), typed parameter entry,
effect presets and racks, and Shift+arrow fine steps on a focused fader (Rune does not pass Shift to a
slider's step handler; fine values go by Shift-drag or typed entry).

Measured on the real engine (`real_mixer_tests.rs`, 2026-11-28, Dummy device, debug build, engine
`0.4.0-alpha.8818+fac498f`): 26 steps compared with the engine read afresh on a second connection, 0
differences each; own channel = 2 engine undo steps, 0 after one Undo; a 600-frame fader drag sent 397
`mixer.set_volume` (acks p50 0.51 ms, p95 0.87 ms, max 2.0 ms), ONE engine undo step, final value equal
to the engine's (-21.1 dB); UI frames p50 7.1 / p95 8.2 ms during the drag and 4.3 / 5.3 ms while
playing with meters moving; telemetry while playing 81 KB/s in, 6.5 KB/s out, 124 requests/s. Offline
renders of bars 1-2 with only track A sounding (`$ZENE_ENGINE_EVIDENCE/real-mixer/*.wav`, never called
audible): -6 dB on the fader measured -6.000 dB in RMS; pan hard left: right channel digital silence
(left -8.2 dBFS RMS); mute: silent; an inserted Amplifier at 100% changed nothing (0.000 dB), at Volume
50% -6.021 dB, bypassed 0.000 dB; each undo returned to the previous render's level; A and B routed
into a new channel and that channel muted: silent; save and reopen: the same render (0.000 dB).
Tolerance 0.2 dB (the fader and the Amplifier are linear gains on a deterministic offline render; the
measured error is under 0.001 dB). Headless (`cargo test perf_mixer`, debug, this loaded machine): 201
strips, 24 faders built, meters p95 3.1 ms, fader drag p95 5.8 ms.

Engine behaviour found here (measured on `e4b9b1a` and `fac498f`): `track.set_mute {muted: true}` on a
track another's solo silences does not keep the track's own mute (`muted_own` stays false), and
`{muted: false}` un-mutes it while the solo stays on; undoing an unsolo (`control.undo` after
`track.set_solo {solo: false}`) restores the solo flag without muting the other tracks again;
`mixer.get_state` has no `muted_by_solo` for channels (a channel muted by another channel's solo cannot
be told from one muted by the user); `mixer.route_to` adds a send at unity beside the existing one;
`plugin.load` takes only the catalogue's `dev-<n>` (a plug-in key is refused). The link rereads the
track list after every `track.set_mute` event so the UI shows what the engine did.

**Terra human-use review (Q050-511): PENDING TERRA, not run** (skipped by the owner while Terra is
reworked; it is not passed). What it needs: a perf build of this branch; the fixture `mix.mmpz` the
real-engine test writes (`$ZENE_ENGINE_EVIDENCE/real-mixer/mix.mmpz`: A, B and C, instrument tracks
with a note on every beat of bars 1-2, on the master) for balancing two sounding tracks; the launch
line `zene-rune --engine-bin $B --engine-sandbox --project mix.mmpz --engine-log-dir DIR` (Dummy device:
a safe real-device session must be arranged separately for "hear it"); the scenario `rune-q050-511` in
`plans/rune-review-scenarios.json` (balance two tracks, mute/solo, insert and bypass an effect, compare
renders); and the two reference snapshots made with `--snap --settle-ms 8000` on a four-track fixture
with channels of their own: playing with an effect chain shown (`--commands` with `select.track` and
`transport.play`), and a strip silenced by another track's solo.

## Project files, history and recovery (Q050-512)

**File menu** (`app/src/project_file.rs`, `file_ui.rs`, `zene_file.rs`): New (Ctrl+N), Open (Ctrl+O: a
path field and the engine's recent list), Save (Ctrl+S; Save As when the project has no file),
Save As (Ctrl+Shift+S), Revert to Saved. All are `project.new`/`project.open`/`project.save` on the
engine, queued after the frame's edits (a Save after an edit includes it) and never waited for; the
title and the menu bar say "Saving ..." meanwhile (a save holds the engine's control thread: 0.7 s on
the 107-track `unfa-Spoken`, measured; UI frames stayed under 18 ms). Questions: unsaved changes
before New/Open/Revert (Save / Don't Save / Cancel; Save As when unnamed), replacing an existing file
(names it; Cancel writes nothing), Revert. Save As adds `.mmpz` to a name without a project extension
(the engine writes `<name>.mmpz` but reports `<name>`, measured). A failed operation changes nothing,
drops what was queued after it, and the status says the engine's reason plus what the link can see
(permission denied, a missing or read-only folder: the engine words every read failure "could not be
read or parsed" and every write failure "refused to write"). After an open, `project.missing_assets`
lists files the project uses that are not on disk (relinked in Project > Media, W5). A partial session (opened
by another client with `sections`) is refused by the engine on save, with its reason. Paths are typed, or
picked with the system file dialog (Browse..., W5).
The close question offers Save As with a path field for a project that was never saved (that one
call still waits, at exit only, as Save and close already did).

**The one dirty rule** (`zene_link::ProjectInfo::modified`, shown by `FileInfo`): the engine's
`modified` flag OR any `project_changed` event since the last save/open/new (another connection's
included) OR an edit of this UI still unanswered, EXCEPT `transport.seek` (journalled, not saved).
The engine's flag alone misses tempo, mute and clip edits. Real engine: notes, clip move, tempo,
mute, own channel, loop, volume, pan, effect insert and parameter each made it dirty and a Save made
it clean; a seek did not.

**History is the engine's journal** (`app/src/zene_journal.rs`): a mirror of the engine's undo stack
built from its events (the journal's order): this UI's steps are named as the UI named them and
undone whole (`zene_history.rs`), another connection's are named after their command ("Rename Track
(another connection)") and undone one engine step at a time, a seek is "Play-Head Move". Enabled state
is the engine's `control.undo_depth` (`can_undo`/`can_redo`); the Edit menu shows the engine's counts,
its 100-step bound and how many steps it evicted. Open and New empty the history (the engine's too);
an open over unsaved changes leaves one engine step, "Undo Open", that puts the displaced session
back. After a reconnect the order is unknown: Undo goes one engine step at a time ("the engine's last
step") until new steps are recorded. The demo keeps its snapshot undo; with an engine no project copy
is kept. There is no history panel (the contract has none).

**What the user sees for save-then-undo**: Undo stops at the last save, and the menu says so. Measured:
undoing a file's FIRST save is refused (`irreversible`) while `control.undo_depth.can_undo` says true;
undoing a later save does not undo an edit: it puts the previous revision back on disk, records that
as a new step (`project.restore_revision`) and leaves `modified: false` although the session and the
file now differ; a redo walk across it then dropped a redo step. So Rune does not send Undo across a
save. Edits made after the save can be undone; Redo of steps undone before the save still works.

**Recovery copies** (`app/src/zene_recovery.rs`): serve mode has no autosave. `project.handoff {dir}`
writes a copy of the session in the product's format (project file, its media under `media/`,
`HANDOFF.json`) with no journal step, no event and the file name and `modified` untouched (measured).
While there are unsaved changes, a copy is written every 120 s (`ZENE_RUNE_RECOVERY_SECS`), never during
a gesture, into `<recovery dir>/<project>-<hash>/` (`--recovery-dir`, `ZENE_RUNE_RECOVERY_DIR`, the
sandbox for `--engine-sandbox`, else `$XDG_STATE_HOME/zene-rune/recovery`, on Windows `%LOCALAPPDATA%\zene-rune\recovery`), swapped in whole; Rune adds
only `recovery.json` (original file, time). A save or Discard on close deletes it; media over 256 MiB
turns copies off for that project (said). After an engine restart (or at start-up) a copy newer than
the file is offered: open it (Save then asks where, suggesting the original), not now, or delete it.
A copy holds the engine's control thread like a save (0.85 s on an 8-track project with samples).

**Measured** (real engine `0.4.0-alpha.8818`, Dummy device, debug build, `real_file_tests.rs`, evidence
`metrics.json`): save 21-219 ms on the composed project, 712 ms on `unfa-Spoken`; open 101-145 ms on
small shipped projects, 573 ms Ashore, 5.4 s `unfa-Spoken`; longest telemetry cycle during the big save
679 ms (meters pause; expected). Seven shipped projects open with 0 differences between the UI and the
engine. A Rune save of Ashore (one track renamed) differs from the engine's own copy of the same
session only in that track, the section digests and the provenance journal. A renamed sample clip's
name was NOT kept after save and reopen by `0.4.0-alpha.8818`; on the rebuilt `0.4.0-alpha.8823` it is
(the real-engine test reports which it saw and passes either way).

**Terra human-use review (Q050-512): PENDING TERRA, not run** (the owner skipped it on 2026-11-28 while
Terra is reworked; it is not passed). What it needs: a perf build of this branch with
`--engine-bin --engine-sandbox`, the scenario `rune-q050-512` from `plans/rune-review-scenarios.json`:
create or open a project, clip/note/mixer edits, undo and redo (check each name against what changes),
save, close Rune, reopen, and confirm the song, the title's saved state and the Undo/Redo controls are
truthful; also: save then Undo (the menu must say it stops at the save), a second client's edit (named
as theirs), kill the engine (the status says what was lost, the recovery copy is offered).

## Render and export (Q050-513)

**File > Render / Export...** (Ctrl+Shift+R; `app/src/export.rs`, `export_ui.rs`, `zene_link::export`,
`zene_link::media`) asks, in a modal question, for: the format (WAV, FLAC, Ogg, MP3: the engine's
`render.render` schema, read once per connection when the question first opens; ~0.86 MB, so not at
start-up), what to render (the whole song, the loop region, or typed bars, with the length the file
should have and how it was worked out), the engine's render preset (sample rate, bit depth, stereo mode:
`export.preset_list`/`export.preset_apply`), and the file (a full path; the extension follows the format;
Rune refuses a relative path, a missing or unwritable folder, a folder, or a name whose audio extension
is another format's, before anything is sent). A file that exists is replaced only after a question that
names it, and only once the render has finished: a failed or cancelled render leaves it as it was (the
engine stages the render beside it). Script lines: `render.open`, `render.format F`, `render.range
song|loop|A B`, `render.path P`, `render.preset NAME|-`, `render.start`, `render.replace`, `render.cancel`,
`render.close`, `render.status`.

- **Non-blocking, as the engine works.** `render.render` answers only when the engine's render child
  ends, and the connection that sent it gets nothing else first (docs/RENDER-CHILD-WAIT.md). So each
  render opens a connection AND a thread of its own; the commands connection, telemetry and the UI's
  frames never wait. Editing and the transport go on during a render (they edit the session; the render
  is of the session as it was when sent).
- **Progress is what is observed, never invented.** A card above the status bar shows the task's name
  (`Render <file>`, the engine's title), its phase (sent; the engine's task N running, read from
  `task.list` every 250 ms on the commands connection; checking the file), the time so far, and "the
  engine reports no percentage for a render" (its task's `progress` is -1). Cancel sends `task.cancel`
  as soon as the task is known. The outcome is announced once in the status line and stays on the card
  until dismissed (File > Render Status shows it again). One render at a time; a second is refused.
- **A file is believed only after it is read back** (`zene_link::export::inspect`): it exists, is the size
  the engine reported, its SHA-256 equals the engine's (an older file of the same name is never taken for
  this render), it is not older than the render, its container is the format asked for, its header length
  (WAV, FLAC STREAMINFO, Ogg Vorbis' last granule; MP3 is not read and the card says so) is the expected
  one within 50 ms, and for WAV the sound is measured (peak, RMS, 100 ms windows above -60 dBFS). Outcomes:
  rendered and checked; rendered but SILENT (said, with what to check); failed (the engine's reason);
  cancelled; not usable (the engine said success but the file is not what it said). None of the last
  three is ever shown as success.
- **Expected length**: a range is its ticks at the song's tempo; the whole song is rendered to the bar
  after the last clip's end (measured: a song ending exactly at bar 4 renders 5 bars, one ending inside
  bar 8 renders 8). It assumes one tempo and 4/4 (the store has no metre or tempo map): another would
  show as a length mismatch, which the card words as such.
- **Render presets are a project undo step in the engine** (measured: `export.preset_apply` and
  `export.preset_add` each add a journal step and a `project_changed` event, so they count as unsaved
  changes). The question says so, and Undo names the step "Render Preset" (`Journal::sent_other`) and
  undoes it one engine step at a time. Creating presets is not in the UI (another client's
  `export.preset_add` appears in the list).

Measured on the real engine (`real_export_tests.rs`, `0.4.0-alpha.8823+a400ea3`, Dummy device, debug build,
this loaded machine; evidence `$ZENE_ENGINE_EVIDENCE/real-export/metrics.json` with every report, the
engine's replies and an independent re-read of each file): the 5-bar song as WAV 9.996 s (expected 10.000),
80 of 100 windows with sound, peak -2.7 dBFS, the engine answered in 0.40 s; the loop 3.9996 s; bars 1-2 as
FLAC and Ogg 3.9996 s from their headers, MP3 recognised (`ff fb`); a 66 s song with 24 more busy tracks
rendered in 3.3 s, its task seen running 0.30 s after Render, a UI rename reached the engine 39 ms after
it was made while the render ran, UI frames p50 7.5 / p95 12.2 / max 22 ms during it; a cancel answered in
0.32 s ("the render was cancelled from the task list"), the old file kept, the engine's task `cancelled`;
muted tracks: 0 of 40 windows with sound, said; preset "Hi 48k" chosen in the UI gave a 48,000 Hz file,
and Undo restored 44.1 kHz.

Engine behaviour found here (reproductions in the Q050-513 report): the render child is started without
the engine's `--config` (`controlRenderCliArguments`), so a sandboxed engine's renders read the build
tree's `.zenestudio.xml` and wrote safe-start, session and crash-report markers into the user's real
`~/Documents/Zene Studio` (seen: a later child reported "Safe-start mode" from such a marker); once, a
render to a read-only folder crashed the child (`corrupted double-linked list`, exit 6, 4.7 s) and one to
`/proc/x.wav` exited 11, where five later runs failed cleanly (exit 1, 0.25 s); the engine writes the asked
format whatever the file name says (FLAC bytes in `x.wav`) and gives a name without an extension none;
`export.preset_apply` is journalled as a project edit; `task.list` keeps finished renders and a render's
`progress` is always -1; `control.commands_list` has no filter (0.86 MB to learn one enum). Rune checks
the destination itself, so users do not reach the unwritable-folder and extension cases.

**Terra human-use review (Q050-513): PENDING TERRA (skipped by owner 2026-11-28)**, not run and not passed.
What it needs: a perf build of this branch; the fixture `export.mmpz` the real-engine test saves
(`$ZENE_ENGINE_EVIDENCE/real-export/export.mmpz`: Notes, a note on every beat of bars 1-4, and Silent, each
on a channel of its own, tempo 120, the loop on bars 2-3); the launch line `zene-rune --engine-bin $B
--engine-sandbox --project export.mmpz --engine-log-dir DIR` (Dummy device: "compare audible content"
needs the rendered file played on a safe real device, arranged separately); the scenario `rune-q050-513`
in `plans/rune-review-scenarios.json` (render the edited project, open or inspect the file and compare
its length and content, cancel a render, try an invalid destination); and the two reference snapshots made
with `--commands ... --settle-ms 8000 --snap --size 1366x768 --scale 1` on that fixture: the question
(`render.open`, `render.format flac`, `render.range loop`, `render.path P`) and the finished card
(`render.open`, `render.path P`, `render.start`). A render short enough to finish before Cancel can be
pressed is likely on small projects (0.4 s); use a longer project for the cancel case.

## Recording and take preservation (Q050-514)

With an engine, audio tracks record (`app/src/zene_record.rs` the engine side, `record_ui.rs` the
controls, `record_model.rs` the data and its rules). Every state shown is the engine's answer; state
is written out, never left to colour alone.

- **Controls**: R on an audio track's header arms it (`track.set_arm`, as the product's own arm
  button); the dock's **Record** tab (View > Recording) lists each audio track with Arm, monitoring
  Off / Auto / In (`track.set_monitor`; what each means is written beside it), the armed route's input
  level (`meter.inputs`) and its backup file; the input device and what it captures; the takes of
  this session; and interrupted recordings. Record / stop: the transport bar's dot button or R (it
  says REC while a pass runs; Space and Stop end a pass too). Instrument tracks are refused with the
  reason (MIDI recording is not built here).
- **The input, in words** (`audio.device_list`, `record.input_get_state`): a real input ("Input open on
  ALSA (hw:1): 2 channels at 48000 Hz; a take records inputs 1/2"), the Dummy device's loopback test
  fixture ("not a microphone or line input: regression evidence, not recording proof"), or nothing,
  with the reason (the Dummy device has no input; a device that refused, with its own message). With
  no input Record is refused and nothing is made. The device and the stereo input pair a take records
  (`audio.device_set`, `record.input_set`) apply at the engine's NEXT start, and the panel says so; the
  engine does not switch a running device and Rune never pretends it did. Restart Engine reopens the
  last saved file.
- **A pass** (`Phase`: Preparing, Recording, Landing): an empty one-bar audio clip at the play head on
  every armed audio track (`clip.add`), armed for the pass (`clip.set_record`), then `transport.record`.
  When the engine stops (anyone's stop), it lands each take in its clip (latency-compensated) and says
  nothing: Rune reads each clip back (`clip.get_state` frames, rate, channels; `sample.peaks` level),
  fits the clip to the take, and **keeps the take as a WAV file** (`clip.consolidate` over the take's
  region, into `<project> takes/` beside the project file, or `ZENE_RUNE_TAKES_DIR`, else
  `$XDG_STATE_HOME/zene-rune/takes` (`%LOCALAPPDATA%\zene-rune\takes`) for a project never saved; never the temporary folder; names
  never reused). The take is then named in the panel and the status line: track, bar and beat,
  length, frames, rate, channels, peak, file; a take whose peak is below -90 dBFS is called SILENT, one
  with no frames EMPTY. Why a file: measured on the engine, a take held only in the session's memory
  is left out of `render.render`, and after an undo and redo of its recording out of `project.save`
  too (engine gaps 2 and 3 below). If other clips overlap the take's region it is not consolidated
  (that would merge them) and stays in the project as recorded.
- **One undo step**: the clips, their arming, the fit and the file are one UI step, "Record Take"
  (`zene_history` `followed`), undone whole. The engine's redo of a recording redoes neither the fit
  nor the file and leaves the take in memory only (gap 3): after any undo or redo Rune reads each
  take's clip again and names a take "held in memory only: a save would NOT keep this take", with
  **Keep as file** (fit + consolidate again, one UI step, "Keep Take as File").
- **Interruptions**: a disarm during a pass is refused (the take and its backup end together); a
  dropped connection keeps the pass (on reconnect `transport.get_state` says whether it still runs); a
  pass that was still starting when the connection dropped is said not to have started. A killed or
  crashed engine: the supervisor restarts it with the last saved file; the takes of the running pass
  are said to be gone; the saved takes are found again (by track name, as a restarted engine renames
  its tracks); the engine's interrupted captures (`record.recovery_get_state`: the route's journalled
  backup file) are offered: **Place on new track** (`record.recovery_place`, one undo step) or **Keep
  file only** (`record.recovery_discard`: the offer goes, the file is never deleted). Closing the
  window during a pass stops it first, so the takes land before the unsaved-changes question.
- **Bounds and the realtime rule**: the engine's 64 record routes are its own bound; arming a track
  past the 64th is refused with the engine's sentence, as is a take file it cannot open. Rune adds
  nothing to the engine's audio path. It reads nothing while nothing is armed; with a track armed or a
  pass running, `meter.inputs` every 100 ms, `record.get_state` every second and `record.remaining`
  every 5 s (measured: 9.5 requests/s armed, 9.9 while recording).
- **Monitoring with the loopback fixture**: what the engine plays comes back as its input, so
  monitoring the armed track (Auto or In) feeds the take back into itself (measured: peaks at +10 dBFS
  within seconds). The real-engine test keeps monitoring Off while it records.

**What is and is not proven here.** Every test runs the engine on the Dummy device: no sound, no audio
or MIDI hardware. `real_record_tests.rs` records through the engine's own deterministic capture
fixture, `LMMS_DUMMY_LOOPBACK=1` (R2.2: each rendered period fed back as the capture input), so a take
holds exactly what the engine played: the whole record path is exercised (arm, monitor state,
capture, landing, fit, the file, undo/redo, save/reopen, interruption and recovery), but **no real
input device was used: this is not proof that a microphone or line input records**. A real capture
path (ALSA, JACK) with a safe signal source on each claimed platform remains for a separate, safe
session (Terra, below). Without the fixture, Record is refused (the second real-engine test). A disk
filling up mid-take is not simulated (the engine refuses `/dev/full` at arm time, measured); the
engine's `write_errors` counter is shown per route and said when it rises.

Measured (real engine `0.4.0-alpha.8823`, Dummy device with the loopback, debug build, this machine,
`$ZENE_ENGINE_EVIDENCE/real-record/metrics.json`): a 2.5 s take, 112,384 frames at 44.1 kHz, 2 ch, peak
-2.7 dBFS, clip fitted 192 to 245 ticks and kept as a 112,547-frame WAV; stop to take named 285 ms;
offline render of the take alone equals Tone alone (0.00 dB RMS, 26 of 26 windows non-silent); after
save and reopen in a fresh engine with no fixture the take has the same frames, length and peak and
renders the same (0.00 dB); one UI undo removed the pass's 3 engine steps and the redo brought the
take back (held in memory only, kept as a file again from the panel); the engine killed during a pass
restarted with the saved file, both saved takes found again, the 10.9 s backup of the route offered and
placed on a new track. UI frames p50 3.0 / p95 3.8 ms armed, p50 3.7 / p95 7.1 ms recording.

Engine behaviour found here (measured on `0.4.0-alpha.8823`; proposed as engine items, not fixed here):

1. **`track.set_arm {file}` overwrites an existing file without a word.** Arm a sample track with
   `file` naming an existing 1,004-byte file, disarm: the file is 44 bytes (a fresh WAV header). Rune
   never passes `file` (the engine then names a new file per arm: `zene-take-trk59-1.wav`).
2. **`render.render` leaves out a take held in the session.** Record a take (loopback), mute every other
   track, `render.render` over the take: 0 non-silent windows, while `clip.get_state` reports its
   111,872 frames. After `clip.consolidate` (a file-backed clip) the same render matches the source.
3. **After an undo and redo of a recording, `project.save` drops the take, and the redo drops the
   steps after it.** `clip.add` (sample track), `clip.set_record true`, `transport.record`, stop,
   `clip.resize`; `control.undo` x3; `control.redo` x3: the third answers `redone: false` (the resize is
   gone) and the clip is 192 ticks again; `project.save`: the saved file has no `<sampleclip>` for it
   although the live session still has its frames. Without the undo and redo the take is saved.
4. **A take lands with no event**: the transport's stop emits none, so a client must read the clip.
5. **The route capture runs whenever a track is armed, not only while recording**, mono (the route's
   input channel), while the clip's take is the stereo bus pair: the backup file grows while armed
   (about 132 KB/s at 44.1 kHz) and the file a crash recovery offers covers the whole armed period, not
   just the pass. The route's default input channel is the route's index clamped to the input width
   (route 5 records input 2): Rune passes the pair's first channel explicitly.

Not built in this unit (contract items left open): MIDI recording (`track.set_midi_arm`), punch in and
out, count-in, pre-roll and the record modes (`transport.record_options`), loop recording, take lanes
and comping (`comp.*`), retrospective capture, a per-track input channel choice (the route follows the
pair's first channel), input gain, latency measurement, sampler capture, and the restart that applies
a new device (the existing Restart Engine does it, after a save).

**Terra human-use review (Q050-514): PENDING TERRA (skipped by owner 2026-11-28)**, not run and not
passed. What it needs: a perf build of this branch; a machine with a real input and a SAFE signal
source (a line-level generator or a recorded file played into the input at a low level, monitors at a
low level or headphones; no live microphone near speakers: monitoring In or Auto with speakers feeds
back); the engine started WITHOUT `--engine-sandbox`, with a config naming the real device
(`--engine-config XML`, or choose the device in the Record panel, save, Engine > Restart Engine); the
scenario `rune-q050-514` in `plans/rune-review-scenarios.json` (select the device, arm and monitor a
track, record a short signal, stop, save, reopen, verify the take plays back); the fixture
`$ZENE_ENGINE_EVIDENCE/real-record/song.mmpz` (Tone, A4 on every beat of bars 1-4; Vox, an empty audio
track); and the reference snapshots made on that fixture with the loopback fixture
(`LMMS_DUMMY_LOOPBACK=1 zene-rune --engine-bin $B --engine-sandbox --project song.mmpz --commands cmds`,
`cmds` = `view.record`, `record.arm 59`): the panel with Vox armed, and a scripted pass (`--script` with
an R key at 0.5 s and again at 3.4 s, `--frames 330 --out frames/`) during recording and after the
take landed. Platform, device, backend, capture state (`record.input_get_state`) and the resulting take
(frames, file, a render of it) must be recorded for each claimed platform.

## Plug-in editors and parameters (Q050-515)

Every device has two ways in, shown in the inspector under the selected strip (`app/src/plugin_panel.rs`;
rules in `app/src/plugins.rs`, engine side in `app/src/zene_plugins.rs`, parsing in `link/src/editors.rs`):

- **The generic parameter list** (built-ins included, which have no editor of their own): an instrument
  track's instrument first (`Instrument: <name>`, its parameters behind the sliders button; the store reads
  `dsp.get_state`'s `instrument`, id `inst`), then each effect's (the device's sliders button). Each parameter
  shows its whole name and value in the engine's own range and step; a slider (drag; arrows on the focused
  slider step by the engine's step; Shift-drag is fine), minus and plus buttons (one step, a single-pointer
  alternative to the drag), the value (press it to type one: checked against the range, a refusal keeps the text
  and says why, never clamped), an On/Off switch for a boolean, and read-only parameters (a plug-in's meter)
  shown, never written. Past 8 parameters a name filter appears (`param.filter TEXT`).
- **The plug-in's own editor** (hosted CLAP, VST3): `Open editor` / `Bring to front` / `Close editor` under its
  parameters. The editor is a native window of the ENGINE process (`plugin.editor_open`). When Rune's window is
  an X11 window (X11, or XWayland) it is made transient for it (`parent`: the window manager keeps it above
  Rune; focus moves both ways); otherwise it is asked to stay on top (`on_top`). An editor asked for by a command
  script before Rune's window exists waits (at most 5 s) for the window's id. The state line says what the
  engine says: open beside Rune or on top, opening, closed from its own window, closed with its device or
  project, the engine's refusal (a built-in: "this plug-in has no editor of its own"), or that the engine has no
  editors and why (`control.ping`'s `editors_reason`; start Rune with `--engine-editors`).

`--engine-editors` (with `--engine-bin`) starts `zene --engine --editors` on Qt's xcb platform (a sandbox's
`offscreen` is replaced); the engine decides, from the DISPLAY Rune has, whether editors can open. An engine
attached with `--engine` keeps whatever it was started with. Script lines: `plugin.show T P`, `editor.open T P`,
`editor.close T P`, `editor.refresh`, `param.filter TEXT`, `param.type T P INDEX VALUE`.

Rules (the engine is the source of truth):

- Values are the store's: own edits from their replies, other clients' from their events (a `plugin.*` event
  rereads that target's devices). The only UI-side value is the one under a drag in progress.
- **A plug-in's own window changes its parameters with no event at all**, so while an editor is open its
  target is reread (`dsp.get_state {target}`, through the store) every 500 ms; nothing is read while none is
  open (tested: idle reads 0; open, at most 2.5 a second).
- **One undo step per drag.** The engine merges `plugin.param_set` runs (same command, same target, inside 400
  ms). A drag streams: at most one request in flight per parameter, the newest value waiting, a held value
  resent every 250 ms; at the end the last value goes at once and the UI records ONE step. Keys, minus/plus,
  typed values and switches are one step each.
- Editors are interface state: nothing is journalled or saved. The mirror of open editors is rebuilt from
  `plugin.editor_get_state` on every new connection (a restarted engine has none), the replies, and the
  `plugin_editor` event lines (which carry no `seq` and are not project changes).

Measured on the real engine (`real_plugin_tests.rs`, 2026-11-29, `0.4.0-alpha.8823+a400ea3`, Dummy device,
`--engine --editors` on a private Xvnc the test starts; evidence `$ZENE_ENGINE_EVIDENCE/real-plugins/metrics.json`):
11 steps compared with `dsp.get_state` read afresh on a second connection, 0 differences; a key step seen by
the engine in 39 ms; a 61-frame drag sent 60 `plugin.param_set` (acks p50 1.4 ms, p95 2.8 ms, max 13 ms), ONE
engine undo step and one UI step, final value equal to the engine's, one Undo restored it; another client's
edit shown in 45 ms; playing, the TripleOscillator track's channel RMS 0.69, and 0.0 with its three oscillator
volumes set to 0 from the UI (no render: the engine's meters); the VST3 editor open in 142 ms, brought to the
front (same window), closed by button, by another client (seen in 47 ms), the CLAP editor closed with its
device; the Amplifier refused; the last edited parameter is the engine's `automation.last_touched`, takes a lane,
and the lane and the parameters survive save and reopen; a killed engine restarts with the saved file and the
UI shows no editor open.

Beside Rune's REAL window (`ci/editor_check.py --session kwin`, headless `kwin_wayland --virtual` + Xwayland
started through the product's `tests/private_x_display.py`, which refuses any other display): Rune attached
with a script that opens the VST3 instrument's editor; the engine made it transient for Rune's window
(WM_TRANSIENT_FOR, a dialog-type window, the engine's pid); Rune activated, the editor stays above; focus moves
both ways; closed through the window manager, the engine lists none and Rune says "closed from its own window".
6 of 6. `--session xvnc` cannot run Rune's window on this machine (no software Vulkan for Xvnc: "the window's GPU
surface refused its configuration"), so only KWin was run.

```sh
python3 rune/ci/editor_check.py --rune target/debug/zene-rune --zene $B --x-helpers <product>/tests --session kwin --out DIR
```

Not proven here: Wayland-native parenting (a native-Wayland Rune has no X11 id: editors stay on top, and on
native Wayland the engine has no editors at all), Windows (the engine refuses `parent` there; on top only;
unverified), macOS (no cross-process parent; on top; unverified), real third-party plug-ins (only the in-tree
CLAP and VST3 fixtures; Q050-522 ran LSP Compressor by hand), HiDPI, a person's clicks inside an editor.

Engine gaps found here (reproductions in the Q050-515 report): parameters carry no display text, unit or
choice names (TripleOscillator's wave shape is 0..7); a hosted instrument's `dsp.get_state` `display_name` is
the wrapper's (`VST3`, `CLAP`), the plug-in's own name only in `plugin.editor_get_state`; no event when a
plug-in's own window or automation playback changes a parameter (so the panel polls while an editor is open and
does not follow automation during playback); `plugin.editor_open`'s reply names the wrapper too.

**Terra human-use review (Q050-515): PENDING TERRA (skipped by owner 2026-11-28)**, not run and not passed. What
it needs: a perf build of this branch; an engine with editors (`--engine-bin $B --engine-sandbox
--engine-editors`, on an X11 or XWayland session; Dummy device: hearing a parameter change needs a safe real
device arranged separately), a representative native plug-in installed (or the in-tree fixtures through
`plugin.paths_set`), the scenario `rune-q050-515` in `plans/rune-review-scenarios.json` (load a native plug-in
and a built-in instrument/effect, open and focus the native editor, change parameters both ways, save and
reopen, check it is still usable), and the reference images: `rune-with-editor.png` and `rune-after-close.png`
from `ci/editor_check.py`, and two `--snap --settle-ms 8000` shots of the parameter list (an instrument's with
`param.filter osc 1`, an Amplifier's).

## Accessibility, parity inventory and the adoption packet (Q050-516)

- `app/src/a11y_tests.rs`: Rune's accessibility tree (roles, names, states, shortcuts, landmarks),
  keyboard reachability (Tab, F6, modal menus and dialogs that give focus back), discoverability (every
  action in a menu with its shortcut, and in the palette), scaling at the minimum window and WCAG AA
  ratios from the theme tokens; the journey on the fake engine with the keyboard alone. They run with
  macOS's default keyboard setting (Keyboard navigation off): `main` sets `tab_visits_controls` so Tab
  reaches buttons on every platform. No screen reader was used: see the packet.
- `app/src/real_journey_tests.rs` (`ZENE_ENGINE_BIN`): the first session on a real engine, measured
  (start, step times, frame times, memory) and checked for accessibility on real data; evidence in
  `$ZENE_ENGINE_EVIDENCE/real-journey/metrics.json`.
- `parity/`: the inventory against the live control surface, the Qt application's workflows, the
  advertised features and the platforms (`INVENTORY.md`, generated). After a change that sends a new
  command, or a new engine surface: `python3 -I parity/capture_surface.py --engine <zene> --out
  parity/control-surface.json` (sandboxed), edit `parity/classification.json` if a row's class changes,
  then `python3 -I parity/inventory.py build`. The `rune` workflow runs `check` and `selftest`.
- `ADOPTION-PACKET.md`: the recommendation for the owner, the measured evidence against the Phase 0
  budgets, the open blockers and engine gaps, the Terra cases (all NOT RUN) and what switching back
  takes. Nothing in this unit changes the default front end.
- The fake engine's 400 ms undo merge can run on a clock a test drives (`FakeEngine::manual_merge_clock`,
  `advance_merge_clock`); without it, wall time, as the engine.

## Every engine command, and the shell panels (W1)

**The generic command surface** (`app/src/surface_model.rs` the schema, forms and checks; `surface.rs` the shared
types and the dedicated-path table; `zene_surface.rs` the engine side; `surface_ui.rs` the UI). With an engine,
every command of the engine's `control.commands_list` (948 in 78 groups on `0.4.0-alpha.8823`) is reachable:

- **Found** through the command palette (Ctrl+K: after the menu actions it offers the matching engine commands;
  Enter opens the form) and the dock's **Commands** panel (Window > Engine Commands, Ctrl+Shift+P): groups, a
  filter, the commands of a group. The catalogue (about 0.9 MB) is read on the commands connection once per
  connection, when one of these first needs it, never at start-up; a command picked before it arrives opens
  when it does (and what was asked after it is replayed in order).
- **A form from the schema alone**: integers and numbers with their ranges, enums as choices, booleans as on /
  off / not given, text, paths, ids picked from the project (a string property named `track`, `clip`, `channel`
  or `target`: the store's objects by name), and a JSON editor for arrays, objects and properties with several or
  no types, checked against the schema recursively. Required fields first; each field says its rule. **Checked
  before sending**: a refused value is said with the reason and nothing is sent (never clamped).
- **The reply** is shown structured (`key: value` lines, nesting indented, bounded); a refusal with the engine's
  kind and reason. The engine's `requires` declaration is said before sending; serve mode answers display or
  interface commands with kind `requires`, shown as such.
- **Never blocking**: each run goes on a connection and a thread of its own (at most 4 at once, the rest queued),
  so a command the engine answers only when its job ends holds that connection alone; frames, telemetry and the
  commands connection go on (tested with a held reply). A long job the engine lists as a task shows in
  Background tasks and is cancelled there.
- **One state with the dedicated UIs**: a mutating command is named in the journal mirror before it is sent
  (`Journal::sent_other`: Undo names it, "Undo: Transport: Set Tempo", and unwinds it one engine step at a time),
  and when it is answered the store rereads whatever it may have changed (`ProjectStore::reconcile_command`, the
  same table `project_changed` events use; an unknown command means a full resync). Its event is followed as
  any event. Commands a Rune path owns go through that path instead (`surface::dedicated`): undo, redo, quit,
  project new/open/save (the unsaved-changes question, the recent list, recovery), play and stop; a history jump
  drops the UI's own steps afterwards (Undo then goes one engine step at a time, as after a reconnect).
- Script lines: `surface.show commands|tasks|history|workflows|cpu`, `surface.filter TEXT`, `surface.pick ID`,
  `surface.set NAME TEXT`, `surface.send`, `surface.jump N`.

**The shell panels** (`app/src/shell_ui.rs`, dock tabs, the **Window** menu; engine only): each read only while
its panel is on screen (`ReadKind::period_ms`; nothing is read while hidden: tested), and once after any action.

- **Tasks**: `task.list` (state, progress or "not reported", Cancel where the engine allows: `task.cancel`),
  Clear finished, and `app.tasks`' other work with Cancel (`app.task_cancel`).
- **Undo history**: `control.undo_depth`'s counts and bounds in the Qt panel's words, Undo and Redo through Rune's
  history, `control.transactions` newest first ("(xN, one step)", "cannot be undone", the mechanism as help),
  **Undo to Here** (`control.history_jump`), and the steps-kept and merge-window limits (typed, checked, sent).
- **Workflows**: the recording line, each workflow with its steps, Run and Remove (asked first), a stopped run's
  message with Retry and Skip (`workflow.resume`), Record (a name) and Stop, Keep workflows (shared / with each
  project), New Workflow (the generic form of `workflow.save`).
- **CPU**: `mixer.cpu_load` every second: summary, channels, instrument synthesis, late periods, device readings.

**Inventory** (`parity/`): every command row carries `generic_form: true`. It makes a row `equivalent` only where
the Qt app offers nothing more than a form (`basis: socket-only`: no `src/gui` source names the command and no Qt
workflow row lists its group; the checker recomputes it and its self-test bites); every other row stays deferred
and says it is reachable through the form.

Measured on the real engine (`real_surface_tests.rs`, `0.4.0-alpha.8823+a400ea3`, Dummy device, debug build):
all 948 commands produce a form (2,089 fields) and a schema-valid value for each required argument passes the
form's check; 90 safe read-only commands run through the form: 87 answered, 3 refused with the engine's reason
(`revisions.list` and `roll.get_state` need an argument their schemas mark optional when the session has no project file or selected clip; `shortcuts.list` answers
`requires` though it declares nothing). The shell flow: a tempo from the form reached the engine and the UI, was
named by Undo and undone; a refused rename showed `not_found`; a paced plug-in scan (`pace_ms` 1000, the build
tree's plug-ins, read only) showed in Background tasks and was cancelled from there; Undo to Here walked back two
journal steps; a workflow was recorded, run, stopped at a failing step, skipped and removed. Evidence:
`$ZENE_ENGINE_EVIDENCE/real-surface/{forms,shell}/`.

Engine gaps found here (reproductions in the W1 report): commands that declare `requires: []` but answer
`requires` in serve mode (`window.get_state`, `task.show`, `window.undo_history`, `window.command_palette`,
`shortcuts.list`); `control.undo_depth` reports no journal step serial while `control.transactions` keeps undone
commands, so a socket client cannot count the steps back to a record row exactly (Undo to Here uses the Qt
panel's own fallback, one step per row, exact while the rows above are all undoable); no command lists or opens
the Qt Tools menu's tool plug-ins.

Not built here: the status bar's task button and spoken task changes, the undo panel's memory limit and
saved-history settings (reachable through the form), the header's workflow-recording indicator, per-workflow
shortcuts, and every dedicated editor of other areas (the form reaches their commands meanwhile).

**Terra human-use review (W1): PENDING TERRA, skipped by owner 2026-11-28**, not run and not passed. Reference
snapshots made with `--commands ... --settle-ms 8000 --snap --size 1366x768 --scale 1` on a sandboxed engine: the
Commands panel after `track.add` from its form, the Workflows panel after `workflow.save` from the form, the Undo
history after two tempo edits.
## Routing and Devices panels (wave 1, W3)

Two dock tabs (View > Routing, View > Devices; palette and script lines `desk.show routing|devices`) carry
the mixer and device workflows beyond the strips. `app/src/desk.rs` (types, rules), `desk_edit.rs` (typed
fields), `desk_ui.rs` (Routing), `devices_ui.rs` (Devices), `zene_desk.rs` (engine side), fake engine
`link/src/fake/desk.rs` and `devices.rs`; tests `app/src/desk_tests.rs` (6 against the fake engine) and
`app/src/real_desk_tests.rs` (1 real-engine test).

- **Routing** (view chooser: Channel, Matrix, VCA groups): the selected channel's sends from
  `routing.matrix` (the master route included) with level steps (1 dB) and typed dB, pre/post, on/off,
  pan (typed only: no engine read reports a send's pan), remove and per-send meters (`mixer.send_meters`,
  every 200 ms while shown); add a send to any channel (`mixer.send_to`, the engine's default amount 1.0);
  a new return (`mixer.create_return`); sidechains from `pdc.report` with the tap point chosen from the
  engine's schema (`mixer.sidechain_to`, `mixer.route_remove {sidechain}`); the routing matrix (a cell adds
  or removes a send); solo mode, pan law and the listen bus (AFL/PFL, per channel, clear: interface state,
  no undo step); clear clip lights; mixer snapshots (store, recall all or levels only, remove); the channel
  EQ (steps and typed values, refused outside the documented range); VCA groups (create, rename, fader in
  dB, mute, solo, assign/unassign the selected channel, delete).
- **Devices** (Device, Control): for the device whose parameters are open in the inspector, presets
  (list, load, save, delete), A/B (store A/B, toggle; the slot heard is the engine's `plugin.ab get`),
  delta, replace with a catalogue effect, copy to another channel; the chain's presets (save, apply,
  delete), copy chain, bypass all / all on, clean; modulators (new LFO, rate halve/double/typed, shape
  from the schema, routes with depth, unbind, a Bind row over the open device's parameters, remove);
  MIDI controller mappings (list, soft takeover) and templates (save, apply, delete); MIDI learn (W19:
  Rune's own mode, see below); the PDC report and a channel's manual delay (`pdc.set_offset`); the plug-in
  scan cache (records, last scan, quarantine add by path and release, background rescan and status); the
  selected channel's rack (parallel chains, chain routing, macros add/set/remove).

Rules: every value shown is the engine's answer to a read made only while its tab is shown (none when
hidden: tested); any `project_changed` event and any answered act make the shown reads stale and they are
asked again (at most 8 in flight; old answers stay until new ones land). Acts are sent the frame they are
made, never waited for; a refusal is said in the engine's words. Enumerations come from one
`control.commands_list` per connection, read when a panel is first shown. Undo is the engine's: each act is
one engine step (measured), named in the journal by the panel (`Journal::sent_other`), undone one engine
step at a time; listen, delta, scan start/cancel and MIDI learn make no step. No optimistic display here:
the panel says what is being sent until the engine answers.

Measured on the real engine (`real_desk_tests.rs`, 2026-11-29, `0.4.0-alpha.8823+a400ea3`, Dummy device;
evidence `$ZENE_ENGINE_EVIDENCE/real-desk/metrics.json`): 24 steps, each panel read compared with the same
read made afresh on a second connection, 0 differences; add send = one engine step; one Undo = one engine
step back; listen and delta changed the undo depth by 0; the typed send pan reached the engine (checked
through a snapshot's contents, the only read that reports it); a loop refused with the engine's sentence;
606 desk requests over the whole run (rereads after each act). Reference snapshots (real engine, a fixture
with sends, a return, a sidechain, a VCA group, a snapshot, a modulator and a rack macro): Routing Channel,
Matrix and VCA groups, Devices Device and Control, made with `--commands ... --settle-ms 8000 --snap`.

Engine gaps found here (reproductions in the W3 scratch probes): no read reports a send's pan
(`mixer.get_state` and `routing.matrix` leave it out; only `mixer.snapshot_list {name}` has it);
`mixer.get_state` lists sends without their on/off switch (only `routing.matrix` has it);
`mixer.channel_eq` clamps out-of-range bands to +-18 dB silently instead of refusing (Rune refuses before
sending); `controller.surface_state` reports `control: ""` for a mapped instrument parameter whose map
reply named it (`A>>Osc 1 volume`); `midi.learn_toggle` is refused in serve mode (a GUI mode; W19 uses `midi.learn_start`); there is no
command that changes a track's instrument (`plugin.replace` refuses `inst`); there is no read of a device's
delta switch (Rune shows what it last asked).

Not built here: post-fader inserts, phase scope, route many, mixer view options and zones, unmute all /
clear solos, the console section, strip settings (`mixer.set_strip`), surround and hardware inserts, rack
zones, layers, wiring, chain canvas and XY pad, VCA nesting/links/phase lock and edit groups, modulator
formulas/steps/per-voice/triggers, `controller.map` (needs automation parameter ids) and unmap, hosting
mode, instrument choose/replace and the instrument window's MIDI in/out (`track.midi_out` is not driven:
its port list is the machine's ALSA sequencer, and the tests touch no MIDI), loudness meters and peak hold
options. The matrix clips horizontally when there are many channels. `MIN_TESTS` is 107 on this branch.

**Terra human-use review (W3): PENDING TERRA, skipped by owner 2026-11-28**, not run and not passed.
## The arrangement complete (W2)

Four menus (**Clip**, **Track**, **Navigate**, **Range**), the dock's **Arrangement** panel (V) and new
arranger gestures, all on the engine (`app/src/arrange_model.rs` the data, the ops and the requests they
become; `zene_arrange.rs` the engine side; `arrange_cmd.rs` the commands and view state; `arrange_view.rs`
the panel; `arrange_lane.rs` the ruler and lane gestures; `link/src/fake/arrange*.rs` the fake engine's
copy of the real commands). A right-click on a clip opens the Clip menu, on a track header the Track menu.

- **Clip**: trim the start or end to the play head (H, J), repeat (Ctrl+R), join MIDI clips (Ctrl+J),
  consolidate audio, crossfade two overlapping clips, fades (one beat from the menu; any length and the
  engine's shapes typed in the panel), transpose, stretch x2 / squeeze x0.5, reverse, polarity, lock
  (Ctrl+L), loop content, quantise starts, link/unlink, keep formants, record into clip; slip typed in
  the panel. **Track**: add an instrument, audio, automation, pattern or folder track, remove (Undo
  brings it back), move up/down, colour (the panel has the eight palette colours; the engine's `#rrggbb`
  shows as the nearest), icon, lock, hide / show all, put in the folder above / take out, collapse or
  expand a folder (its tracks leave the lanes; they still play), pin. **Navigate**: markers (U adds at
  the play head with the panel's Name; `'` and `;` jump through the engine's `marker.jump`), save a
  memory location or a selection, next/previous clip (W, Y) and transient, zoom back/forward (Ctrl+[ /
  Ctrl+]), toggle, to loop, to selection (Ctrl+Shift+F), fit tracks, a tempo change at the play head,
  the tools: Select (a drag on empty lanes is a rubber band), Draw (a click on an instrument lane makes
  a clip), Knife (a click splits), Range (a drag sets the time range over the tracks it crosses), keys
  1-4. **Range**: from the loop or the selection, split, delete, Delete Time (Ctrl+Shift+X), Insert Time
  (Ctrl+Shift+I), Crop (Ctrl+Shift+C), duplicate, fade, consolidate, split at bars/beats/transients/
  markers, a section from the range, the engine's overlap and ripple modes, snap to clip edges.
  Ctrl+C/X/V copy, cut and paste clips through the engine's range clipboard when the piano roll is not
  the target. Ctrl+drag copies clips; the left edge of a clip trims (one `clip.trim` at the drag's end).
- **The panel**: the selected clip's fades, shapes, transpose, slip, loop, lock and polarity; the
  selected track's colour, icon, lock and folder state; markers, sections, locations and saved
  selections with go / range / recall / select and remove; the time signature (typed `3/4`, checked
  before sending), the tempo map (on/off, add at the play head as `140`, `3/4` or `140 3/4`, remove,
  clear); the selected track's automation: its parameters (automated ones first), add a lane, points
  typed as `2.1 50` (range-checked against the parameter), the curve of each point, shapes drawn over
  the range or the loop, clear, and the per-parameter mode (off/read/touch/latch/write). Every
  enumeration (track types, modes, curves, shapes, fade shapes, split points) is read from the engine's
  schema, once per connection and only when a menu or the panel needs it.
- **Rules**: every edit is one engine undo step through the store (`Change::Op`, reports applied when the
  reply has one); interface and session requests (`range.set`, `arrangement.modes`, automation modes,
  jumps, `selection.apply`) go beside the store. A view rereads only on its group's events or this UI's
  own confirmed edit (bounded at 8 reads in flight; idle, nothing). A jump is a play-head journal step in
  the engine (measured) and the journal mirror knows it; `automation.mode_set` was no journal step on
  0.4.0-alpha.8823 and is one since the engine's mode-set-undo fix (0.4.0-alpha.8829): the mirror counts it. Refusals are said with the engine's reason.

Engine gaps found (reproduction `~/.cache/zene-tmp/rune-w2/repro_gaps.py`, output `gaps.out`): no read of a
clip's or a track's lock state (the panel shows only a lock this UI set, and says so); no read of a clip's
loop length; `automation.mode_set` sent a `project_changed` edit event but made no journal step (fixed in the engine since 0.4.0-alpha.8829); a point's
own curve (`automation.set_curve`) is not reported back; the fade shapes are named only in prose (Rune
parses `clip.set_fade`'s description); `arrangement.set_tool`, `zoom`, `nudge`, `select_clip`, `scroll` and
`navigator` need the engine's window (serve mode refuses them), so the tool and the zoom history are Rune's.

Not built here: the navigator strip, the audition/zoom/smart tools, snap to zero crossings, show
transients, bounce and render of a range, a graphical automation lane editor (points are a list), point
moves by gesture, the crossfade editor dialog, visibility sets, track roles, spacers, flatten, track
presets, exact track heights (`arrangement.fit_tracks`), tempo-map SMF import/export. See the inventory.

Tests: 12 against the fake engine (`app/src/arrange_w2_tests.rs`), 2 pure (`arrange_model.rs`), and
`real_engine_arrangement_complete_w2` (`app/src/real_arrange_w2_tests.rs`): every group of steps on the real
engine, the UI model equal to the engine read afresh after each (0 differences), each view equal to the
engine's own list on a second connection, and the undo walk's names checked; evidence in
`$ZENE_ENGINE_EVIDENCE/real-arrange-w2/`.

Reference snapshots (real engine, Dummy device) on the project the real-engine test saves (`w2.mmpz`):
`zene-rune --engine-bin $B --engine-sandbox --project w2.mmpz --commands CMDS --settle-ms 8000 --snap OUT.png
--size 1366x768 --scale 1`, with `CMDS` = `select.track 11`, `select.clip 31`, `arr.panel`, `arr.range_loop`
(the panel, markers and the range on the ruler) and `select.clip 10`, `menu.open clip` (the Clip menu). The
transport's metre readout is the engine's time signature; the grid still draws four beats a bar (the UI
model has no metre).

**Terra human-use review (W2): PENDING TERRA, skipped by owner 2026-11-28**, not run and not passed.
## Note tools, step grid, harmony, tuning and the clip launcher (wave 1, W4)

Engine views and edits the project store does not model (`app/src/tools.rs` the types, `zene_tools.rs` the
engine side, `tools_ui.rs` forms and dispatch, `tool_table.rs` the forms, `tool_form.rs` the widget,
`note_tools.rs`, `roll_extras.rs`, `steps.rs`, `harmony.rs`, `launcher.rs` the views; fake engine
`link/src/fake/tools.rs`, `session.rs`; tests `tools_tests.rs`, `real_tools_tests.rs`).

- **Reads**: the UI names the views it shows each frame (`ToolAsk::Want`); each is read once, kept as the
  engine's JSON, and read again when an event of its groups, an undo/redo, a replaced project or an own
  edit makes it stale; the launcher's cells and the tuner are polled (250 / 100 ms) only while shown. At
  most 6 reads in flight; `busy()` counts them and `ToolsView::version` is in `SHOWN_SEEN`.
- **Edits** are the engine's commands. Journalled ones go through the store as `Change::Command` (one
  engine undo step, part of the UI step, the clip's notes reread at the reply); `scope: selection`
  commands first send `note.select` (view state, not journalled: measured). `control.undo_depth` is read
  just before and after each edit on the same connection: an edit the engine did not journal (it changed
  nothing: measured for transforms with nothing to do, while `groove.quantize` journalled even then on 0.4.0-alpha.8823; since 0.4.0-alpha.8829 a quantise that moves nothing records no step either) or
  refused leaves no UI undo step, and is said. Unjournalled commands (launch, stop, tuner source,
  follow on/off, select where) are sent as they are. Store changes: `session` events no longer force a
  full resync; another client's groove/scale/chord writes reread that clip's notes.
- **Forms** take UI units (C4, 1/16, bar.beat.tick, play head when empty) and check ranges and choices
  against the live `control.commands_list` schema (read once per connection, ~0.9 MB); a value outside is
  refused before sending, never clamped. Each runs once on the selection or, with nothing selected, the
  whole clip.
- **Piano roll** (inspector, Notes menu): note properties (pan, probability, mute, release velocity, slide)
  set on every selected note in one `note.edit`; the lane under the notes shows velocity, pan,
  probability or release velocity (drag: one `note.edit` at the end); keys outside the scale context
  shaded, the root marked; the track's key names (drum maps) on the keyboard; the track's other MIDI clips
  as ghost notes; every note transform, lyrics, pitch curve, MPE expression, controller lanes (typed
  points), step input as forms; Transpose in Key, Snap to Scale, Quantise with Strength and Swing.
- **Steps tab** (View > Step Grid, Ctrl+Shift+T): the open clip as `note.step_get_state`; add, pick,
  velocity/chance/ratchet, remove (`note.step_set`, one step each), fill with scale keys.
- **Harmony tab** (Ctrl+Shift+H): the scale context, the chord track (list, add, remove, clear, detect,
  progression, write, follow), the groove pool, the tuning table (Scala .scl/.kbm by typed path, a key,
  reset, MTS-ESP master) and the tuner (on the Dummy device it reads no level, and says so).
- **Launcher tab** (Ctrl+Shift+L) and Launcher menu: the engine's Session View grid (columns are song
  tracks), cells shown with their content and the engine's `phase`, launch, stop, scene launch, stop all,
  back to arrangement, follow actions on/off, the picked cell's editor (pattern or audio file, mode,
  launch quantisation, legato, one follow action), scene names, grid size, launch quantisation, capture,
  arrangement record, setlist.
- Script lines: `tools.run CMD`, `tools.set CMD FIELD VALUE`, `tools.open CMD`, `tools.lane NAME`,
  `tools.cell COL SCENE`, `view.launcher`, `view.steps`, `view.harmony`.

Measured on the real engine (`real_tools_tests.rs`, `0.4.0-alpha.8823+a400ea3`, Dummy device, evidence
`$ZENE_ENGINE_EVIDENCE/real-tools/`): each tool step one engine undo step (a no-op none, and no UI step),
the UI equal to the engine after each, and one Undo per UI step back to the starting notes, properties,
scale context and key names; every form (54) reaches the engine, 8 refused with the engine's reason
(no scale set, empty chord track, nothing recorded, no MTS-ESP library, ...); a Scala file with a
1206-cent octave measured as a 2.0069 ratio in the table; a launched cell shown playing 74-79 frames later
(the launch waits for the next bar), not an undo step; another client's cell shown; undo of both cells.
Snapshots: `--commands` + `--settle-ms 8000 --snap` on the saved fixture `w4.mmpz` (scripts in the
evidence `snap/` folder).

Engine gaps (W4 report): the pattern editor's tracks are not reachable (`track.list` stops at a pattern
track's container; `clip.list` on it answers no clips), so the Beat/Bassline editor is blocked; `note.list`
reports no slide flag and no lyrics (they can be set, not shown); no single-note preview.
Not built: Perform Mode, launcher controller bindings, launch announcements, follow-action chains longer
than one, drawn CC/expression lanes, live-MIDI step recording, the live code panel.

**Terra human-use review (W4): PENDING TERRA, skipped by owner 2026-11-28**; not run, not passed.

## Wave-1 integration: one mechanism each (W1 + W2 + W3 + W4)

Four lanes each needed "send an engine command, then reread what it changed" and "did that make an
undo step". After the merge there is one of each, and a new feature uses them as follows:

- **One catalogue a connection.** `control.commands_list` is read once, by the command surface
  (`zene_surface`), when anything first needs it. The desk's enumerations (`DeskLink::give_schema`),
  the arrangement's (`ArrangeLink::give_enums`) and the note tools' argument schemas (W4's
  `ToolKey::Schemas`) are taken from it in the reply's own shape (`Catalog::to_value`). The fake
  engine has one catalogue too (`link/src/fake/commands.json`: real schemas cut from the engine).
- **Sending an edit through the store: `Change::Op`** (one variant; W4's `Change::Command` merged
  into it). `report: true` when the engine answers with a `changes` report (applied from the reply,
  W2's clip edits); otherwise the edit's `scopes` are reread at the reply and the reply is kept for
  the front end (`take_command_replies`). Use this for any edit a panel makes on the commands
  connection: it joins the history (`zene_history`) like every store edit.
- **A command the store did not send** (the generic form's, run on a connection of its own so a long
  job blocks nothing) is reconciled with `ProjectStore::reconcile_command`, which uses the same table
  the `project_changed` events use (`events::classify`). That table is the one command-to-scopes
  rule for everything the store does not send; `Change::Op` callers still name their scopes by hand
  (see below).
- **Did it make an undo step: `step_rules`.** `makes_step(cmd, mutating)`: the catalogue's `mutating`
  flag and the one measured `NO_STEP` list (merged from W2's journal list, W3's `UNJOURNALLED` and
  W4's non-journalled commands). The journal mirror, the desk and the generic form use it; a step a
  panel names before sending (`Journal::sent_other`) is unnamed if the engine refuses it
  (`Journal::unname`). Per-edit no-ops (a valid edit that changes nothing after rounding) are measured
  only by the note tools (`control.undo_depth` before and after, `History::empty_step_of`), the one path
  that can produce them.
- **Panels' own reads refresh on events and on generic runs**: a command accepted from the generic
  form invalidates the desk's reads (`take_answered` -> `DeskLink::invalidate`), so a command with no
  event still refreshes the panel that shows its state.

What remains duplicated, precisely: `Change::Op` callers (W2's `arrange_edit`, W4's `tool_table`)
choose their reread scopes per command by hand rather than from `events::classify`; the three
panel links (desk, arrangement, tools) each keep their own read cache and staleness rule; the
note tools' per-edit undo-depth measurement is not used by the other panels. Merging those needs
per-command evidence from each lane and was not done in this merge.

**One frame-version tuple**: `SHOWN_SEEN` in `poll` carries recording, renders, plug-ins, the command
surface, the desk, the arrangement layout and the tools (7 elements); `busy()` counts the surface,
the desk, the arrangement and the tools. **Menus**: File, Edit, Clip, Track, Navigate, Range, Notes,
Launcher, View, Transport, Engine, Window, Help: they fit the 1100 pt minimum window at 1x, 1.5x and
2x (`scaling_keeps_controls_inside_the_minimum_window_without_overlap`). **Dock**: nine tabs always,
five more with an engine; the strip scrolls sideways and every tab is reached by Right and scrolled
into view at the minimum window and each scale
(`every_dock_tab_is_reachable_at_the_minimum_window_with_an_engine`). **Shortcuts**: every chord of
every lane is bound once and reaches its own action
(`every_shortcut_across_the_lanes_is_unique_and_reaches_its_action`; W1's Undo History moved from
Ctrl+Shift+H, which W4's Harmony panel uses, to Ctrl+Shift+U).

## Files and projects, complete (wave 2, W5)

The dock's **Project** tab (Window > Project Panel; File and Window menu items open its views) carries
the File menu's workflows beyond New/Open/Save and Render: `app/src/proj.rs` (types, script lines),
`proj_run.rs`/`proj_run2.rs` (each action: fields checked, then one engine command, a File operation or
a question), `proj_ui.rs`/`proj_ui2.rs`/`proj_ui3.rs` (views), `zene_proj.rs` (reads), `pick.rs` (the
system file dialog); fake engine `link/src/fake/projects*.rs`; tests `proj_tests.rs` (8 against the
fake engine, 3 pure) and `real_proj_tests.rs` (1 real-engine test).

- **Views**: Start (new empty project, the engine's document types, the `.mpt` files of
  `<settings.get paths/workingdir>/templates`, any template by path, Save as Default Template, recent
  projects, the command palette); Versions (Save as New Version, the saved file's revisions with
  Compare and Restore, Reopen, alternatives kept / switched / removed); Settings (tempo, metre, master
  volume and pitch typed and range-checked against the schema, pan law, document type, saving the undo
  history, the eight metadata fields); Media (missing files with a relink target, the engine's dry run
  as a preview, Relink; media in use, unused files ticked and removed after a question that names them,
  Collect Media; relink and collect rewrite the saved FILE, so they need no unsaved changes and the
  project is reopened from it afterwards); Import / Export (a MIDI or Hydrogen import, asked first since
  the engine records no undo step for it; tracks from another project listed and ticked; MIDI export;
  DAWproject export, read back and import; AAF read and import; MusicXML of the selected clip; tempo
  maps as MIDI); Reference (open, browse, copy tracks, clips, devices, close); Render (presets added and
  removed, dither, resampling, loudness report, stems, sections, the render queue, bounce of the time
  range, and a line that opens the Audio tools' stem separation, the one stem UI after the wave-2
  integration); Scripts (shipped scripts, a file, a line of Lua, budgets). **Refresh** rereads the shown view (files on
  disk change without an event).
- **File menu**: Start Hub... (Ctrl+Shift+N), New from Template..., Save as New Version, Save as v2
  Container..., Save as Default Template..., Import..., Import / Export Formats..., Export MIDI...
  (Ctrl+M), Export Tracks (Stems)... (Ctrl+Shift+E), Render Presets and Options..., Run Script...,
  Project Settings.... Items that start with a file ask the system dialog first and then act. Save As has
  the versioned save's - Version / + Version buttons.
- **System file dialog**: Rune's `native-file-dialog` feature (the lock file gained `rfd` 0.17.2, the
  version Rune's own lock pins; Linux uses the desktop portal over the zbus Rune already builds). Every
  path field and the Open / Save As questions have Browse...; the typed path stays the keyboard and
  headless way, and a dialog that cannot open says why and opens the field for typing. Tests never open a
  real dialog: a headless runtime keeps the request pending until the test answers it.
- **Rules**: reads only while the view is shown (at most 6 in flight; stale on `project_changed` /
  `project_replaced`, answered runs and file operations; the render queue and stem jobs polled every
  500 ms while shown); acts run through the command surface's runner (W1: own connection, journal name
  from `step_rules`, store reconcile); session-replacing commands (template, document type, alternative
  switch) are `FileOp`s with the unsaved-changes question; a file operation waits for a panel edit still
  running (`SurfaceLink::mutation_in_flight`), so a Save right after includes it. Shared changes: `NO_STEP`
  gained `project.import`, `collect_media`, `media_cleanup`, `set_undo_history`, `script.run` (measured);
  the session's dirty rule treats `project.save_version`, `new_document` and `alternative_switch` as
  save/replace; the journal mirror treats an alternative switch as an open; `project.settings` events
  reread the transport and mixer (the tempo shows). Script lines: `proj.show VIEW`, `proj.set FIELD
  TEXT`, `proj.choose`, `proj.toggle`, `proj.act ACTION [ARG]`, `proj.browse FIELD`, `proj.yes`,
  `proj.no`, `proj.refresh`, `proj.version_up|down`.

Measured on the real engine (`real_proj_tests.rs`, `0.4.0-alpha.8824+d8c929c`, Dummy device; evidence
`$ZENE_ENGINE_EVIDENCE/real-proj/metrics.json`): every group above driven through the panel's own
actions, 21 panel reads each equal to the same read on a second connection (0 differences); settings,
metadata, restore, alternative keep, DAWproject import, tempo import, track import, reference copy,
default template and each export option one engine undo step; a MIDI import none; Collect copied the
moved sample into `media/`; the AAF fixture `tests/data/aaf/PR_WAV_Internal.aaf` read and imported;
the queued render finished and was read back; Save as v2 wrote a ZIP container; File > Export MIDI went
through the (test-answered) system dialog; about 20 s, 185 panel reads.

Engine gaps (reproductions `~/.cache/zene-tmp/rune-w5/repro_gaps.md`): `render.stems` and `range.bounce`
started their render child without the instance's `--config` until f8857491cb (every self-started child
inherits it now; Export Tracks runs in the real-engine test and no marker appears in the user's real
working folder); no command lists templates; no
command reads or writes project notes; `project.set_undo_history` publishes no enumeration; the
separation model is not bundled (a sandbox cannot run a job). Not built: the export dialog's compression
level and bit rate (W19: built, see below), per-render rate/depth outside presets and surround channels; Learn's shortcuts page and
online manual; project diff/merge/conflicts, subprojects, audible diff, convert, realtime render, render
queue bounce, copy/paste tracks between instances, `project.switch`.

**Terra human-use review (W5): PENDING TERRA, skipped by owner 2026-11-28**; not run, not passed.

Wave-2 integration with W6: every W5 action (File and Window items, and the File question's Browse,
Version Up and Version Down, new actions so they can be bound) is in W6's key map and its shortcut editor;
inside the File question only those three keep their chords. A system file dialog is never shown while
the Preferences window is open, and an answer that arrives then is applied when it closes
(`pick::deliver`). The Project tab is checked in high contrast at 150% in the minimum window
(`the_project_tab_holds_in_high_contrast_at_150_percent`, in the default window: at the minimum
window the 256-point dock itself does not fit 150%, whichever tab is open).

Wave-2 integration with W7: Ctrl+Shift+E stays Export Tracks (as in the Qt app) and the Sample
Editor moved to Ctrl+Shift+D; the stem separator's fake replies are W7's (W5 keeps `job_result` and
`model_download`); the fourteen menus scroll sideways in their strip and the panel buttons are icons
named for assistive technology, so the menu bar holds the minimum window at 100% and 150%
(`the_menu_bar_fits_the_minimum_window_at_100_and_150_percent_in_high_contrast`); an engine-state
toggle pressed twice before the engine's state is read again (MIDI arm, retrospective capture)
now sends the opposite of the first press instead of repeating it
(`rec_extras::fresh_toggle`, `a_rec_options_toggle_pressed_twice_in_a_row_sends_both_presses`).

The shell fits its own minimum window (1100 x 640) at every interface size W6 offers (90, 100, 110,
125, 150%) and in every theme (`fit_tests.rs`): the toolbar's controls scroll sideways like the
menus (the search stays at the right); the dock is at most 256 points tall and gives way down to 120
in a short window, its panel scrolling inside; the File, Open/Save As and render questions, the
palette and every menu are bounded by the window and scroll inside (a menu also never passes the right
edge); the status bar's hint gives way first. Tested for every dock tab and with each modal open
(Preferences pages, the Open and Save As questions, the render question, every menu, the palette);
the questions' default buttons are scrolled into view when focused. The minimum window size is not
raised: everything fits by giving way. At 150% the arrangement is narrow (about 370 points between
the browser and the inspector); hiding them (B, I) gives it the width.

Wave-2 integration with W8: range bounce and render are W8's one implementation
(`nav_tools::range_out`), with two entry points, Range > Bounce Range to New Track / Render Range...
and the Project tab's Render view (W5's own `range.bounce` path and its fake are removed; the fake's
tempo-map MIDI file is W8's and W5's preview reads it). W8's crossfade editor is a modal like the
others (its keys only; Escape closes it; bounded by the window, tested in `fit_tests.rs`). Step input
and Perform Mode take their keys before W6's Return-presses-focus (Perform's Enter launches the
selected scene); neither takes a key with Ctrl, Cmd or Alt, nor while a menu or any modal is open.
The fake engine's `midi.device_list` is W6's (the ALSA client a sandboxed engine reports, measured);
W8's instrument-view test now checks that no MIDI port is driven instead of that there is none.
## Preferences, devices, customisation and help (wave 2, W6)

One modal window, **Edit > Preferences** (Ctrl+, / Cmd+,), with a sidebar of pages; the menus open it
at a page (Edit > Audio and MIDI Devices, View > Appearance, View > Accessibility and Announcements,
Window > Layouts, Help > Keyboard Shortcuts / Ask / Crash Reports and Privacy / Check for Updates).
Focus stays inside it; Escape cancels a key capture, a clash question or a typed value first, then
closes it. `app/src/prefs.rs` (state, Rune's settings file), `prefs_cmd.rs` (`PrefsCmd`, what each
control does, script lines `prefs.*`), `prefs_ui.rs` (the window and Rune's own pages),
`prefs_engine_ui.rs` (the engine's pages), `keymap.rs`, `appearance.rs` (the high-contrast table),
`access.rs`, `indicators.rs`; fake engine `link/src/fake/prefs.rs`; tests `prefs_tests.rs`
(6 on the demo app, every platform; 4 against the fake engine), `keymap.rs` and `appearance.rs` unit
tests, `real_prefs_tests.rs` (one real-engine walk).

**The engine's pages** (reads asked only while the page is shown, through the desk link: one read/act
mechanism, `zene_desk.rs`; asked again after any answered act or `project_changed`; refusals in the
engine's words):

- **Settings**: the engine's catalogue (`settings.search`, 40 settings on `0.4.0-alpha.8824`), searched
  by the engine as typed, filtered by its own pages; a value typed (Enter sends `settings.set`) or
  switched On/Off where the engine's value is `1`/`0`; settings the engine reads at start say they take
  effect at its next start. Presets (save from a name, apply, remove) and a backup file (export,
  import). Each change is one engine undo step.
- **Audio and MIDI**: the audio devices (`audio.device_list`), a choice kept for the engine's next start
  (`audio.device_set`: the engine answers `restart_required`; nothing is opened), inputs and outputs
  (`audio.io_list`), the MIDI ports (`midi.device_list`, listed only: no port is connected), controller
  reconnect on/off (`midi.reconnect_arm`), feedback routing with the engine's warning.
- **Privacy and Diagnostics**: the crash reporter on/off, a waiting report kept or discarded (the engine
  has no upload and says so), what telemetry would send (`telemetry.status`; consent needs the engine's
  own window), safe start (skip third-party plug-ins after a crash, start normally, clear the marker).
- **Updates**: allow checks, pre-releases, Check Now (refused while checks are off), the last result,
  the download page. **Tests never allow a check: nothing leaves the machine.**
- **Help and About**: the engine's version (`app.version`) with Rune's, Online Help (the product's
  page), the keyboard shortcuts, the command reference, Ask (`app.ask`, offline; a command answer
  opens its form), What's New, the tours listed.

**Rune's own** (since W20 the engine keeps the keys, the layouts and the announcement level while Rune is attached; when this was written the engine's `shortcuts.list`, `window.layout_save`, `window.fullscreen`, `app.tour`,
`app.about` answer `requires` in serve mode: they belong to the Qt window), kept in Rune's settings file
(`$XDG_CONFIG_HOME/zene-rune/settings.json`, on Windows `%APPDATA%\zene-rune\settings.json`, `--rune-settings PATH`, inside the sandbox for
`--engine-sandbox`; an `App` built by a test keeps them in memory unless the test names a file):

- **Keyboard Shortcuts**: every action with its menu and key, found by name or key; Change waits for the
  key (Escape cancels; Alt chords and keys Rune cannot bind are refused with the reason); a key in use
  asks Replace (the other action is left without a key) or Cancel; No Key, Default, Reset All; export and
  import (`zene-rune-keys` JSON, `Primary+Shift+K` chords, checked whole: an unknown action or a chord
  bound twice refuses the file). `KeyMap::chord` / `action_for` is the one rule the menus, the palette,
  the window's keys and the editor use.
- **Appearance**: system, light, dark or **high contrast** (white on black, yellow accent, every text and
  control 7:1 or more); the **interface size** 90-150% (Rune's page zoom: text, controls and gaps).
- **Layouts and Window**: save the panels shown (browser, inspector, dock and its tab, track height) under
  a name, apply, remove; keep one for this project's file; full screen (asked of Rune's window).
- **Accessibility**: the announcement level (All / Errors only / Off) that every announcement Rune makes
  obeys, the log of what was said (and what was not, at the level), **Say Play Position**
  (Ctrl+Shift+Y). **Return presses the focused control** (Rune follows AppKit, where Return does not;
  it is delivered as Space, and a Space nothing takes is dropped, never playback). **Shift+arrows** on a
  focused mixer fader or pan are fine steps (0.1 dB, 1 of 100).
- **Status bar**: REC while a take records; the workflow being recorded (followed until any client
  stops it), each opening its panel.

Engine behaviour measured here (`0.4.0-alpha.8823`/`8824`, probes in the W6 scratch directory
`~/.cache/zene-tmp/rune-w6/probe/`, `repro_gaps.py` and its output `gaps.out`): `settings.set`, the
presets, `settings.import`, `audio.device_set`, `app.update_check_set` and `feedback.*` are one undo step
each and announce an edit, but leave `modified` false (the link no longer counts them as unsaved changes:
`session::is_preference`); `crash.enable/disable`, `safestart.set_skip/clear` announce an edit and make no
step; `midi.reconnect_arm` neither; `app.update_check_run` is refused while checks are off. Gaps:
**undoing a preference marks the project modified** (so closing then asks to save); `crash.enable/disable`
are called journalled by the engine's table but make no step; `view.announcements` has no read (Rune keeps
its own level); telemetry consent cannot be given without the Qt window; no command reads a tour's steps.

Measured on the real engine (`real_prefs_tests.rs`, evidence `$ZENE_ENGINE_EVIDENCE/real-prefs/`): every
page read compared with the same read on a second connection (0 differences in 25 reads); each act's
undo steps as above and the project never marked modified by one; a crash-report fixture placed in the
sandbox is offered by the engine at start, so Keep is refused as already acknowledged and Discard removes
it; Check Now refused; a key and the high-contrast theme written to Rune's file in the sandbox.
Reference snapshots (real engine, Dummy device): `zene-rune --engine-bin $B --engine-sandbox --commands
CMDS --settle-ms 8000 --snap OUT.png --size 1366x768 --scale 1` with `CMDS` = `prefs.open settings` +
`prefs.type search audio`; `prefs.open audio`; `prefs.open shortcuts`; `prefs.theme high_contrast` +
`prefs.open appearance`; `prefs.open privacy`; `prefs.open help` + `prefs.type ask how do I record` +
`prefs.ask`.

Not built: the Settings dialog's Paths tab (the engine's catalogue leaves folder paths out), the MIDI
interface choice, What's This / Help for This, the manual browsable by section, tours (blocked), the
accessibility check, crosshair and keep-on-top, Mackie Control and OSC setup, custom theme colours for
Rune, the touch workspace and touch input, a live background-task count (no task event; Rune sends
nothing while idle), list rows as single Tab stops. See the inventory.

**Terra human-use review (W6): PENDING TERRA, skipped by owner 2026-11-28**; not run, not passed.
## Recording, takes and audio editing (wave 2, W7)

Four dock tabs and the **Record** menu (`app/src/w7.rs` the views and forms, `w7_ui.rs` the state, commands,
targets and script lines, `takes_view.rs`, `wave_edit.rs`, `rec_extras.rs`, `audio_view.rs` the panels; fake
engine `link/src/fake/w7.rs` and `w7_rec.rs`; tests `app/src/w7_tests.rs` (4 against the fake engine),
`app/src/real_w7_tests.rs` and `real_w7b_tests.rs` (5 real-engine tests)). Everything goes through the W4 tools
link (`ToolKey::W7`, read once and again on its groups' events, an undo/redo or an own edit; captures and the
input level polled only while shown) and the W4 forms (`tool_table`, one table more): a journalled command is one
engine undo step and one UI step, a refusal keeps the engine's words and leaves no step.

- **Takes** (Record > Take Lanes, Ctrl+Shift+G), drawn: the selected track's take lanes (`comp.get_state`), each a
  row with its takes where they sit and, bright, the part of the composite it supplies; above them the comp strip,
  segments coloured by lane, a handle on every boundary. Drag along a lane comps that range from it (`comp.select`,
  once at the release, on the grid; Alt bypasses it), double-click cycles the take there (`comp.cycle`), drag a
  handle moves the cut (`comp.move_edge`); keys on the focused strip: Up/Down lane, Left/Right a beat (Shift a bar),
  M marks, Enter comps, N/P cycle. Per lane: audition (`comp.audition`: monitoring state, no undo step), Put (the
  selected clip onto the lane, `comp.assign`), remove. Add lane, play all takes, split passes (a loop-recorded
  clip into one lane per pass), rebuild, consolidate the comp (`clip.consolidate` over the composite's span, as the
  Qt panel sends it: refused while takes cross that span, in the engine's words), and each loop recording's take
  group with Use per pass (`comp.take_select`). Record > Next/Previous Take Here cycles at the play head.
- **Sample** (Record > Sample Editor, Ctrl+Shift+D (Ctrl+Shift+E is Export Tracks, as in the Qt app); Clip > Open in Sample Editor), drawn: the selected audio
  clip's source from `sample.peaks` (JSON, the frames in view, buckets for the width), its window shaded, its
  transients (`clip.transients`) as ticks, its warp markers (`warp.list`) as a line at the pinned frame with a flag
  where it lands; or its spectrogram (`sample.spectrogram`). Drag selects source frames (nothing sent); zoom to
  the selection, out, whole source. Range: gain (stepped dB), silence, delete, reverse, fade in/out, crop
  (`sample.edit_range`), also typed in frames with the operation from the engine's schema; whole source:
  normalize, amplify, fades, reverse, to mono, crop to the window, make unique (`sample.*`); Split Stereo writes
  two mono WAVs beside the project. Warp: double-click pins a frame where it plays (`warp.add`), drag a flag
  (`warp.move`), Delete on a focused flag (`warp.remove`), quantise to the grid (`warp.quantize`), the next
  stretch mode (the engine's enumeration, `warp.stretch`), follow/source tempo (`warp.set`).
- **Rec Options** (Record > Record Options; the Record menu's "..." items open its forms): count-in, pre-roll and
  record mode (`transport.record_options`), the metronome's sound, level, accent and record-only
  (`transport.metronome_options`), punch in/out here, punch = loop, clear, punch region typed
  (`transport.punch_*`), record source (`record.route_source`), arm all audio / disarm all
  (`track.set_arm_many`, `record.disarm_all`), MIDI arm per instrument track and the capture state
  (`track.set_midi_arm`, `record.midi_capture_*`), retrospective audio capture (arm, what it holds, write the take
  beside the project, put it on the selected audio track) and MIDI capture (arm, into a clip on the selected
  track), the input level (`meter.input`), arm with a chosen input channel (`track.set_arm {input_channel}`), the
  track's latency offset (`pdc.set_offset`) beside the delay compensation total, sampler capture into an
  AudioFileProcessor/SlicerT (start, stop, land), and Restore for an interrupted capture
  (`record.recovery_restore`).
- **Audio**: the selected track's frozen state (`track.list`), freeze track / region / bus, unfreeze, freeze all
  as one task, bounce to a file and bounce in place (`freeze.*`, `bounce.*`); clip time scale, varispeed, remove
  silence, audio to MIDI, slice to an instrument, print through a chain (`clip.*`); tempo and key detection
  (`detect.*`, the selected clip's file when none is typed); stems: the engine's own words on the model (not
  present, offline), the download offered only when the engine allows it, jobs with progress, Cancel and To tracks
  (`stem.*`); the video track's clips with Move here and Remove, add/attach/detach, extract the sound, render
  frames (`video.*`).
- Script lines: `view.takes|sample|audio|capture`, `takes.comp LANE BEGIN END`, `takes.edge TICK TO`,
  `takes.audition LANE|-`, `takes.add`, `sample.open`, `sample.select FROM TO`, `sample.op OP`, `sample.whole CMD`,
  `sample.spectro`; the forms through `tools.set`/`tools.run`.

**What is and is not proven.** Every test runs the engine on the Dummy device: no sound. Where an input is
needed (retrospective and sampler capture, a loop recording's passes, a route's input channel) the engine runs with
its loopback TEST FIXTURE (`LMMS_DUMMY_LOOPBACK=1`): regression evidence, not proof that a microphone or line input
records. No MIDI was played (no hardware): MIDI arming and MIDI capture are exercised to the engine's state and its
empty-window refusal. No stem model is on this machine and none is downloaded (the sandbox is offline): a real
separation was not run; jobs, Cancel and To tracks are tested against the fake engine only. Headless there is no
video playback, and serve mode refuses the video window (`video.window_show` answers `requires`).

Measured on the real engine (`0.4.0-alpha.8823`, Dummy device, debug build; evidence
`$ZENE_ENGINE_EVIDENCE/real-w7/<test>/metrics.json`): every step through the UI's own controls, then the engine
read afresh on a second connection: the view equal to the engine's answer (comp state, clip state, warp map,
transients, spectrogram, options, punch, captures, frozen state, video) and the undo depth moved by exactly one per
edit, none for audition, arming, captures and refusals. Levels from the engine's peaks: a -6 dB range gain halved the
selected frames only (0.25 inside, 0.5 outside), silence 0, normalize 1.0 (0 dBFS), each undone; delete shrank the
source by the selection; a clip printed through an Amplifier at Volume 50% came back quieter; a detected tempo
from a bounce was written into the project (one step). A loop recording through the
fixture made a take group whose other pass Use selected (one step, undone). Retrospective capture held about 3 s
and wrote a 24-bit WAV beside the saved project, placed on Vox as one step.

Engine behaviour found here (reproductions `~/.cache/zene-tmp/rune-w7/repro_gaps.py`, output `gaps.out`, on
the engine rebuilt 2026-11-29 05:21): `transport.metronome_options` (described as preferences) and
`record.sampler_capture_land` each make a project undo step (Rune names them as steps); `transport.punch_here {edge:
out}` at or before the punch start clears the region instead of refusing; `freeze.bus` refuses even the engine's own
new bus (`track.add_to_new_bus`: "only a bus can be frozen"; `mixer.get_state` reports `is_bus: false` for every
channel), so bus freezing cannot be shown working; `video.window_show` needs the engine's window; the store ignores
`video.*` events (another client's `video.extract_audio` track appears at the next resync). By design, not gaps:
`warp.stretch` is refused on an unwarped clip that follows the project tempo (nothing to stretch), and
`clip.consolidate` is refused while takes cross the span asked for.

Not built here: the sample track window, a drawn video lane in the arranger (the clips are a list in the Audio
panel), a real stem separation run, typed range units other than frames, a waveform zoom by wheel or pinch, and
take lanes drawn inside the arrangement's own lanes (they are a dock panel). See the inventory.

Reference snapshots (real engine, Dummy device): `zene-rune --engine-bin $B --engine-sandbox --project FIXTURE
--commands CMDS --settle-ms 8000 --snap OUT.png --size 1366x768 --scale 1` on the projects the real-engine tests save
(`real-w7/real_engine_take_lanes_and_comping_w7/takes.mmpz`, `real-w7/real_engine_sample_editor_and_warp_w7/project/w7.mmpz`;
the fixture path absolute: the engine's working folder is its sandbox): the take lanes (`select.track 21`, `view.takes`),
the sample editor with quantised warp markers (`select.clip 11`, `sample.open`), Rec Options (`view.capture`) and Audio
(`select.track 9`, `view.audio`). Before the first layout (a headless snapshot) the drawn editors assume the dock's
usual width; a layout that changes it reruns the view.

**Terra human-use review (W7): PENDING TERRA, skipped by owner 2026-11-28**, not run and not passed.
## Drawn editors and the wave-1 remainder (wave 2, W8)

Automation, the piano roll's lanes, the arrangement's remaining tools and the mixer's remaining menus. Every
edit is the engine's command through the paths the wave-1 integration made one: `arr_op` / `Change::Op` for
arrangement edits (`ArrOp::Raw` for the extras), `TCmd::Ask(ToolAsk::Edit)` for note-side edits, `DeskCmd::Act`
for the mixer; enumerations from the one catalogue; views re-run through `SHOWN_SEEN` (the arrangement, tools
and desk versions already in it). Engine-side state is shown as the engine reads it back; where it reads back
nothing, the UI says so instead of inventing it.

- **Drawn automation lanes** (`auto_lanes.rs` data and curves, `auto_lane_view.rs`): an automation track that
  follows a track (`automation.lane_add` puts it under its owner) draws its parameter's curve in the arranger
  (`automation.get_state {automated_only}`, one read, on automation, track and clip events), and the
  Arrangement panel draws the selected parameter's lane larger (the Qt automation editor's view, over the
  arranger's span). Points are focusable, named list items ("Osc 1 volume point 2 of 3: bar 2 beat 1, value
  100"): a click on the lane adds one, a drag moves one (one `automation.move_point` at the end; shown where it
  goes until the next read), double-click, right-click or Delete removes, arrows move it a grid step or change
  it a hundredth of the range (Shift a tenth), C cycles its curve, `[` `]` and the segment handle bend it
  (`automation.set_curve`), Enter on the lane adds a point at the play head on the curve. The Draw tool's
  sweep draws one of the engine's shapes between two heights (`automation.draw_shape` with min/max); the
  panel flips (vertical, horizontal: `automation.transform`) and thins. An owner's header folds its lanes
  (`automation.lanes_set_collapsed`), a lane's header cycles its mode. Navigate > Follow Playback.
- **Piano roll** (`ctl_lane.rs`, `step_input.rs`): a drawn controller lane under the property lane for the
  clip's CC lanes, pitch bend and aftertouch (`clip.controllers_*`), the selected note's pitch curve
  (`note.pitch_curve_*`) and MPE pitch/pressure/timbre streams (`note.expression_stream_*`): click adds, a
  stroke draws a value per grid step, Alt-drag erases, points dragged and keyed; each edit one engine command
  (the engine replaces the whole curve). Step Input mode (Notes menu): the Qt mode's two QWERTY rows from C3,
  `-`/`=` octave, Right/Left a step, Escape leaves; one `note.step_input` per key. Shift-click selects the range
  from the lead note; the Menu key, Shift+F10 or Shift+right-click open the Notes menu on the note.
- **Launcher** (`follow_ui.rs`, `perform.rs`): a cell's and its scene's follow-action chains as rows (applied as
  one `session.set_slot`/`set_scene`, armed with `follow_set`/`scene_follow_set`); Perform Mode in the Launcher
  tab (scene buttons and keys 1-9, Escape stops all, Page Up/Down songs, tempo, play, Learn MIDI).
- **Arrangement** (`metre.rs`, `tempo_lane.rs`, `crossfade.rs`, `arrange_extra.rs`, `nav_tools.rs`): bars and
  beats from the time signature and the tempo map's changes; the drawn tempo lane (ramps, a move is one UI step
  of two engine steps) and SMF import/export of the map; the crossfade editor dialog (both fades drawn, lengths,
  shapes, mode; one `clip.crossfade`); the panel's More column (free time scale, VCA edit-group edits, track
  role, flatten, spacer, presets, MIDI input transform, articulations, visibility sets, automatic fades, zoom
  presets, zero-crossing snap, section moves); the audition, zoom and smart tools (keys 5-7), the navigator
  strip, transient marks (`clip.transients` while `show_transients` is on), exact Fit Tracks, Bounce Range and
  Render Range (the render question on the range's bars, rounded outward).
- **Mixer** (`mixer_extra.rs`, `instrument_ui.rs`): Routing > Console (strip settings, Console section,
  post-fader inserts, route many, Unmute All / Clear Solos, the engine's mixer view options, loudness tap and
  peak watch, VCA nesting / links / phase lock / edit sets, device hosting); Devices > Instrument (layer rack,
  MIDI out to the engine's port list, read only in tests, controller maps from parameter ids, modulator
  formulas and note triggers). The routing matrix scrolls sideways instead of clipping.

Engine gaps found (reproductions in `~/.cache/zene-tmp/rune-w8/`): `automation.get_state` does not report a
point's own curve and no command sets a clip's progression, tension or out-values (`repro_auto_editor_gaps.py`);
undoing `automation.lanes_set_collapsed` detaches the parameter from its lane's clip (`repro_fold_undo.py`);
`note.list` still reports no lyrics or slide (`p5.py`); `vca.list`/`vca.get_state` report no nesting or links
(`repro_vca_readback.py`); serve mode refuses `window.phase_scope` and `project.copy_tracks` ("no clipboard");
`session.bind_learn` needs a connected controller; the Follow Action vocabulary is named only in a refusal; the
SMF export carries no ramps. Measured engine behaviour mirrored in the fake: a pitch curve whose first point is
later starts at 0 semitones; `meter.arm` and `meter.set_peak_watch` are undo steps, `window.mixer_view` is not;
the base layer's level is refused (it is the track's volume).

Not built (see the inventory rows): the semitone-marker menu on the roll's keyboard, the input transform's
channel and key range as controls, rack zones / wiring / chain canvas / XY pad, device cards with insert
before/after, the instrument window's envelope/tuning/function pages, layer zones, the LMMS controller rack,
Rune's own strips drawing with the mixer view options, spacers drawn as gaps.

Tests: fake engine `auto_lane_tests.rs` (2), `ctl_lane_tests.rs` (4), `launcher_w8_tests.rs` (2),
`arrange_w8_tests.rs` (5), `mixer_w8_tests.rs` (2), pure tests in `auto_lanes.rs` (2) and `metre.rs` (1); real
engine (shared rig `real_w8_rig.rs`, which quits its engine on drop) `real_auto_lane_tests.rs`,
`real_ctl_lane_tests.rs`, `real_launcher_w8_tests.rs`, `real_arrange_w8_tests.rs`, `real_mixer_w8_tests.rs`, each
comparing the UI with the engine read afresh on a second connection and measuring undo steps; evidence under
`$ZENE_ENGINE_EVIDENCE/real-{auto-lanes,ctl-lanes,launcher-w8,arrange-w8,mixer-w8}/`. Reference snapshots (real
engine, Dummy device) of the saved fixtures are in the W8 evidence folder `snap/`.

**Terra human-use review (W8): PENDING TERRA, skipped by owner 2026-11-28**; not run, not passed.

## Project tools, mastering, metering and rendering (wave 3, W11)

The Qt app's Project tools menu (`ShellCommandMenus::populateProject`, `LibraryCommandMenus::populateProject`),
its masking report, the mixer channel's Hardware I/O and Surround menus, the loudness readout and the crash
reports, as the dock's **Tools** panel and the **Tools** menu (Ctrl+Shift+J; `app/src/ptools.rs` the rules,
`ptools_lists.rs` the lists as data, `ptools_run.rs`/`ptools_run2.rs` the acts, `ptools_ui.rs`/`ptools_ui2.rs` the
views). Engine only; the demo says so. Nothing here keeps state of its own: every value shown is the engine's
answer to a read made while its view is on screen (the Project panel's read link, `zene_proj.rs`), read again
after any event or answered act; every act is ONE engine command on the command surface's runner (its own
connection, named in the journal mirror when the catalogue says it makes an undo step); a refusal is shown in
the engine's words; typed numbers are checked against the engine's range and refused, never clamped.

- **Lists** (21: Revisions, Clip List, Sections, Project Files, Plug-ins in Project, Plug-in Manager, Plug-in
  Modules, Groups, Grooves, Mastering Release, Mastering Report, Safe Start, Locked Tracks, Locked Clips, Render
  Queue, Background Tasks, Subprojects, Alternatives, Mixer Snapshots, Crash Reports, Live Code Schedule): the Qt
  `CommandListDialog` specs (`src/gui/CommandLists.cpp`) as a table: the list command, the columns, the summary
  line, the row actions and the buttons under the list. A row action sends the command with the row's fields;
  one ending in "..." opens the command's form (W1) with those fields filled in, as the Qt menu does; one that
  cannot be taken back, or replaces the session, asks first and names the row. Find is the engine's own search
  where the list command has one (`clip.list name`), otherwise it filters the rows. A Results column keeps each
  act's outcome. To add a list or an action, add a `ListSpec`/`RowAct` entry: two tests check every entry
  against the engine's catalogue (the command exists; every argument sent is one it takes; an act that does
  not ask sends everything required).
- **Options**: the Project menu's switches (low-latency monitoring, pan law, automation read / write / punched
  writes, latency-compensated automation, chase notes, preferred plug-in format, loudness meter, control room
  dim / mono / cut) with the engine's own values (its schema's enum, or on/off) and its current value; the
  menu's other entries (Global Swing, MIDI Playback Offset, Control Room, Project Settings, Project Info,
  Collect Media, Save as Template, Import Tracks, Hand Off, Find a Channel, Cue Mixes, Interface Channels, Open
  a File in the Selected Track's Instrument, Insert Test Signal ...) run at once or open their forms filled with
  the engine's current values. The panel asks for the command catalogue itself when it is shown.
- **Loudness and Mastering**: the master's loudness tap armed and drawn (momentary, short-term, integrated,
  true peak, against the target), the reference level, a file measured offline (`meter.measure_file`), and
  Auto-Master: genre and delivery target from the engine's schema, a folder for the candidates, the run
  followed as a background job (`mastering.run` acknowledges and finishes later, by design), the candidates
  listed and measured. This is the UI path to the job `zene master` runs; `zene exportstems`' job is W5's
  Project > Render > Export Stems (one stems UI).
- **Masking Report**: tick channels, a priority each, an optional threshold; Report changes nothing; Apply
  writes the picked clash's cut to the target's strip EQ (one undo step) and reports again.
- **Hardware and Surround**: a channel's hardware output, insert (send, return, mix, latency) and latency ping,
  its speaker format, the surround panner drawn as a pad (dragged; sent once at the release, with LFE and
  spread), the downmix options, Render Through Hardware.
- **The render question** (`export_more.rs`, `export_ui2.rs`): Channels (stereo, or surround: one WAV channel
  per speaker of a surround master; the engine's refusal on a stereo master is shown), "Song, no extra bar"
  and an exact tick span; Range > Render Range now renders the range's own ticks. Its answer buttons are a
  footer outside the scrolling options, so they stay on screen at 150% in the minimum window.
- Script lines: `pt.show lists|options|loudness|masking|hardware`, `pt.list ID`, `pt.row N`, `pt.act N`,
  `pt.extra N`, `pt.find TEXT`, `pt.yes`, `pt.no`, `pt.choose SWITCH VALUE`, `pt.entry LABEL`, `pt.arm on|off`,
  `pt.measure PATH`, `pt.master`, `pt.tick CH`, `pt.report`, `pt.clash N`, `pt.apply`, `pt.channel CH`,
  `pt.format F`, `pt.pan X Y`; `render.channels stereo|surround`, `render.range song_exact`.

**Crash reports never leave the machine.** The list shows the engine's one local report; Keep and Discard are
local file operations of the engine. This engine build has no upload at all (`crash.upload_report` always
refuses and says so); the list's Send shows that refusal. Send is exercised against the fake engine only and
is never pressed in a real-engine test.

Tests: `ptools_tests.rs` (8 against the fake engine: the lists and their questions, the crash list, the
options and filled forms, the catalogue asked for, loudness and auto-master, masking, hardware and the pad,
the fit of every view at the minimum window, the render question's options; 1 pure), `ptools_lists.rs` (3
pure), and three real-engine tests in `real_ptools_tests.rs` and `real_ptools_lists_tests.rs` (sandbox, Dummy device, no sound; output only
under `$ZENE_ENGINE_EVIDENCE`). The fake engine's `link/src/fake/w11.rs` mirrors what the real engine answered
(`0.4.0-alpha.8831`). `MIN_TESTS` is 144 on this branch (139 at its base).

Measured on the real engine (`0.4.0-alpha.8831+d3a1a8e`, debug build): all 21 lists equal the engine's own
read; a revision compared with the file now and restored (one undo step; the session itself is not reloaded:
its tempo stayed as it was), a section removed, a track unlocked, a group's phase lock switched off, a
snapshot recalled and removed, a groove removed, a live-code schedule removed, a module quarantined and
released, a subproject placed and rendered again, safe start's Acknowledge refused in the engine's words; a
report file placed in the sandbox listed, kept and deleted; pan law one undo step, low-latency monitoring
none, arming the meter one; the drawn integrated loudness equal to `meter.get_state` after playing; auto-master
candidates written and one measured; the masking report equal to the engine's and its cut read back; hardware
output 3/4, an insert pinged, a surround position read back; a 5.1 master rendered as a six-channel WAV; Render
Range within 50 ms of its span; a GUS patch opened in PatMan, a file that is no SoundFont refused in the
engine's words; a LADSPA and an LV2 effect, the RNNoise Denoiser and the Neural Amp Modeler loaded through the
mixer's effect path; a MIDI export imported again with every note at its position, key and length.

Engine gaps found here (reproductions in `~/.cache/zene-tmp/rune-w11/repro/`, W11 report): no socket read of a
channel's stereo picture (`window.phase_scope` needs the Qt window), so no phase scope; `window.mixer_zones`
needs the Qt window; the render commands took no compression level, bit rate or loop-repeat count and no
command opened a NAM model file (both exist now, see W19); a MIDI export and import loses one velocity step on some notes.

Not built here: Rune's own mixer strips still do not draw with the engine's mixer view options; a real
SoundFont and a VST2 through Vestige were not loaded (none on this machine).

**Terra human-use review (W11): PENDING TERRA, skipped by owner 2026-11-28**, not run and not passed. Reference
snapshots made with `--commands ... --settle-ms 8000 --snap --size 1366x768 --scale 1` on a sandboxed engine
with the fixture the first real-engine test saves (`real-ptools/ptools.mmpz`): the Plug-in Manager list, the
options, loudness, the masking report after Report, hardware and surround, the render question.
## Performance, sync, scripting, customisation and accessibility (wave 3, W12)

One dock tab, **Studio** (engine only), with a view chooser, and three Preferences pages. `app/src/studio.rs`
(state, `StudioCmd`, script lines `studio.*`, the reads each view wants), `studio_plan.rs` (typed values
checked against the engine's schema and turned into one command, or refused with the reason and nothing
sent), `studio_ui.rs` and `studio_ui2.rs` (the views), `studio_artic.rs` (the articulation map),
`studio_theme.rs` (Preferences > Colours), `audit.rs` (the accessibility check), `speech.rs` (what Rune says
unasked); fake engine `link/src/fake/studio.rs`; tests `studio_tests.rs`, `studio_more_tests.rs` (fake
engine), `real_studio_tests.rs` (two real-engine walks), `audit.rs` (one unit test, every platform).

**Mechanisms (the one of each):** reads go through the desk link (`zene_desk.rs`; the shown view names
them, nothing is read while the tab is hidden; live states are in its `PERIODIC` list); enumerations come
from the one command catalogue; acts are command-surface runs (`SurfaceAsk::Run`), named in the journal
from the catalogue's `mutating` flag and `step_rules.rs`, so Undo is the engine's; the view re-runs through
`SHOWN_SEEN` (the desk version) and `audit::take`.

**Nothing here reaches beyond this machine on its own.** Hosting asks first; Link, the MIDI clock, the
control surface and OSC act only when pressed; the OSC address starts as 127.0.0.1 (the engine binds the
address it is given: `osc.start` on a real engine is tested on 127.0.0.1 port 0 only).

| Menu | View | What it does |
| --- | --- | --- |
| Edit > Live Code... (Ctrl+Shift+K) | Live Code | The Lua editor, id, instructions per fire, hook; Schedule (compile refusals in the engine's words), the schedule table with counters, Load Source, Cancel Schedule, Open File (typed path) |
| Edit > Collaborate... | Collaborate | Host... (asked first), Stop hosting, Copy invite / LAN invite per role, Join, Leave, Re-sync, peers and their roles |
| Edit > Sync and MIDI Clock... | Sync and MIDI Clock | Link: Sync, Share start and stop, quantum, Declare tempo, peers. MIDI clock: send on a port, follow an external clock, source, tempo follow, drift bound |
| Edit > Controllers and OSC... | Controllers and OSC | Launcher controller bindings (Bind, Learn, Remove, Open controller), bindings to commands and workflows, Mackie Control (ports, Connect, Bank, Disconnect), the OSC server, MPE input, controller re-connection |
| Edit > Ramps and Session Tuning... | Ramps and Tuning | Automation read/write/punched switches, each automated parameter's sample or block precision, per-sample modulation per route; session tuning (Scala scale, keymap, reset, MTS-ESP master) |
| Help > Accessibility Check | Accessibility Check | Walks Rune's own accessibility tree after the next drawn frame: controls with no name, a role that says nothing, no state or value, not reached by Tab; at most 50 of each listed |
| Edit > Articulations... | Articulations | The selected instrument track's map: typed cells (name, keyswitch, program, controller, value), New, Duplicate, Up, Down, Remove; each change one `track.articulations_set` with `from`, so notes follow |
| Edit > Theme Colours... | Preferences > Colours | A typed colour per engine colour role, the palette's own, Allow Low Contrast, Import, Import replacing, Export, Reset All |
| Edit > Plug-in Folders... | Preferences > Folders, MIDI and Import | Each plug-in format's own folders; Auto-Warp Dropped Loops; the engine's eight folder paths and MIDI interface (shown only) |
| View > Say Channel Level (Ctrl+Shift+M) | - | Says the engine's `meter.speak` sentence for the selected channel |

**Theme colours in Rune.** The engine's theme is the Qt window's (31 roles, applied at its next start). Rune
draws the user's overridden roles its own palette has (16: `studio_theme::SLOTS`) at once in the light and
dark themes, never in High contrast. The overrides are read with the Colours page and, once a panel has
read the command catalogue, with any panel; they are not read at Rune's start and not kept in Rune's
settings file. Importing an exported theme makes every role the user's (the engine's answer), so Rune then
draws the Qt palette's 16 colours.

**Announcements** (`speech.rs`, through W6's one path, at the user's level, logged): the Qt app's five
transitions (Recording, Recording stopped, Saved, Opened, Not done: ...), launcher changes from
`session.get_state` in the Qt app's words, and peak crossings when the engine's peak watch is on. The peak
watch is read only once the catalogue has been read (nothing at start-up).

**Measured on the real engine (0.4.0-alpha.8831, sandboxed, Dummy device, no sound):** live code schedule /
compile refusal / load / cancel / one Undo rearms; launcher and command bindings and the refusal for a
command that needs arguments; OSC on 127.0.0.1 port 0 and stop (no undo step); MPE on and Undo; the surface's
port list and state; the idle collaboration state; automation switch and a ramp block to sample
(`mode_source` explicit); MTS-ESP master refusal and reset; a CLAP folder added and removed; the spoken level;
the accessibility check (0 nameless controls); the articulation map with a note that follows its moved
articulation (`notes_remapped` 1, one undo step); theme colour contrast refusal, override, export, reset,
import (31 overrides), Undo; Auto-Warp on and off; a peak crossing said at a -40 dBFS threshold.

**Fake engine only, by rule (real proof missing):** Ableton Link (multicast discovery: never enabled or
read on a real engine), collaboration host / invite / join / roles (a TCP port on every interface and a
router mapping), the MIDI clock, Mackie Control connect and the launcher controller's Open and Learn (MIDI
ports), a 'newer' update result (a check is a request to GitHub; none was allowed). The fake's answers for
these were written from the engine's source, not measured. Also fake only: per-sample modulation switches
and launcher announcements (the real walks make no modulator and no launcher cells).

**Engine gaps found** (reproductions in the lane's scratch folder `probe/`):
- `settings.set` on a `paths/` key (working directory, VST, LADSPA, SF2, default SF2, GIG, theme, background
  artwork) answers `persisted: true` and makes an undo step, but the value does not change
  (`repro-settings-set-paths-not-applied.py`). The Qt Paths page cannot be built; Rune shows the paths.
- No command lists the MIDI interfaces a build offers; `settings.set audioengine/mididev` takes any text
  (`repro-midi-interface-no-list.py`). Rune shows the running and configured interface.
- `window.accessibility_report` walks the Qt window and is refused in serve mode; Rune checks its own tree.

Not built: pop-out panels, the touch workspace and density, multi-contact piano touch input (the Rune
library delivers one finger as the primary button), the arranger's drawn video lane with thumbnails, live
MIDI-keyboard step recording, an accessibility audit of automation and controller lane points and the
waveform. See the inventory.

**Terra human-use review (W12): PENDING TERRA, skipped by owner 2026-11-28**; not run, not passed.

## The shell: manual, help, views, clock, track manager (wave 3, W10)

`app/src/w10.rs` (state, commands, reads, script lines `w10.*`), `w10_ui.rs` (views and layers), `manual.rs`
(the manual reader); fake engine additions in `link/src/fake/prefs.rs` (`transport.time_format`) and
`surface.rs` (`control.set_undo_depth {bytes}`); tests `app/src/w10_tests.rs` (4 on the demo app, every
platform; 6 against the fake engine), the 2 parser tests in `manual.rs`, `app/src/real_w10_tests.rs` (1 real-engine walk).

- **Manual** (Help > Manual, Quick Start Guides, Report an Accessibility Blocker; dock tab Manual): the
  product's `data/manual/index.html`, compiled in (`app.help` needs a display and the Qt window: serve mode
  answers `requires`), read into its sections, guides, paragraphs and list items; a find field (Enter next,
  Shift+Enter previous, wrapping); links go to sections and anchors, outside links open in the system browser
  (tests only record them); each command the text names opens its form. Help > Command Reference is the
  Commands panel.
- **Context help**: F1 (Help for This) describes the focused control (name, what it does, the command it runs,
  its shortcut) above the manual at its section; Shift+F1 (What's This?) makes the next click describe the
  control under it without pressing it (Escape leaves). Menu items name their actions; other controls come
  from a table (`w10::CONTROLS`); a control with nothing recorded says so.
- **Views** (View > Arrange / Mix / Edit View, Ctrl+1/2/3; the Qt chords are Alt+1/2/3, which Rune's key map
  cannot bind): each view keeps its dock tab; Mix and Edit give the centre to the mixer or the piano roll and
  the side panels give way unless pinned (View > Pin Browser / Pin Inspector). **Float or Dock Panel**
  (Ctrl+Shift+O) floats the dock's open panel in a layer over the window, moved by its title bar, Dock puts it
  back. Rune can open secondary OS windows, but each has its own state and runtime while the panels are views
  of the one App state, so floating panels are in-window. **Keep on Top** is asked of Rune's window
  (`WindowHandle::set_always_on_top`; winit cannot on Wayland).
- **Window > Track Manager** (`track.overview`, row Mute / Solo / Hide / Remove, Rename, Move, Show All,
  Channel Load), **Large Clock**, **Tuner** (Harmony); **Navigate > Tool Menu at Pointer** (the arranger's tools).
- **The engine's preferences honoured**: View > Smooth Scroll (`ui/smoothscroll`: the arranger follows the
  play head continuously) and Note Labels (`ui/printnotelabels`: note names on the roll's notes), written with
  `settings.set` and followed from `settings.get`; View > Show Bars|Beats / Ticks / Time (`transport.time_format`,
  one undo step) sets the position readouts.
- **Header and status**: New, Open, Save and Export buttons; the record time left (`record.remaining`); the
  TASKS indicator (opens Background Tasks; a task's end is said once). The engine sends no task event:
  `task.list` is read once, again on project events and answered acts, and polled each second only while a
  task runs (`zene_desk::TASK_POLL`); idle, nothing is polled.
- **Undo history** gains the memory limit (MB) and Save with project (`project.set_undo_history`, the
  `undohistory/*` settings, the saved state from `project.undo_history`). The Start hub's Learn column gains
  Keyboard shortcuts and the quick start guides.

Reads go through the desk link (one read/act mechanism; `w10::wants`, merged in `poll`); W10's plain reads do
not make it read the catalogue (`w10::PLAIN`). Engine gaps (`~/.cache/zene-tmp/rune-w10/probe/repro_gaps.py`,
output `gaps.out`, on `0.4.0-alpha.8831`): the pattern container's tracks are unreachable (Pattern Editor and
Beat/Bassline editor blocked); no command reads or writes project notes; `app.help` needs the Qt window;
`view.crosshair` without an argument toggles and journals (its state is read through `settings.get ui/crosshair`).
Fractional tempo stays refused by the engine (`bpm: expected integer`); the Qt header's tempo is an integer too.
Not built: item lists, the note editor's tools in the tool menu, the remaining track-menu items. See the inventory.

Measured on the real engine (`real_w10_tests.rs`, `0.4.0-alpha.8831`, Dummy device; evidence
`$ZENE_ENGINE_EVIDENCE/real-w10/`): the manual's `track.add` opened its form; the time format was one undo step
and the readout equalled the engine's `position_ticks`; both ui keys read back; the track manager's overview
equalled the engine's, a mute was one step; `control.undo_depth` reported the 32 MB cap; the saved-history
setting, the task count and the record folder equalled a second connection's reads.

### The Library panel, plug-in browser, Tools, cross-hair and roles (W10, second part)

`app/src/w10_lib.rs` (state, reads, commands, script lines `lib.*`), `w10_lib_ui.rs` (the panel), `w10_more.rs`
(Tools menu, cross-hair, pointer, roles); fake engine `link/src/fake/browse.rs` (answers measured on
`0.4.0-alpha.8831`: `probe/probe4.out` .. `probe6.out`); tests `app/src/w10_lib_tests.rs` (2 on the demo app, every
platform; 4 against the fake engine), 1 pure test in `w10_lib.rs`, `app/src/real_w10_lib_tests.rs` (1 real-engine walk).

- **Library** (Window > Library Browser; dock tab Library, with an engine): the Qt browser's sources - Devices,
  Search, Presets, Samples, Projects, My Computer (a typed absolute folder). Picking one is remembered for the
  view (`browser.remember_source`) and comes back with it (`browser.sources`). A file source lists its places
  (`browser.roots`; User content / Factory content filters); a place opens as folders and files (the engine's
  recursive `browser.query {path}`, read in pages of 500 up to the engine's scan limit and split by folder
  here: a drill-down with Up, not an expandable tree). **The list is the engine's browser history entry**: opening a
  place, a folder, a search, a collection or Find similar is `browser.browse`; Back and Forward are
  `browser.history_go`; what is shown is `browser.history`'s entry at its position, run again as a plain read. Nothing
  about where the browser stands is kept in Rune.
- **A picked file**: tags (`browser.tag.add` / `.remove`) and category (`browser.category.set` / `.clear`) from the
  engine's answer, a second identical edit refused in the engine's words; Send to new instrument track (Enter),
  new sample track (Shift+Enter) (`browser.load`, one undo step each), the selected track's instrument
  (`plugin.open_file`); Preview / Stop (`browser.preview`: session audio, silent on the Dummy device); Find
  similar (`browser.similar`, needs the index); Show in file manager (the folder as a `file://` link; tests record
  it and open nothing). **Search**: text, tag and category chips from the engine's vocabularies, optionally over the
  index (`browser.index_query`); a search is saved as a smart collection, run again, removed. **Index**: status and
  Reindex; `browser.index_status` is read again each second only while a scan runs.
- **Devices** (the Qt plug-in browser): the engine's instruments (`plugin.list`), a search field, Favourites,
  the user's folders as groups, hidden entries left out unless Show hidden (`plugin.organise`, read back from
  `plugin.organisation`; the engine's list is not filtered, the pickers are), Add: Send to new instrument track.
- **Tools** (the footer's TOOLS button, Window > Tools): the Qt Tools menu's thirteen entries in its order, each
  opening where the tool lives in Rune. Project Notes says the engine has no command for it; Live Code and
  Collaboration open the engine's `livecode` / `collab` command forms (no dedicated panel).
- **Crosshair Cursor** (Window menu): `view.crosshair`, always sent with its value (the bare call toggles), read back
  from `settings.get ui/crosshair`; two guides through the pointer across the arranger, moved as live values (a
  pointer move runs no view). **Tool Menu at Pointer** opens at the pointer last seen over the arranger.
- **Track Manager > Role**: an instrument row to a neutral row and back, a neutral row given an instrument of the
  build from a filtered list (`track.set_role`), each refusal in the engine's words.

Undo: every edit above is the engine's step, undone with Edit > Undo. A tag or category edit is undone by the
engine's paired command and leaves `control.undo_depth`'s `depth` unchanged (measured; the fake journals it as a
step and says so). Session commands sent as acts (`browser.browse`, `history_go`, `remember_source`, `reindex`,
`preview`, `preview_stop`) are in `step_rules::NO_STEP`.

Engine gaps (`probe/repro_gaps2.py`, output `gaps2.out`): file and folder favourites have no command; hidden
(dot) files are never listed and no argument asks for them; `view.crosshair` with the value it already has journals
a step; observations: `browser.remember_source` accepts any name, `plugin.organise` by `key` answers an empty name.

Measured on the real engine (`real_w10_lib_tests.rs`, `0.4.0-alpha.8831`, Dummy device, two tones written into the
sandbox's samples folder; evidence `$ZENE_ENGINE_EVIDENCE/real-w10-lib/`): the source was remembered; the place,
its folder and Back were the engine's history; a tag was added, refused twice, undone by Edit > Undo; a search by
text, tag and category equalled the engine's query and was saved and run as a collection (one step); the index
was built and Find similar equalled the engine's order; two Send to actions made two tracks in two steps; the
preview was accepted; favourite, folder and hidden were the engine's organisation; roles and the cross-hair read
back from the engine. Reference snapshots (real engine, Dummy device, `--commands` scripts beside them):
`~/.cache/zene-tmp/rune-w10/snap/*.png`.

**Terra human-use review (W10): PENDING TERRA, skipped by owner 2026-11-28**; not run, not passed.

## Devices and racks (wave 3, W9)

The Devices panel's view chooser gained six views (Chain, Rack, Canvas, Drums, Synth, Clip FX; View menu and
palette `view.device_chain`, `view.rack`, `view.chain_canvas`, `view.drum_rack`, `view.instrument_panel`,
`view.clip_effects`; Clip > Clip Effects...; script line `desk.view NAME`), the Instrument view two columns, the
Console view's hosting column the instrument, and the mixer strips a tooltip. Everything is the desk's one
read/act link (`zene_desk`): values shown are the engine's answers to reads made only while their view is shown,
acts are sent the frame they are made, a refusal is said in the engine's words, each act is the engine's undo
step (measured below). `devices_w9.rs` holds the view table and what the views share.

- **Chain** (`cards_ui.rs`, `card_more.rs`; Qt `shell/DevicePanel.cpp`, `EffectDeviceMenu.cpp`): the selected
  track's or channel's devices as cards in signal order: On/Off, earlier/later, Insert Before / After and Add
  (a picker over the engine's effect list, filtered by typing), parameters (the inspector), Fold, Random (a
  quarter of the way), Blend A/B (half-way; the engine refuses without stored A and B), Remove, where the device
  runs (`oop.get_state`), and **More**: Keep running, Generic editor, the latency delay compensation uses (typed
  in frames, or the device's own), the editor zoom (`plugin.options`), a name of your own per parameter
  (`plugin.param_rename`), a Convolution Reverb's impulse response from the chosen file
  (`plugin.impulse_load`), a Recorder's take (`plugin.record` on/off, no undo step; `plugin.recorder_land`).
  Find Parameter lists matches by name or alias (`plugin.param_search`). The rack's parallel chains show their
  device count and Add.
- **Rack** (`rack_ui.rs`, `xy_pad.rs`; Qt `RackMenu.cpp`, `XyPad.cpp`): routing (parallel or one chain), add /
  remove / wrap a chain, the input split (modes from the schema; crossovers typed), Receive a channel here
  (`chain.receive`), key/velocity zones (a drawn key map, the list, a stepped form: the engine refuses a range,
  never the UI), macros with Bind / Unbind to a device parameter, and the **XY pad**: two macros on a drawn
  square, by pointer (a drag streams `rack.macro_set_pair`, one engine undo step) and by keys (arrows 1 %, Shift
  10 %, Page Up/Down, Home/End); both axes on one macro sends `rack.macro_set`.
- **Canvas** (`patcher_ui.rs`; Qt `PatcherCanvas.cpp`): the chain as nodes and the cables of the engine's
  effective wiring. A cable is drawn by dragging from an output port onto a device's input side, or C on a node
  and Enter on another; a cable's handle and a node are selected by a press and acted on with the buttons above
  (Disconnect, Use as output, Move left / right, Remove) or keys (Delete, O, Left/Right). Each cable edit is one
  `patcher.set_wiring` with the whole wiring, sent only where the engine says the chain is editable: a chain
  whose effects all have no audio-ports model (Neural Amp Modeler, RNNoise Denoiser). For any other chain the
  engine's reason is shown and nothing is sent. A wiring is session state in the engine (no undo step, not saved).
- **Drums** (`drum_ui.rs`; Qt `DrumRackPanel.cpp`): the selected drum rack's pads as a grid; a pad's name, trigger
  key, sample and its own effects; Add pad; a new drum rack from a chosen file.
- **Synth** (`synth_ui.rs`): the selected instrument track's instrument as grouped, named, drawn controls: knobs
  (drag, Shift fine; arrows; Enter types a value, refused outside the range), switches, numbered choices for a
  small selector, read-only values shown. Groups come from the engine's parameter names (`groups`). The first
  column opens a file in the instrument (`plugin.open_file`) and chooses its hosting.
- **Clip FX** (`clipfx_ui.rs`; Qt `ClipEffectsDialog.cpp`): the selected audio clip's own effects: add, order,
  bypass, remove, parameters by steps.
- **Instrument view** (`track_ui.rs`, `layer_ui.rs`, `instrument_ui.rs`): the track's own column for an
  instrument or a sample track (name, mute, solo, the channel it feeds, and for an instrument the note delay,
  Open in instrument, Save / Load preset); the layer rack's key and velocity zones; a layer's instrument opened
  beside the rack (its parameters read by index: no read lists them).
- **Hosting mode** (`devices_w9::hosting_row`, used by the Console view, the cards and the Synth view): the two
  modes where the engine says the device can choose, Restart for a running client. Of this build's devices only
  ZynAddSubFX can (an instrument: the Console column listed effects only before).
- **Strip tooltip** (`devices_w9::strip_tip`; Qt `MixerLatencyText.h`): a strip's name and, from `pdc.report`, the
  latency its effects add, a hardware insert's, the input alignment and on the master the mix's, in frames. The
  report is read every second while the Mixer tab shows (a latency settles in the engine without an event).

Shared-code changes made here: the store reads the instrument of an instrument track it has not read
(`link/src/store/mod.rs`: a track added after the first `dsp.get_state` had none until an unrelated reread) and
rereads the track list after `plugin.open_file` (the engine names the track after the file) and
`plugin.recorder_land` (`events.rs`); `step_rules::NO_STEP` gained `patcher.set_wiring`, `plugin.record`,
`oop.restart`; `pdc.report` is a periodic desk read; a strip's memo key includes its tooltip; the desk's typed
fields gained `latency`, `scale`, `alias`, `trk-name`, `trk-delay`. No key chord was added (every view is a
menu and palette action).

Measured on the real engine (`real_devices_w9_tests.rs`, 2026-11-29, `0.4.0-alpha.8831`, Dummy device; evidence
`$ZENE_ENGINE_EVIDENCE/real-devices-w9-*/evidence.json`): add chain, route, split, zone add / remove =
one undo step each (wrap is sent by no real-engine test: fake engine only); an XY drag = many requests, one step; a knob drag = one step; `plugin.fold`, `randomise`,
`plugin.options`, `plugin.param_rename`, `plugin.impulse_load`, `plugin.open_file`, `track.set_delay`,
`track.preset_load`, `oop.set_mode` (changed) = one step; `patcher.set_wiring`, `plugin.record`, `oop.restart`,
`oop.set_mode` to the mode it has = none; a phase-locked `vca.edit_move` moved both clips of an edit group and one
Undo put both back; every built-in instrument of the engine's list but the two Carla ones (22 in the lane's run; 23 in the verifier's run on `0.4.0-alpha.8833`) showed a panel
with one control per published parameter and one knob stepped by a key (the groups per instrument are in
`real-devices-w9-instruments/evidence.json`); the panels compared with a second connection's reads: equal.

Engine gaps found (reproductions in `~/.cache/zene-tmp/rune-w9/`):
`repro_instrument_window_gaps.py` (no command for a track's own volume, panning, pitch, pitch range, its
envelopes / filter / LFOs, chord stacking, arpeggio, MIDI input, tuning);
`repro_controller_rack.py` (no command for LMMS song controllers: the controller rack);
`repro_parallel_chain_devices.py` (no read lists a parallel chain's devices);
`repro_patcher_dropped_patch.py` (a chain whose authored wiring was dropped reports itself not editable, yet
takes a whole new wiring);
`repro_carla_crash.py` (`track.add` with `carlapatchbay` or `carlarack` ends the engine, SIGSEGV);
`repro_hosting_mode.py` (after `oop.set_mode in-process` the state reads `client-exited`, not `in-process`).
Without a script: the parameter metadata names no selector's choices and carries none of the instruments' drawn
graphs; no read says whether a Recorder is recording (only the answer to `plugin.record`); `track.overview`
names a track's instrument by display name while `dsp.get_state` uses the plug-in name.

Not built: SlicerT's per-slice controls (`plugin.slice_get` / `_set`), MIDI parts (`plugin.midi_parts*`), the
External MIDI device and MPE switches (`device.*`), amounts other than a quarter for Random and a half for Blend,
typed values for a clip effect's parameters (steps only).

Tests: fake engine `devices_w9_tests.rs` (13), pure tests in `xy_pad.rs`, `patcher_ui.rs`, `synth_ui.rs`,
`devices_w9.rs` (1 each), the fake's own in `link/src/fake/patcher.rs` (2), the Devices fit test in
`fit_tests.rs`; real engine `real_devices_w9_tests.rs` (8, on `real_w8_rig.rs`). The fake engine mirrors the
measured answers and refusals in `link/src/fake/{racks,patcher,options,hosting,layers}.rs`.

`MIN_TESTS` is 143 on this branch (139 at the base; the four Windows-visible tests added are the pure ones
above; the fake engine's modules `racks`, `patcher`, `options`, `hosting` and `layers` are `cfg(unix)` like the
rest of the fake, so the fake's two tests in `patcher.rs` run on Linux and macOS only).

**Terra human-use review (W9): PENDING TERRA, skipped by owner 2026-11-28**; not run, not passed.

## Wave-3 integration (W9 + W10 + W11 + W12)

- **Ctrl+Shift+J is Project Tools (W11); Live Code (W12) is Ctrl+Shift+K.** The Qt app binds neither
  (`MainWindow.cpp:419` adds Edit > Live Code... with no shortcut; the Project tools button has none), so the
  first lane merged keeps the chord. `every_shortcut_across_the_lanes_is_unique_and_reaches_its_action`
  checks every chord of every lane, unchanged.
- **Dock**: 25 tabs with an engine (the wave's: W11 Tools, W12 Studio, W10 Manual, Clock, Track Manager and
  Library); `every_dock_tab_is_reachable_at_the_minimum_window_with_an_engine` counts 25,
  `every_dock_tab_fits_the_minimum_window_at_every_size` walks all six, and a saved layout can name any of
  them (`prefs::dock_tabs`).
- **One Live Code, one Collaboration panel.** The footer's Tools button (W10) opens W12's Studio views for
  both (`w10_more::Opens::Studio`); the command-form fallback W10 had is gone
  (`the_tools_menu_opens_live_code_and_collaboration_in_the_studio_panel`). The Qt Tools menu has no Project
  Tools entry (that is the header's other button there), so the footer menu has none: Project Tools is
  W11's Tools menu and dock tab only.
- **One fake each.** `automation.switches` and the `livecode.*` schedule are answered by `fake/studio.rs`
  only, and the plug-in organisation (`plugin.organise`, `plugin.organisation`) by `fake/browse.rs` (W10's,
  which checks the device and drops an entry with nothing set, as measured). W11's second copies are
  removed: its lists and switches now read the state the other lanes' panels edit. The catalogue
  (`fake/commands.json`) is the union; a command two lanes had cut carries the cut with result schemas.
- **The peak watch is an undo step only when it changes.** W11 journals `meter.set_peak_watch` (measured);
  W12 reads it with no arguments on every refresh. Journalled as a read it made an event per read and the
  panels never settled (97 tests). The engine's handler adds a step only when a value changes
  (`ControlCommandsMeterSpeech.cpp`, `handlePeakWatch`), so the fake now does the same (`studio::noop`) and
  answers `previous_threshold_dbfs` as the engine does. Read from the engine's source, not measured.
- **Fake-engine proof only.** Six inventory rows (`edit-collaborate`, `collab-panel`, `link-sync-toggle`,
  `ableton-link`, `help-update-check`, `a11y-session-announce`) are equivalent on tests against the fake
  engine alone: their features need a network or data no real walk holds, and the fake's answers for Link,
  collaboration and the update check were written from the engine's source. The inventory policy asks
  verifiable evidence of an equivalent row, not real-engine evidence, so they stay equivalent, marked
  `proof: "fake-engine proof only"` in `classification.json`; `INVENTORY.md` says so first in their
  evidence column and `inventory.py check` refuses any other `proof` value. They are unverified against a
  real engine.

- **A headless run always stops the engine it started.** `zene-rune --snap` (any run Rune calls headless:
  `rune::is_headless`) starts its engine as a throwaway (`SessionOptions::disposable`): when the session
  ends the engine is told to quit without saving, then signalled if it has not gone, unsaved changes or
  not; and because Rune's headless tooling leaves through `std::process::exit` on an error after the app
  was built (which drops nothing), each such engine is also named in a libc `atexit` hook that ends it
  (`link/src/process.rs`, `at_exit`). Before this a snapshot script that edited the project left its
  engine running (the rule that keeps an engine with unsaved changes alive is right for a window a person
  uses, and still holds there). Proven by `app/tests/snap_engine.rs` (the real `zene-rune` binary against
  the `zene-fake-engine` process: a successful snapshot and one that cannot be written, both after an
  edit; both tests fail without the option) and three link tests (`a_disposable_session_always_stops_...`,
  `a_disposable_engine_ends_when_its_process_exits_...` with its ignored helper). Not covered: `zene-rune`
  itself being killed with SIGKILL or aborting, which run no hook. An attached engine (`--engine SOCKET`)
  is never stopped. The same predicate now keeps a headless run from opening links (`--snap` is Rune's
  flag and was never among the app's own arguments, so the old test of it was always false).

- **W9 (merged last, at `542eb25527`).** The Windows-visible fake modules are `cfg(unix)` (the verifier's
  fix). `fake/arrange.rs`: `oop.restart` is not journalled (W9), `oop.set_mode` and the meter commands are
  (W9, W11). `zene_desk.rs`: `pdc.report` joins the periodic reads beside W12's; the catalogue is read only
  when a panel wants more than W9's `pdc.report` and W10's plain reads. Inventory: seven commands W9's panels
  send but no real-engine test exercises (`chain.receive`, `rack.wrap`, `rack.remove_chain`,
  `rack.macro_target_add`, `rack.macro_target_remove`, `rack.macro_set`, `plugin.param_search`) are marked
  fake-engine proof only (`fake_only_commands`); `clip-effects-dialog` and `effect-device-menu` are
  deferred, because the policy does not allow equivalent with a shortfall (a clip effect's parameter is
  stepped where Qt types it; Randomise and Blend amounts are fixed where Qt asks). Two real-engine tests
  sleep 500 ms before a drag to be outside the engine's 400 ms undo-merge window of the edit before: the
  window is wall time since that edit, so the wait is a lower bound that load can only lengthen, not a race;
  it stays a sleep because the engine publishes no "step closed" state to wait on.

## Item lists, project notes and restore-and-reopen (wave 4, W16)

Engine: `0.4.0-alpha.8838`, 955 commands in 79 groups (`parity/control-surface.json`, recaptured).

- **A table view** (`app/src/table.rs`): columns, rows with ids, a keyboard cursor (arrows, Home/End,
  Shift and Ctrl selection), F2 or typing to edit a cell, Enter to commit and move down, Escape to cancel,
  Insert and Delete. It owns no data: a panel hands it rows and gets back an `Ask` (edit this cell, insert,
  remove these rows) to turn into engine commands.
- **The Lists dock tab** (Window > Item List, Ctrl+Shift+B; one menu entry per surface) shows the Qt item
  list panel's six surfaces (`ItemListPanel.cpp`, `ItemListSurfaceSources.cpp`), each from the engine's
  reads and edited through the engine's commands, one undo step an edit:

  | List | Columns | Commands |
  | --- | --- | --- |
  | Clips | track and clip name (shown), start, length | `clip.move`, `clip.resize`, `clip.add`, `clip.delete` |
  | Notes (open clip) | position, length, key, velocity | `note.edit`, `note.add`, `note.remove` |
  | Automation (selected lane) | position, value as a share of the range | `automation.move_point`, `add_point`, `remove_point` |
  | Controller (open clip's lane) | position, value | `clip.controllers_set` |
  | Comp (selected audio track) | begin, end, lane | `comp.move_edge`, `comp.select` |
  | XY pad | axis, macro, value | `rack.macro_set` |

  The engine's own `window.item_list` opens the Qt window's panel and answers `not_found` without an
  interface, so Rune does not send it.
- **Project notes** (File > Project Notes, Tools > Project Notes; the Notes tab beside Lists): the notes
  the engine holds (`project.notes_get`), typed as plain text, saved with `project.notes_set` as one
  undo step, kept by the project file. The editor follows undo, a reopened project and another connection
  unless something unsaved is typed. Formatted notes (the Qt window writes rich text) are shown as their
  text, and a save that would replace the formatting asks first.
- **Restore and reopen** (Project > Versions, beside each revision's Restore): one
  `revisions.restore {reload: true}` through the file queue. The engine puts the revision over the file
  (keeping the replaced file as `rev0`) and reopens it, so the session is the revision; Rune follows as
  after an open. It asks first and says when unsaved changes would be lost. The link counts that event as
  an open for the unsaved-changes rule (`link/src/session.rs`). One Undo takes both back.

Short of the Qt app (inventory rows `item-list-panel` and `project-notes` are deferred): the notes editor
has no formatting (bold, italic, font, colour, alignment); the note list has no expression-lane column;
positions are typed as bar.beat.tick only; velocity is 1..127; the list is a dock tab opened from the menu
or its chord, not a List button on each canvas; the automation and controller lists do not share a
selection with their canvas. Not built in this lane: the comfortable/touch density and touch workspace
(`window.appearance`), the engine-side layout list (`window.layout_list`, `layout_remove`,
`layout_project_clear`), `shortcuts.preset_list` and `shortcuts.bind_plugin`, an expandable tree for the
file browser, pop-out panels, and multi-contact touch input; their rows are unchanged.

Measured on the real engine (reproductions in `~/.cache/zene-tmp/rune-w16/probe/`):

- 51 commands of the window, shortcuts, collab and task groups answer `requires` without an interface
  ("command 'X' requires an interface: this instance has no main window"; `p2.py`, `refusals.json`). Their
  rows are blocked with that refusal. `window.appearance`, `window.layout_list`, `window.layout_remove`,
  `window.layout_project_clear`, `shortcuts.preset_list` and `shortcuts.bind_plugin` do answer.
- `project.notes_set` with unchanged text (`changed: false`) leaves the journal refusing the next
  `control.undo` as `irreversible` (`repro_notes.py`). Rune never sends unchanged text.
- `project.notes_set` with 1,048,576 bytes of text, inside the documented 1 MiB, gets no reply at all;
  1,048,000 bytes are answered (`repro_notes_size.py`). Rune refuses above 1,000,000 bytes and says so.
- `revisions.restore {reload: true}` announces one `project_changed` event named `revisions.restore`
  (no `project.open` event). Since `050/m0-train-89` it leaves exactly one undo step, and Undo puts back
  both the file and the session it replaced; for a file that is not the open project it restores the file
  and says in `reload_note` that nothing was reopened.

Tests: `the_table_moves_selects_edits_steps_inserts_and_removes_from_the_keyboard`, three in
`w16_tests.rs` (demo, all platforms), `w16_more_tests.rs` and `w16_file_tests.rs` (fake engine, unix),
and on a real engine `real_engine_item_lists_w16` and `real_engine_notes_and_restore_reopen_w16`
(each step read afresh on a second connection). The dock has 27 tabs with an engine.
## Tracks, folders, clips and the video lane (wave 4, W13)

The Arrangement panel has a chooser on its left: **Panel** (the W2/W8 panel), **Folder**, **Track**,
**Pattern**, **Clip**, **Video** and **View**. Each view is also a menu entry (Track > Folder...,
Track > Versions..., Track > Pattern Editor Tracks..., View > Clip Gain Envelope..., View > Video
Lane, View > Ruler Lanes..., Transport > MIDI Panic) and so in the command palette. The code is in
`app/src/arr13.rs` (the chooser, the typed fields) and one file a view (`arr13_folder.rs`,
`arr13_track.rs`, `arr13_pattern.rs`, `arr13_clip.rs`, `arr13_video.rs`, `arr13_view.rs`); the
shared files carry one line each.

Every value a view shows is the engine's own read through the desk link (asked while the view is
shown, again after each edit and on the engine's events); every edit is one engine command, and a
refusal is said in the engine's words. Nothing is kept in Rune but the text being typed and a drag
while it is out. A view that is not shown asks the engine nothing.

| View | What it does | Engine commands |
| --- | --- | --- |
| Folder | Move the selected track to any folder of the song or out; a folder's Collapsed, Pinned and "Route children through the folder"; its children; Drum Rack Pads... (opens the Devices panel's Drum Rack view); the folder's summary clips drawn on a strip: Enter or a press selects, Left/Right move a beat (Shift: a bar), Alt+Left/Right move the end, S splits at the play head, Delete removes, a drag moves to a sixteenth, and typed beats move, trim the start or the end, or move every clip of the folder | `track.set_folder`, `track.folder_get_state`, `track.set_routing`, `track.set_pinned`, `track.folder_set_collapsed`, `track.folder_spans`, `track.folder_span_select/move/resize/split/delete`, `track.folder_move` |
| Track | Versions (Keep as a Version with the Qt names "Main", "Version N" or a typed one; switch; forget); every field of the MIDI input transform typed (channel, lowest and highest key by note name or number, transpose, velocity scale and offset, fixed velocity), Snap to scale, Reset; tracks on a new bus (count, type, names); take lanes and Comp These Tracks Together over the range | `track.version_list/save/switch/remove`, `track.input_transform_get/set`, `track.add_to_new_bus`, `comp.lane_list`, `comp.lane_add`, `comp.select_group` |
| Pattern | The patterns and the Pattern Editor's own tracks; add one (type, name, instrument) and remove one | `pattern.get_state`, `pattern.track_add`, `pattern.track_remove` |
| Clip | An audio clip's gain envelope drawn over the engine's computed gain curve: a press adds a point, a handle drags, arrows move it (Shift: a beat, 6 dB), Delete removes it, "beat dB" typed adds one, Clear; pre-fades in and out; the snap point; the loop source's tempo and key; Tempo map from this audio (beats a hit). A MIDI clip's controller lane to a device parameter's automation and back. Both: the link group (members, in sync, divergent), Sync, Make unique | `clip.gain_envelope_get/set`, `clip.fade_curve`, `clip.pre_fade`, `clip.set_snap_point`, `clip.source_get_state`, `transport.tempo_map_from_clip`, `clip.controllers_get`, `clip.controllers_to_automation`, `clip.controllers_from_automation`, `clip.link_get_state`, `clip.link_sync`, `clip.link_make_unique` |
| Video | The video track drawn along the song: each clip at its place and length with its file, size, frame rate and sound; drag, Left/Right (Shift: a bar) or a typed beat moves it; Add at play head, Attach (replace), Remove, Detach all | `video.get_state`, `video.set_offset`, `video.clip_add`, `video.attach`, `video.clip_remove`, `video.detach` |
| View | Ruler lanes (chords, markers, sections, tempo), the navigator, a second tool on Alt, Ctrl or Shift (the engine's list of tools); Clear range; Panic | `arrangement.ruler_lanes`, `arrangement.navigator`, `arrangement.modifier_tools`, `range.clear`, `transport.panic` |

What was measured on the real engine and is relied on (the probes and their answers are in the
lane's scratch folder, `~/.cache/zene-tmp/rune-w13/probe/`):

- **The playing version of a track is live.** Keeping a second version, or switching, first stores
  the track as it is now into the version being left. Switching to the playing version is refused
  ("'Main' is the version playing"). The engine lists versions by name.
- A summary clip's move or resize is **one undo step** for every clip under it; selecting one is the
  engine's selection and makes no step. A move before the song's start is refused.
- `clip.pre_fade` with the same lengths, and `clip.link_sync` with nothing to write, make no step.
- Only a `cc:<n>` lane converts to or from automation; `clip.controllers_to_automation` makes an
  automation track, which the store rereads.
- The ruler lanes, navigator and modifier tools are the **engine's preferences** (its configuration,
  shared with the Qt window). This panel shows and sets them; Rune's own ruler and tools do not obey
  them.
- The time range is Rune's own (the one its Range menu works on). The engine is given it with each
  range operation; Clear range clears both. The group comp is made over Rune's range, on the range's
  tracks, else the selected clips' tracks, else the track.
- Range > Split, Duplicate, Copy and Paste were measured on the real engine in this wave
  (`real_engine_video_lane_view_preferences_range_clear_and_panic`). Range > Consolidate over MIDI
  clips made no undo step and changed nothing: its row stays deferred.

Engine gaps found (not fixed here; each has a script that reproduces it in the scratch folder):

- A refused `track.set_routing` on a folder with no child still leaves one undo step
  (`repro-routing-refusal-step.py`). Rune shows the refusal; the step is the engine's.
- A clip's snap point can be set but not read, and setting the same value again makes another step
  (`repro-snap-point-no-read.py`). The field therefore shows no current value.
- A link group whose reference clip has a controller lane stays "divergent" after every sync, and
  each sync makes another undo step (`repro-link-sync-controller-divergence.py`).
  (All three were measured on `0.4.0-alpha.8838` and are gone on the engine built from `9366e3f4af`:
  see "Gaps closed under the merge" in the wave-4 integration section. The snap field shows the
  engine's value now.)
- With no main window the engine refuses `arrangement.fit_tracks`, `scroll`, `set_tool`, `zoom`,
  `zoom_back`, `zoom_forward`, `zoom_toggle` and `window.select` (so `arrangement.select_clip` has no
  selection to step from): `repro-interface-gated-arrangement.py`. Rune has its own of each.
- `track.*` cannot address a Pattern Editor track ("no track trk-N (the song has M)"), so the
  Pattern view can add and remove such a track but not rename, mute or edit it.

Not built: thumbnails in the video lane (the lane is also in the panel, not a row of the arranger);
the summary clips are on the panel's strip, not in the arranger's folder row; Edit All Clips
(`note.across` over a track); `range.get`, `sample.read` and `sample.release` have no control.

Tests: `app/src/arr13_tests.rs` (11, fake engine: every control by keys, typing and the pointer,
accessible names, no reads while hidden, every view inside the minimum window at every text size) and
the unit tests in the view files;
`app/src/real_arr13_tests.rs` (3, real engine, each act's undo steps measured and written to
`evidence.json`):

```sh
ZENE_ENGINE_BIN=/path/to/build/zene ZENE_ENGINE_EVIDENCE=/tmp/w13 \
  cargo test --locked real_arr13 -- --test-threads=1 --nocapture
```

The video part needs `ffmpeg` to make its one-second test file; without it the test says so in its
evidence and runs the rest.

Reference snapshots (real engine, Dummy device, the `--commands` scripts and `snap.sh` beside them):
`~/.cache/zene-tmp/rune-w13/snap/{folder,track,pattern,clip,video,view}.png`.

`MIN_TESTS` is 163 on this branch (159 at the base; the four Windows-visible tests added are the pure
ones in `arr13.rs`, `arr13_folder.rs`, `arr13_track.rs` and `arr13_clip.rs`; `arr13_tests.rs` and
`real_arr13_tests.rs` need the unix-socket fake or a real engine and are `cfg(all(test, unix))`).

**Terra human-use review (W13): PENDING TERRA, skipped by owner 2026-11-28**; not run, not passed.
## Devices and mixer: typed values, view options, mixer tools (wave 4, W15)

W15 closes the wave-3 shortfalls of the device and mixer rows against the Qt source. Everything here
was measured on the real engine first (`0.4.0-alpha.8838`; probes and `repro_gaps.py` in the lane's
scratch directory) and runs against the fake and a real engine.

- **Typed device values** (`app/src/w15_fields.rs`, through the desk's one typed-field path). A clip
  effect's parameter is typed as in the Qt dialog (`ClipEffectsDialog.cpp:64`), next to its steps; the
  device card's Random uses the engine's own amount, Randomise by... and Blend A and B... take a typed
  amount (0..1 or `N%`; `EffectDeviceMenu.cpp:127-129`, `236-239`). A value outside the range is
  refused with the reason and the text kept. The engine itself clamps an amount silently, so Rune
  refuses before sending.
- **The strips are drawn with the engine's mixer view options** (`app/src/mixer_opts.rs`,
  `window.mixer_view`, read while the Mixer tab or the Console view shows): strip width, Mix / Routing
  and compact / expanded (which sections show), the pan, number, meter-readout, insert and send
  sections, Show Channels (the engine's `visible_channels`; with Follow Arranger Selection Rune shows
  the master and its own selected track's channel, as the Qt shell does, and sends nothing: a
  serve-mode engine has no arranger to follow), meter mode (`rms`, `pre_fader`), scale, falloff and
  peak hold. The options are interface state: no undo step. The engine sends no event when another
  client changes them: they are read again at the next reread.
- **Mixer tools** (`app/src/w15_more.rs`, a column of Routing > Console): New Bus, the bus list, the
  selected channel routed into a bus, Delete Return (`bus.*`, `mixer.route_to`; the engine cannot undo
  `bus.remove`, and the button says so), Adjust Channels Together (`mixer.adjust`: the channels ticked
  under Route many plus the selected one, by a typed dB or pan amount, one undo step), the crossfader
  (`mixer.crossfader`: side from the engine's list, position typed), Compare Channel EQ
  (`mixer.eq_compare`: the selected channel against the first ticked one), what uses the channel
  (`routing.usage`), and the separate-process families with Reset crash counts (`oop.list_families`,
  `oop.reset_crashes`).
- **Fakes corrected from the engine** (`link/src/fake/w15.rs`, `w15_mix.rs`): `plugin.open_file`
  resolves the target, then the path, then the instrument; `plugin.param_search` refuses an empty
  query and searches the whole project without a target; a randomise or blend that changes nothing is
  no step; `window.mixer_view` answers its computed parts; `plugin.load` has one fake (the second copy
  in `fake/mixer.rs` now delegates a chain above 0 to `fake/racks.rs`); `bus.remove` and
  `oop.reset_crashes` are announced with no undo step. The peak-watch rule of the wave-3 integration
  (a step only when a value changes) was verified on the engine and stands. The seven commands that
  were proven on the fake only (`chain.receive`, `rack.wrap`, `rack.remove_chain`,
  `rack.macro_target_add` / `_remove`, `rack.macro_set`, `plugin.param_search`) have real-engine tests
  (`real_w15_tests.rs`); `fake_only_commands` is empty.
- **A real SoundFont** (`real_w15_sf2_tests.rs`): the test writes a minimal valid .sf2 and opens it in
  Sf2 Player on a real engine. VST2 through Vestige is still not verified (no Windows plug-in, no wine).
- **Tests of the wave-3 views**: the two blind 500 ms sleeps of `real_devices_w9_tests.rs` are a wait
  on the engine's own stated undo-merge window (`control.undo_depth`'s `coalescing.window_ms`), and
  `w15_a11y_tests.rs` checks that Tab reaches every control of every Devices view and of the Console
  view, with the focus drawn and no trap.
- **Still not built or blocked** (the inventory rows say so): `mixer-view-options` is blocked on two
  engine gaps (`mixer.meters` has no post-fader peak, so the `peak` meter mode draws the RMS reading
  raised by 3 dB, and the Console view says so;
  the zones, Input Meters and Phase Scope need the Qt interface) and the macro knobs and console
  section are not on the strips; `mixer.console_apply`, `mixer.cue_send`, `plugin.midi_part*`,
  `plugin.output_bus*`, `plugin.preset_rename`, `plugin.selected_load`, `device.external_*`,
  `modulator.instrument_target_set` / `voice_set`, `port.set_pins` and `audio.test_tone*` are reachable
  through the generic command form only.

`MIN_TESTS` is 161 on this branch (159 at its base: the two Windows-visible tests added are the pure
ones of `w15_fields.rs` and `mixer_opts.rs`; every other new test is behind `cfg(unix)`).
## Piano-roll tools, single-note audition, key markers and the remaining note commands (wave 4, W14)

**The note editor's tools.** The piano roll has the Qt note editor's seven tools (`roll_tools.rs`,
`roll_tools_ui.rs`): Draw (as before), Select (a drag on empty cells is the selection box, no Shift), Slice (drag
a line: every note it crosses is cut where the line ends, one `note.slice`), Delete (drag across notes, one
`note.remove_many`), Play (hold a key or a note), Paint (a note on every grid cell crossed, one `note.add_many`)
and Mute (drag across notes: `note.edit {muted}`; a stroke that starts on a muted note unmutes). A stroke is
previewed while the button is down and sent once at the release: one engine command, one undo step; Escape cancels
it with nothing sent. Snap applies to the slice line and the painted cells; Alt bypasses it. Choose a tool in the
Notes menu, with the Qt toolbar's keys that were free (E select, C slice, D delete, T mute; P, B and Y belong to
other Rune commands) or in the tool menu. Muted notes are drawn grey.

**Tool menu at the pointer.** Navigate > Tool Menu at Pointer opens at the pointer wherever it is in the window,
kept inside it, and lists the arranger's tools and then the note editor's (the list the engine publishes for
`window.note_editor_set`'s `tool`); the tool in use is marked.

**Single-note audition.** A key held on the roll's keyboard (slide to the next key), a pressed note (it follows
the note while it is dragged to another row), a note added by a click, the Play tool and Notes > Sound Selected
Note (Shift+A, half a second) sound through the engine's `note.audition_start` / `note.audition_stop` on the open
clip's track at the note's velocity. They are session audio: no undo step, nothing saved. The keyboard shows the
keys the engine answered as held. In the demo it says it needs the engine. The tests run on the Dummy device, so
nothing was heard by a person; on the real engine a second connection reads the held key back.

**Key markers.** A right-click on the roll's keyboard, or Notes > Key Markers (on the lead selected note's key),
opens the classic piano roll's semitone-marker menu (`key_marks.rs`): mark or unmark the key, the key in every
octave, the scale context built on the key, one of the engine's chords built on the key (`scale.list
{include_chords}`; a stepper chooses which), unmark all, and select all notes on the key. Marked keys are shown
on the keyboard and shade their rows; they are view state, as in the Qt editor.

**Forms for the commands that had only the generic form** (`w14_tools.rs`, on W4's form machinery: values in the
UI's units, ranges and choices from the live schema, one engine command a run). Note Tools tab: one note's
velocity, length, place, chance and slide (`note.velocity_set`, `note.resize`, `note.move`,
`note.probability_set`, `note.slide_set`), the engine's note clipboard (`note.copy`, `note.cut`, `note.paste`), a
live take (`note.record_on`, `note.record_off`, `note.record_end`: the first note is the take's one undo step)
and the project's seed (`note.random_seed_get` / `_set`). Harmony tab: scales of your own (`scale.custom`,
`scale.define`, `scale.from_detected_key`) and `mts.set_tuning`. Rec Options tab: a parameter's automation trim
and record flag (`automation.trim_get` / `_set`, `automation.record_mode_set`, `automation.last_touched`) and
the MIDI ports the engine sees (`midi.clients_list`, read only). At 1366x768 the new groups lie below the fold
of their panels: scroll to them.

**Accessibility of the drawn editors (the `a11y-canvas` row).** The surfaces W12 had not audited pass the
accessibility check with content (`a11y_canvas_tests.rs`): automation-lane and controller-lane points are named,
focusable items that take keys; the waveform says its selection; a take lane says its takes and where they lie
(added here); the composite says its segments; the crossfade editor names its curves and controls.

**What the engine refuses, kept as it is.** `window.note_editor_set`, `window.tool_menu` and
`automation.editor_mode` answer `requires an interface: this instance has no main window` in serve mode, and
`midi.learn_toggle` is refused as a GUI mode (reproduction: `repro_serve_mode_refusals.py` in the lane's scratch
directory). MIDI-keyboard step input came with W19 (`note.step_input_set`, see below). `automation.record_mode_set` is refused for a parameter with
no automation clip, in the engine's words. Measured, not defects: `scale.define` accepts the name of a built-in
scale; `automation.last_touched` stays `not_found` after `automation.trim_set`.

Not built here: opening a pattern clip in the piano roll or the step grid (the store models song tracks only;
the engine's `note.*` and `roll.get_state` resolve pattern clips, Rune does not offer them yet); forms for
`note.across`, `note.move_to_track`, `note.split_by_pitch`, `automation.add_trim`, `automation.write_to_end`
(they make clips, tracks or lanes the store would have to follow), `midi.reconnect_set` (it binds a live MIDI
port of the machine), `record.arm_track` / `disarm_track` and the take journal commands. Those stay reachable
through the generic command form. The semitone marks are not saved with the project (nor are the Qt editor's).

The fake engine answers as the real one did (`link/src/fake/w14.rs`, with what is not mirrored listed at its
top). An edit whose outcome arrives in the same frame as its reply now still shows that reply, and a take's
later notes say "Written inside the take's undo step" instead of "The engine changed nothing".

Tests: fake engine `roll_tools_tests.rs` (3 on every platform against the demo, 3 unix), `w14_tools_tests.rs`
(2), `a11y_canvas_tests.rs` (2); real engine `real_roll_tools_tests.rs` (1) and `real_w14_tools_tests.rs` (1) on
`real_w8_rig.rs` (evidence `$ZENE_ENGINE_EVIDENCE/real-roll-tools/`, `real-w14-tools/`). `roll_tests.rs`'s
`note_cmds` helper no longer counts `note.audition_*` (a pressed note now sends them; they are not edits).

Reference snapshots (real engine, Dummy device): `zene-rune --engine-bin $B --engine-sandbox --project
.../real-roll-tools/tools.mmpz --commands CMDS --settle-ms 8000 --snap OUT.png --size 1366x768 --scale 1` with
`CMDS` a file of `window.note_editor_set 10`, `roll.tool_mute`, `roll.key_markers` (the sliced, part-muted riff
with the key markers menu) or `window.note_editor_set 10`, `roll.tool_slice`, `nav.tool_menu` (the tool menu
with both sections).

`MIN_TESTS` is 162 on this branch (159 at the base; the three Windows-visible tests added are the demo tests of
`roll_tools_tests.rs`). Not compiled for Windows here (no cross-compiler on this machine).

**Terra human-use review (W14): PENDING TERRA, skipped by owner 2026-11-28**; not run, not passed.

## Wave-4 integration (W16 + W13 + W15 + W14)

Merged in that order on `55e60e5fa3`, one merge commit a lane, the fake-engine suite green after each
(476, 494, 508, 520 passed), then W16's second part (`83481116fb`, its section is below; 549 passed).
What the merge decided, beyond keeping both sides of every conflict:

- **One typed-field chain.** A field the desk does not know falls through to W13's `arr13::field_act`, and
  what that does not know to W15's `w15_fields::field_act` (and `w15_more`), which ends the chain with the
  one refusal. `desk::GROUPS` carries both lanes' groups.
- **The catalogue is the union** (`fake/commands.json`, 613 real schemas with W16's second part; no
  command was cut by two lanes differently). The two overrides both W16 and W14 wrote (`window.note_editor_set`, `window.tool_menu`) are
  one blocked reason that cites both reproductions.
- **One fake each** for the three commands that still had two, behaviour measured on the real engine
  (`0.4.0-alpha.8838+db69d59`, and again on `0.4.0-alpha.8846+a483cb4`):
  `meter.get_state` is `fake/w11.rs` only, with the engine's keys. The engine names the ceiling
  `true_peak_ceiling_dbtp`; W11's fake said `true_peak_max_dbtp` and the Loudness view read that, so on a
  real engine the true-peak bar had no target. The view reads the engine's key now.
  `script.set_memory_budget` is `fake/studio.rs` only: the engine's reply and its three refusals, one
  `control.undo` puts the budget back, a value it already has is no step. The copy in
  `fake/projects_jobs.rs` answered first with a reply the engine never gives and no undo record.
  `track.set_role` is `fake/browse.rs` only; its reply is now the row's state with `role`, `type` and the
  kept role, and "no track" is said in the engine's words. Test:
  `the_three_once_duplicated_fakes_answer_as_the_engine_measured` (`link/tests/store.rs`).
- **`fake/w15_mix.rs` is `cfg(unix)`.** It is written on the unix-only `desk` and `project` fakes and was
  not gated: a Windows build break that no local check shows (there is no cross toolchain here).
- **A refused typed note value sends nothing, audition included.** W14 took `note.audition_start/_stop`
  out of the `roll_tests.rs` helper that counts note edits (a pressed note now sounds, and audition is no
  edit and no undo step on the engine). The drag assertions keep that helper; the refused-value
  assertion, where no pointer is pressed, counts every `note.` command again (`note_sends`).
- **Inventory.** `control-surface.json` was captured again, twice, because the engine moved under the merge:
  the committed capture is of the engine built from `9366e3f4af` (it reports `0.4.0-alpha.8854+0274469`;
  964 ids in 80 groups: the lanes' 955 and `songcontroller.*` and `track.param_*`). `inventory.json` and
  `INVENTORY.md` are rebuilt, never merged by hand. `pattern.*` (W13) and
  `note.audition_*` (W14) carry the lanes' real-engine and fake tests as evidence. `fake_only_commands`
  holds W16's `surface.mcu_bank` and `controller.feedback` only: each of the seven commands W15 took off
  it is driven on a real engine by
  `real_engine_rack_wrap_remove_chain_macro_targets_macro_set_and_receive` or
  `real_engine_typed_amounts_find_parameter_editor_options_and_a_clip_effects_typed_value`.
  `piano-roll-classic` is **deferred**, not equivalent: W14 closed the two gaps the row named, but
  against `PianoRoll.cpp` the Note tools' Glue, Cut overlaps, Min / Max length as last and Reverse Notes,
  clip import and export as `.xpt`, vertical zooming and the drawn pitch-bend tool are not built.
  `mixer-bus-freeze` is **deferred**, not blocked: the engine refuses a regular channel by design (the Qt
  menu shows the entry on a bus only), refuses a bus with nothing routed in, fails on an empty song ("the
  bus render failed (exit 1)") and freezes a `bus.create` bus that has content routed in; what is missing
  is a Rune test of a freeze that succeeds, and the entry on the bus strip's own menu. `a11y-canvas`
  keeps `proof: "fake-engine proof only"`. `pattern-editor` stays blocked (`track.*` does not reach a
  Pattern Editor track).
- **Gaps closed under the merge.** The engine was relinked three times during the integration
  (`0.4.0-alpha.8838+db69d59`, then `0.4.0-alpha.8846+a483cb4`, then `0.4.0-alpha.8854+0274469`, built
  from `9366e3f4af`), and each row whose blocked reason the newest engine no longer supports was restated
  from a probe of it (`~/.cache/zene-tmp/rune-w4int/probe/`, `p3.py` to `p7.py` with their outputs).
  `device-panel` is deferred (`rack.get_state` lists each chain's devices; Rune still shows a parallel
  chain as a count). `sample-track-window` is deferred (`track.param_*` publish the track's `vol` and
  `pan`; Rune does not drive them). `instrument-window` stays blocked on the Envelope / LFO, chord and
  arpeggio, MIDI input and Tuning pages and the test keyboard, no longer on the four knobs.
  `controller-rack` stays blocked on renaming and reordering a song controller, no longer on adding,
  editing, removing or connecting one (`songcontroller.*`, which Rune does not drive: the six commands
  are deferred, listed under that row so the socket-only rule does not call them equivalent).
  `clip.set_snap_point` is equivalent: the engine reads the snap point back (`snap_ticks` in
  `clip.get_state`), the Clip view shows it beside the field, and setting the value it has is no undo
  step; the fake answers the same (`changed`, `snap_ticks`), and both the fake and the real-engine test
  assert the read-back. A refused `track.set_routing` leaves no undo step now (asserted on the real
  engine; the fake never left one). `project.notes_set` keeps at most 524,288 stored bytes: the Notes
  tab refuses a longer text before sending (it refused above 1,000,000), the fake refuses in the
  engine's words, and an unchanged text records nothing on this engine (Rune still never sends one).
  The fake's `rack.get_state` has no `device_list` (nothing in Rune reads it).
  On the pattern tracks: since `0.4.0-alpha.8846` `track.get_state`, `track.rename` and
  `track.set_mute` answer for a Pattern Editor track (the engine's own refusal of `track.remove` names
  `track.set_solo` too), so W13's statement above that `track.*` cannot address one is true of the
  older engine only. `real_engine_folder_routing_..._and_pattern_tracks` now asserts
  what this engine does (the mute is answered, is one undo step and shows in `pattern.get_state`;
  `clip.list` on the track is still "no track"). Rune's Pattern view does not offer mute, solo or rename
  yet, and the fake does not answer them for a pattern track (nothing in Rune sends them). The
  `pattern-editor` row stays blocked on what is still out of reach: the track's instrument
  (`plugin.load`) and its clips by `clip.list`.
- **Undo right after an edit.** Three lane runs saw `the_loop_is_engine_state_played_round_saved_and_undone`
  time out with "Nothing to undo in the engine's history". It was a real race in the UI, not load: once a
  step's journal event had arrived but the reread of `control.undo_depth` it triggers had not, the counts
  from before the step still said `can_undo: false`, and Undo was answered "Nothing to undo" without
  being sent (only when the engine's history was empty before the step, as right after a project is
  opened; pressing Undo again a moment later worked). `Journal::target` now trusts the mirror's newest
  step while the counts are being reread. Test, with the reread's reply held back so the window is
  certain: `undo_right_after_an_edit_does_not_wait_for_the_reread_of_the_engines_counts` (it failed with
  that status before the change). The Redo side has the same shape of check and was left as it is: no
  failure of it was seen and no test of it was written.
- **Counts.** (Wave 5: `MIN_TESTS` is 189, seven new tests run on Windows; Linux runs 587 and ignores 3.) `MIN_TESTS` was 182: `wincount.py` gives 181 on the merged tree and does not walk
  `app/tests/snap_engine.rs` (one more). Linux runs 550 tests and ignores 3. The dock's tab counts are
  those of W16's second part (Lists, Notes and Workspace), and the shortcut-uniqueness test covers every
  chord of the four lanes.
- **Not done here.** No Windows or macOS build was made (no cross toolchain on this machine): hosted CI
  is the check for `MIN_TESTS` and the `cfg(unix)` gating. Rune still shows a parallel chain as a device
  count, and drives neither `track.param_*` nor `songcontroller.*` (generic command form only).

### Workspace, Library tree, launcher extras and the list's lane column (W16, second part)

Engine: `0.4.0-alpha.8846` to `.8853` (the engine lane relinked it during the work).

- **The Workspace dock tab** (`app/src/ws.rs`), seven views, every control one engine command, refusals
  shown in the engine's words in a result line that is also the line's accessible name:
  - *Appearance* (Help > Appearance..., `look.rs`): `window.appearance`, one field and one undo step a
    control: palette, workspace, interface zoom (six steps and a typed 50 to 300 per cent, refused here
    outside that because the engine would hold it without saying so), accessible mode, density. Rune
    follows two fields at once: in the touch workspace or accessible mode the launcher's cells, scene and
    stop buttons are at least 44 pixels high, and accessible mode puts Rune on its high-contrast theme.
    The engine's palette and zoom are not applied to Rune's window (its Preferences do that).
  - *Layouts* and *Key Maps* (`ws_layouts.rs`): the engine's layout library (list, remove, forget the
    project's layout) and its four shipped key maps. Saving or applying a layout, applying a key map and
    binding a key to a plug-in need the engine's Qt window: they are sent and the refusal is shown.
  - *Scripts* (`ws_scripts.rs`): Lua controller scripts: start (name, file, optional ports), state, stop;
    a Lua error is shown with the engine's line number. No undo step (device state).
  - *Launcher* (`ws_launch.rs`): sub-scenes (create, rename, delete: one step each; launch: none), the
    scene playlist (`session.set_playlist`, shown as the scene chains the engine wrote), cell gestures
    (launch group, jump, release), the cell recorder's and Arrangement Record's state, land a take,
    Clear Session (one step, undone by Undo).
  - *Other Projects* (File > Other Projects, `ws_engine.rs`): `project.switch` to the last or a recent
    project, after the unsaved-changes question, optionally keeping this one as the reference; copy and
    paste tracks between projects (refused by serve mode: "this instance has no clipboard").
  - *Sync*: the link audio stream (`link.audio_set_enabled`, loopback by default), the Link quantum, and
    the engine's facts (`control.version`, `control.id_contract`, the DAWproject and MIDI-file conventions).
- **The Library's folder tree** (`lib_tree.rs`, the Tree chip): role `tree`, rows `treeitem` with level and
  open state; Up/Down, Right/Left, Enter, Shift+Enter, Space as the Qt tree. A picked sound's **waveform**
  is the engine's `browser.peaks` (a file over 1 MiB is analysed as a task first, `browser.peaks_start`);
  **Play previews on** is `browser.preview_output` (any mixer channel; the master at the start);
  **Save Selected Clip to Library** is `browser.save_clip`, with Replace when the file exists.
- **A mapped control's LED chip** (the Devices panel's controller mappings, beside Soft): `controller.feedback`. Fake engine only: the
  real engine refuses it for a control with no MIDI binding, and binding one would listen on the
  machine's MIDI inputs.
- **The note list's lane column** (`item_list_lane.rs`): while the piano roll's lane shows pan,
  probability or release velocity, the list has that column too: the engine's value, typed or stepped as
  one `note.edit` and one undo step. The minus key steps a cell, so a left pan is typed `L40`.
- The user's theme colour overrides are read at Rune's start (`theme.get`), not only once a panel has
  read the command catalogue.

Not built: image thumbnails in the Library (`browser.thumbnail`; Rune has no general image element),
saving a launcher cell to the library, F5 reload, stopping a preview on Space release;
`project.diff`, `conflicts`, `merge`, `audible_diff`, `hash_assets` and `restore_revision` stay reachable
through the command form only; the item list still shows velocity as MIDI 1..127 and its automation and
controller lists share no selection with their canvases (those canvases have no point selection);
pop-out panels and multi-contact touch.

Measured on the real engine (`~/.cache/zene-tmp/rune-w16/probe/`, `p10.py` to `p16.py` with their `.out`):
`shortcuts.bind_plugin` answers "command 'shortcuts.set' requires an interface"; `project.copy_tracks`
answers "this instance has no clipboard", so `project.paste_tracks` can never succeed there (three
blocked rows; `zene-w8` accepts all three, see W20); `session.clear` and `link.set_quantum` record an undo step even when nothing changes;
`session.launch_group` is refused unless the column is a folder track's; previews play on the master
(`ch-1`) until `browser.preview_output` names another channel.

Tests: `ws_tests.rs`, `ws_more_tests.rs`, `lib_tree_tests.rs` and one in `w16_tests.rs` (fake engine,
unix); unit tests in `ws_scripts.rs`, `ws_launch.rs`, `ws_engine.rs`, `lib_tree.rs`, `item_list_lane.rs`
(all platforms); on a real engine `real_engine_workspace_look_layouts_and_key_maps_w16`,
`real_engine_library_tree_waveform_preview_output_and_save_clip_w16`,
`real_engine_other_projects_launcher_extras_and_sync_w16` and the pan column in
`real_engine_item_lists_w16`.

## Track window, controllers, parallel chains, bus freeze and the Pattern Editor (wave 5, W17)

What exists, each control one engine command and one undo step:

- **Track window** (`track_window.rs`; Devices > Track, the track's icon in its header, Track > Track Window...): the
  knobs `track.param_list` publishes, drawn from its rows alone. A dotted name is a page (`env.vol.lfo.wave`: page
  `env`, group `vol.lfo`), so an engine that publishes more shows more. The test keyboard auditions notes and edits nothing.
- **Knobs from rows** (`knobs.rs`): one drawn knob, switch and selector for the track's rows, a controller's, and a
  device's. A knob is heard while it turns; every name of a selector is the engine's own (W19).
- **Controller rack** (`ctl_rack.rs`; Devices > Control): add an LFO, its knobs, name, order, remove, connect and
  disconnect, and what each one drives (W19).
- **Parallel chains** (`cards_ui.rs`; Devices > Chain): a row of cards per chain, edited by device id.
- **Bus menu** (`bus_menu.rs`; Mixer): a bus strip's kind line or a right-click: Freeze bus / Unfreeze bus.
- **Pattern Editor tracks** (`arr13_pattern.rs`, `pattern_devices.rs`; Arrangement > Pattern): name, mute, solo, steps
  per pattern, and in the track window the instrument and the effects.

Measured on `build/zene-w5` (970 commands; first on `zene-w4`), and copied by the fake (`fake/w17.rs`, `fake/racks.rs`):

- `plugin.move` on a parallel chain's device needs `chain`. Without it, or with another chain's number, it answers success
  and moves nothing (with another's number it records an undo step too). `oop.get_state` lists the own chain only.
- `freeze.bus` on a bus with something routed in but nothing to play fails with "the bus render failed (exit 1)".
- `plugin.load` of an instrument cannot be undone. A Pattern Editor track made without an instrument has none.
- `clip.list` names a pattern's clips, and note commands edit them, but `clip.move`, `clip.resize` and `clip.delete` answer
  "no clip clip-N (the song has 0)"; `note.audition_start` and `track.move` refuse a Pattern Editor track.

Not built: choosing an LFO's user wave file (the engine has no command for it); a pattern's length, cloned steps and track order
(refused, above); a step's velocity and a pattern clip in the piano roll (allowed by the engine, not built).

Tests: `w17_tests.rs` (fake engine, unix), unit tests in `knobs.rs` and `track_window.rs` (all platforms), and on a real
engine `real_w17_tests.rs`: `real_engine_a_tracks_window_sets_its_own_knobs`, `real_engine_the_controller_rack`,
`real_engine_a_parallel_chains_devices_are_cards`, `real_engine_a_bus_is_frozen_and_unfrozen_from_its_strip`,
`real_engine_a_pattern_track_is_named_muted_soloed_and_set`.

## Classic piano-roll tools, note tools across clips, lyrics, canvas accessibility (wave 5, W18)

**What exists.** In the piano roll: Fill (Shift+F), Cut Overlaps (Shift+C), Min and Max Length as
Last and Reverse (Shift+R) on the selection, else every note; a Strum (Shift+J) and a Pitch Bend
(Shift+T) tool in the Notes menu, the bend drawn on the note; key rows from 25% to 400% (Ctrl+wheel over the keyboard), syllables and slide bands
on the notes. In the note tools: a *Selected clips* switch (`note.across`), Move Notes to Track, Split Clip
by Pitch. In Record Options: Add a Trim Lane and Write to End. In Arrangement > View: the time range another
client set, with *Use it here*. Consolidate Range says what the engine refused, or that there was
nothing to do. Redo is offered at once after an undo, without waiting for the engine's counts. Every
edit is one engine command and one undo step.

**Measured** (engines `0.4.0-alpha.8854` and `.8857`). `note.transpose` stops a note at key 0 or 127, it
does not refuse (the fake did). `range.set` sends no event, so `range.get` is read once a second while the View
view is shown. `note.list` carries `lyric` and `slide`; the store keeps them from its own read, so drawing them costs
no request. The accessibility check passes on every canvas of a real project (`real_a11y_canvas_tests.rs`);
it found the library's *More results* button out of Tab's reach, now fixed. No person has used a screen
reader on it.

**Not built.** Glue (`note.edit` cannot remove a note, so it would be two undo steps), `.xpt` clip files (no command reads
or writes one), drawing a slide note in one stroke (two commands), a bend on several notes whose curves
differ (`note.pitch_curve_set` writes one curve to all), `chain.rename` and step input from a MIDI
keyboard (both W19, see below).

## Knobs that are heard, controllers, amp models, MIDI learn, encoder settings (wave 5, W19)

Measured on `build/zene-w8` (984 commands) and copied by the fake.

- **A knob is heard while it turns** (`knobs.rs`, `DeskLink::stream`): one request in flight, the newest value next, as a
  mixer fader. The engine merges a run on one knob into one step while its values come less than 400 ms apart. A value
  sent again changes nothing and keeps no run open, so a knob held still for longer opens a second engine step; the turn
  is one step of this UI's history, and one Undo takes all of it back. Escape puts the first value back.
- **What a controller drives** (`ctl_rack.rs`): the full names in the row's `drives`, each with Disconnect. The picker has
  a track's own knobs too (`songcontroller.connect {track, param}`). A full name can belong to two parameters (two
  tracks of one name); the engine finds the first, so the list offers no Disconnect for a name that is there twice.
- **An amp's model** (`cards_ui.rs`, `card_more.rs`): a device whose row has `model_state` says on its card which file it
  holds and what became of it, in the engine's words; More opens the chosen `.nam` file in it (`plugin.open_file` with
  the device's id, a parallel chain's too). The engine loads on a thread of its own and sends no event at the end, so the
  card asks again while the state is `loading`.
- **MIDI learn** (`learn.rs`): a mode, switched on in the track's window, the inspector, the mixer and Devices > Control.
  Every knob, switch and selector shown then, on every page and on parallel chains, and each strip's fader and pan, has
  Learn (`midi.learn_start`: the next controller moved is mapped, one undo step of the engine's), says its controller once
  it has one, and has Unmap. Devices > Control lists the song's mappings with soft takeover, LED feedback and Unmap. A
  parameter is named by its owner's id and its own, so two tracks may share a name. A controller's move is no project
  change: the engine says it with `parameter_moved`, and the strip or the knobs shown follow. In Devices > Control the
  knobs of the song's own controllers have Learn too (`index` + `param`), and so have the song's tempo, pitch and volume,
  which have no owner and go by name (`target`). The engine's name for such a knob is the controller's kind ("LFO
  Controller>Oscillator speed"), so the list shows the controller's own name instead.
- **A MIDI keyboard** (`instrument_ui.rs`, `step_input.rs`): the Instrument view has the inputs the track hears
  (`midi.reconnect_set`), and Step Input in the piano roll takes their keys too (`note.step_input_set`). There is one
  cursor, the engine's: Rune sends its own moves, the grid and the note length, and follows the cursor a key moved.
- **Encoder settings of an export** (`export_more.rs`, `export_ui2.rs`, `proj_ui3.rs`): the render question, the stems,
  the queue and a new render preset take a bit rate (MP3, Ogg) or a FLAC level from what `export.get_settings` publishes;
  "as set" sends none, and the preset's or the engine's own counts. The queue's and the presets' rows say theirs. The
  question also has how often the range plays (`loop_repeats`; of a whole song, its loop section). `render.sections` takes
  no encoder argument: the panel says so. A setting beside a format without it is never sent (the engine refuses it:
  "bit_rate is for mp3 and ogg: a flac file has none").
- **A chain preset's name** (`devices_ui.rs`): typed in its row (`chain.rename`, one undo step); a name taken is refused
  in the engine's words.

Tests: `w19_tests.rs` (fake engine), `real_w19_tests.rs` (seven on the real engine; MIDI from its own in-process test
client), and pure ones in `learn.rs` and `export_more.rs`.

Not built: Learn buttons for mute and solo, the sends and the time signature; an encoder setting for the sections.

## The front end's side: interface commands, shortcuts, layouts, previews (wave 5, W20)

`app/src/front.rs` (answers), `zene_front.rs` (link), `keys_engine.rs`, `ws_layouts.rs`, `previews.rs`; the fake's
side is `link/src/fake/w20.rs`.

- **Interface commands.** Rune attaches to an engine without a window (`interface.attach`) as "Rune", with the
  commands in `front::HANDLES` and its action list. Another client's `window.get_state`, `arrangement.zoom`,
  `app.help` and so on reach it as events and are answered from the frame loop; what it cannot do is refused with
  the reason. It attaches again after a reconnect or an event overflow, waits while another front end is
  attached, and detaches on exit.
- **Shortcuts.** While attached the key map is the engine's (`shortcuts.*`): each change is one undo step, and a
  change by another client, a shipped map or an undo is followed. Keys Rune cannot bind (Alt chords, sequences)
  stay in the engine's map and are shown as unused. Keys in Rune's settings file move over with Move Into the
  Engine. Without such an engine the settings file is used, as before.
- **Layouts.** Workspace > Layouts saves Rune's layout with `kind` "rune" and its own `data`. A layout of another
  kind can only be removed. A project's own layout comes on screen when it opens; the layout before it comes back
  with a project that has none.
- **Previews.** Help > Guided Tours, pictures along the video lane's clips, Window > Phase Scope.
- **Also.** The announcement level is the engine's (`view.announcements`); a copied track is kept as the engine's
  payload and pasted into the project open then.

**Measured** on `zene-w8` (`real_w20_tests.rs`, `real_ws_tests.rs`, `real_ws_more_tests.rs`): 33 requests over the
claimed commands answered, the slowest in 571 ms (the engine allows 5 s); all 14 tour steps have a control here;
four pictures of an 8 s video.

**Not built.** The delegable commands Rune does not claim (`window.detach`, `window.screenshot`,
`window.mixer_zones` and others: their rows in `parity/INVENTORY.md`). Renaming a layout: the engine has no
command, and save plus remove would be two undo steps. A plug-in's panel key (`shortcuts.bind_plugin`) is stored,
but the engine lists no panel binding without its window, so Rune cannot act on it. Full screen and keep-on-top
were tested up to the request to the window, not on a screen.

## Windows (wave 5)

The fake engine (`link/src/fake/net.rs`) listens on a named pipe made with the engine's own flags, so the
tests that drive the UI against it run on Windows: 536 tests where 197 ran before. Running them found, and this
fixed:

- Rune found no folder of its own there (it knew only `XDG_*` and `HOME`), so the settings were not kept, no
  recovery copies were written, and a take recorded in a project never saved was held in memory only.
  `app/src/folders.rs` names the folders on each platform (`%APPDATA%\zene-rune`, `%LOCALAPPDATA%\zene-rune`).
- A preset's path (`.xpf`) was refused unless it began with `/`, and `~\` was not the home folder.
- A mistyped engine address was said to be "not a socket"; it now says what a pipe's name looks like.

The same tests run on Linux under Wine: build for `x86_64-pc-windows-gnu` with Rust's own import libraries (clang
and lld link it) and set Wine as cargo's runner, two tests at a time. Wine offers Rune no GPU, so the one test that
writes a picture (`tests/snap_engine.rs`) fails there; hosted Windows has one.

On every platform a headless run with `--settle-ms` waited its whole limit once the engine had an answer for the
window's next frame; it now settles when nothing is on its way (the snapshot test: 5.8 s before, 0.9 s after).

## On m0-train-89 (wave 5, integration)

The engine line and this front end stand on the product line `050/m0-train-89` (987 commands). What changed here:

- **Restore and reopen** is one undo step (above), so the menu's Undo names it and says what it puts back.
- **Layer zones** can be changed in place: Change on a zone's row sends `rack.layer_zone_set`, one undo step,
  where it took a remove and an add.
- **Linked clips** now share their controller lanes as well as their notes.
- **The manual** has 11 guides, and the feedback form is one of its pages.
- `export.stage_src_quality` is not used: no render command takes the staged choice, so the export page keeps
  `export.set_src_quality`.

Then, on 989 commands:

- **An LFO's own wave.** With "User wave" as the shape, a song controller and each envelope of a track's window show
  the wave's file: choose an audio file, "Load the chosen file", or "Remove wave". File and shape are one undo step
  (`songcontroller.wave_set`, `track.lfo_wave_set`).
- **Chords in step input.** Keys held together on the MIDI keyboard are one step and one undo, each with its own
  velocity. The step goes in when the first of them is let go.

## Hosted CI

`.github/workflows/rune.yml` runs on every push to a `ci/**` branch (and by hand), on ubuntu-24.04
(lavapipe software Vulkan under Xvfb), windows-latest (MSVC, D3D12/WARP) and macos-latest (Apple
silicon, Metal). Each job: fetch Rune, `cargo build --locked --profile perf`, `cargo test --locked`
(both crates; at least `MIN_TESTS` must pass: the Windows count, set in the workflow's `env`), a headless
`--snap` checked by `ci/check_png.py`, a real window that must
report its first frame (`ci/window_check.py`), then `ci/summarize.py` writes `summary.json`, prints one
`error:` line per failed check and fails the job if any check failed. Logs, the PNG and the summary
are uploaded as the artifact `rune-<os>`.

A red `rune` run is filed by the KADS CI watch like any other hosted failure: the watch reads every
workflow run of a pushed `ci/*` sha and queues each failed one (`zene-queue`
`crates/kads-train/src/ci_watch.rs`). Hosted results: `PHASE0-S3-HOSTED.md`.

## Gates

`rune/` does not exist upstream, so Gate 6 (`tests/no-upstream-regression-gate.sh`) allows every path
under it by construction, as it does `tools/`. The Rust sources are deliberately outside the C/C++
ratchet scope (`tests/fork-sources.txt` header, 2026-11-28 entry): lizard would measure Rust against
the C++ complexity baseline. The Python and shell helpers here are registered in
`tests/fork-sources.txt` and measured by the complexity and file-length ratchets like any fork script.

## More

The design rationale, research, the full measurement notes and the Phase 0 report stay in the
prototype (`side-projects/zene-rune-prototype`: `README.md`, `DESIGN-RATIONALE.md`, `PHASE0-REPORT.md`).
