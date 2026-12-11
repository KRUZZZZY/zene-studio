ALREADY-FIXED

# Cluster new-p19-12-port — remote knob outputs can send MIDI channel-mode messages

## Verdict: ALREADY-FIXED on this branch

This is the port of cluster new-p19-12 (`f80147e689`, "keep the eight remote knob
CCs below the channel-mode range", seen this session with `git show`). Its product
effect is already on this branch through the independent duplicate fix
`24b035c650` (cluster new-p18-89, "keep the remote knob page on ordinary
controllers"), which *is* an ancestor of HEAD:

- `git merge-base --is-ancestor 24b035c650… HEAD` — EXIT 0.
- `git merge-base --is-ancestor f80147e689… HEAD` — EXIT 1 (the p19-12 commit itself
  never merged; its effect did, via p18-89).

No product or test code is changed by this job; the only committed file is this
report. The temporary revert used for the RED proof below was fully restored
(`git apply -R`, EXIT 0) before the GREEN rebuild.

## Code evidence (current tree, this session)

- `include/RemoteControls.h:56-62` — `Knobs = 8`, `LastOrdinaryCc = 119`,
  `MaxFirstCc = LastOrdinaryCc - (Knobs - 1)` = 112, with the reason: CC 120-127
  are MIDI's channel-mode messages, so a knob page ends at CC 119.
- `src/core/RemoteControls.cpp:94` — the sole writer of the page base (besides the
  safe default `m_firstCc = 16` at `include/RemoteControls.h:91`):
  `remote->m_firstCc = std::clamp(firstCc, 0, MaxFirstCc);`
- `src/core/RemoteControls.cpp:163-174` — the **output** path named in the finding,
  `sendPage()`, sends `m_firstCc + knob` for `knob` 0..7 as `MidiControlChange`.
  With the clamp above the highest CC it can emit is 112 + 7 = 119, never
  120 (All Sound Off) … 127 (Poly Mode On). `sendPage` is called only from
  `setTarget` (`:109`) and `setPage` (`:136`), both reading the same member.
- `src/core/RemoteControls.cpp:152-161` — the mirror input path, `decode()`, reads
  the same clamped `m_firstCc`, so a channel-mode CC is not decoded as a knob turn
  either.
- `src/core/ControlCommandsRemote.cpp:112` — the `remote.connect` schema is
  `integerProperty(0, RemoteControls::MaxFirstCc)`, so the command refuses
  `first_cc` 113..127 with `invalid_args` before the handler (`:49-55`, the sole
  caller of `RemoteControls::connect`) runs; the description at `:104-109` states
  "0 to 112: the page ends at CC 119, because 120-127 are the channel-mode
  messages".
- `tools/mcp-zene-control/zene_control/commands_snapshot.json` — `remote.connect`
  already carries `first_cc.maximum 112` (verified this session by parsing the
  JSON, EXIT 0 below); unlike the original p19-12 lane, the snapshot matches the
  binary here.
- Sibling surfaces checked: a grep for `send(MidiEvent` gives `sendPage` as the
  only knob-feedback output site; `m_firstCc` has no other writer. The remaining
  p19-12 deltas are non-behavioural on this branch: its `static_assert` (the
  invariant holds by construction from `LastOrdinaryCc`/`Knobs` above) and its
  dedicated `RemoteControlsTest.cpp`, whose coverage is already present and
  broader in the test below. Porting that duplicate file would add a test that
  passes with no product change on this branch, i.e. it would prove nothing.

## Regression test (existing, ancestral)

`tests/src/core/MidiSurfaceInputTest.cpp:130-170`
`remoteKnobsStayOffTheChannelModeControllers` drives, deterministically:

- command path: `remote.connect` with `first_cc` 113, 120, 127, -1 → `InvalidArgs`,
  nothing connected;
- highest valid page 112 accepted and reported; defaults 16 and mid-range 20
  unchanged; reconnecting 112 → 20 reconfigures;
- direct C++ path: `RemoteControls::connect(..., 120|127)` clamps to 112, 112
  stays 112, 20 stays 20, -5 clamps to 0 — this clamp is what bounds the
  `sendPage()` output range above;
- input boundary from the clamped page: CC 112 = knob 0, CC 119 = knob 7,
  CC 120/123/127 ignored, CC 112 still decodes afterwards (via the
  `MidiSurfaceInput::drainPending()` seam, `include/MidiSurfaceInput.h:103` —
  no timer, no wall-clock wait).

## Test matrix

| Path | Evidence |
| --- | --- |
| normal | `first_cc` 16 (default), 20 and 112 accepted unchanged (`MidiSurfaceInputTest.cpp:146-151,155-156`); family `DeviceCopyTest` (its `remote.connect first_cc 20` case) passes |
| failure | `first_cc` 113/120/127/-1 → `InvalidArgs`, nothing connected (`:135-143`) |
| exhaustion | boundary page 112..119 is the maximum: 112 accepted, 119 is the last knob, 120 refused/clamped (`:146-149,166-168`) |
| reconfiguration | 112 → 20 via the command and repeated direct connects (`:149-157`); a refused reconnect cannot move `m_firstCc` because the schema refuses before the handler |
| audio thread | nothing added: this job changes no code. The ancestral bound is a compile-time constant plus one `std::clamp` in `connect()` on the UI thread; `decode()`/`sendPage()` unchanged in shape, no allocation/lock/wait/log added |
| supported platforms | only `std::clamp` (already used at this site) and `static constexpr int`; no Qt-6-only API, no platform header. Verified on this Linux/Qt 6.12 box only; no Qt 5/MSVC/macOS run claimed |

## Commands and exit codes (copied from the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p19-12-port.r2/logs`.
Builds `-j4`; ctest run from `build/tests`; no piped exit codes.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `git merge-base --is-ancestor 24b035c650… HEAD` / `… f80147e689… HEAD` | 0 / 1 | session output quoted above |
| 2 | `cmake --build build --target MidiSurfaceInputTest -j4` | 0 | `build-1-green.log` |
| 3 | `ctest -R '^MidiSurfaceInputTest$' --output-on-failure` | 0 | `test-1-green.log` (1/1 passed) |
| 4 | temporarily revert the ancestral hunks (clamp back to `127 - Knobs + 1`, schema back to `integerProperty(0, 120)`); `git diff -- src/core/RemoteControls.cpp src/core/ControlCommandsRemote.cpp > probe-revert.patch` | 0 | `probe-revert.patch` |
| 5 | `cmake --build build --target MidiSurfaceInputTest -j4` (reverted) | 0 | `build-2-red.log` |
| 6 | `ctest -R '^MidiSurfaceInputTest$' --output-on-failure` (reverted) | **8** | `test-2-red.log` — `FAIL! remoteKnobsStayOffTheChannelModeControllers … Actual (errorKind): 0 Expected (InvalidArgs): 3 Loc: MidiSurfaceInputTest.cpp(137)` |
| 7 | `git apply -R probe-revert.patch` | 0 | `git status` clean of product changes afterwards |
| 8 | `cmake --build build --target zene MidiSurfaceInputTest -j4` (restored) | 0 | `build-3-green.log` |
| 9 | `ctest -R '^MidiSurfaceInputTest$' --output-on-failure` (restored) | 0 | `test-3-green.log` |
| 10 | `cmake --build build --target DeviceCopyTest -j4` | 0 | `build-4-family.log` |
| 11 | `ctest -R '^(MidiSurfaceInputTest\|DeviceCopyTest)$' --output-on-failure` | 0 | `test-4-family.log` (2/2 passed) |
| 12 | snapshot check: parse `commands_snapshot.json`, print `remote.connect` (`first_cc.maximum 112`) | 0 | session output quoted above |
| 13 | `python3 …/qwen/feature_check.py <worktree>` (pre-report) | 0 | `gate-1-pre.log` (8 PASS, `RESULT: PASS`) |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** There is no new product change in this unit. The equivalent
  probe was run this session: reverting the ancestral p18-89 hunks
  (`src/core/RemoteControls.cpp:94` clamp and
  `src/core/ControlCommandsRemote.cpp:112` schema, rows 4-6) makes
  `MidiSurfaceInputTest` FAIL with EXIT 8 at
  `MidiSurfaceInputTest.cpp:137` (actual `errorKind` 0, expected 3).
  Restoring with `git apply -R probe-revert.patch` (EXIT 0, row 7), rebuilding
  (EXIT 0, row 8) and rerunning gives EXIT 0 (row 9), as does the family run
  (EXIT 0, row 11).
- **The test is deterministic: no wall-clock timing, sleeps or races.** All
  values are injected literals (`first_cc` 112/113/120/127/-1, 16, 20; CCs
  112/119/120/123/127) and the MIDI→UI handoff uses the synchronous
  `drainPending()` seam (`include/MidiSurfaceInput.h:103`,
  `MidiSurfaceInputTest.cpp:161-169`) instead of the 15 ms timer. The engine is
  `Engine::init(true)` torn down by `EngineForOneSlot` on every exit path.
- **The fix is at the cause and complete: every caller and sibling was checked.**
  The cause was the page-base bound, duplicated at the schema and the clamp;
  both now read the one constant `RemoteControls::MaxFirstCc`
  (`RemoteControls.h:62`). Sole writer of `m_firstCc` is `connect()` (`:94`,
  default 16 at `RemoteControls.h:91`); sole caller of `connect()` is
  `remoteConnect` (`ControlCommandsRemote.cpp:49-55`). Output (`sendPage`,
  `RemoteControls.cpp:163-174`), input (`decode`, `:152-161`) and `state`
  (`:191`) all read that member, so input and output cannot disagree.
  Sibling commands in `ControlCommandsRemote.cpp`: `remote.disconnect` (no
  `first_cc`), `remote.target` (target/follow only, then `sendPage` with the
  clamped base), `remote.page` (page index only), `remote.state` (reports the
  clamped `first_cc`) — none carries its own CC range, none needed a change,
  and none is changed by this report-only job.
- **No collateral damage.** This job changes no product code, saved data,
  command id, schema or reversibility class, so old projects load exactly as
  before (`first_cc` is session state, never saved:
  `include/RemoteControls.h:49`). The ancestral fix refuses/clamps only
  `first_cc` ≥ 113, every one of which puts a knob on CC ≥ 120; 0..112 and the
  default 16 behave as before (asserted in the test, family run PASS).
- **ALREADY-FIXED evidence.** `include/RemoteControls.h:56-62`,
  `src/core/RemoteControls.cpp:94` (clamp), `:163-174` (output bounded by the
  clamped base, max CC 119), `:157` (input), `src/core/ControlCommandsRemote.cpp:112`
  (schema bound), the passing test at
  `tests/src/core/MidiSurfaceInputTest.cpp:130-170`, and ancestry of
  `24b035c650` (EXIT 0, row 1) whose diff is the same clamp+schema bound as
  p19-12's `f80147e689`.

## Other findings

- The p19-12 original also carried a `static_assert(MaxFirstCc + Knobs <= 120)`
  in `include/RemoteControls.h`. It is absent here; the invariant holds by
  construction (`LastOrdinaryCc = 119`, `MaxFirstCc = 119 - (Knobs - 1)`), so
  this is a compile-time nicety, not a behaviour gap. Not added: a
  report-only ALREADY-FIXED closure must not smuggle in an untestable product
  hunk (the regression test would pass with or without it).
- `MidiController` feedback (`src/core/midi/MidiController.cpp:224-239`) sends
  back the single user-bound input controller of a saved project control. That
  is a different feature from the eight-knob remote page in this finding (the
  CC is chosen per-control in projects/MIDI-learn, not derived from a page
  base), was not part of new-p19-12, and is left alone here.
