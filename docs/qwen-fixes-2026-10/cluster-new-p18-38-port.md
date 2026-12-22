FIXED

# cluster new-p18-38-port: Base-instrument note-offs consume accepted notes before skipped ones

## Verdict: REAL, not already fixed on this branch

The upstream fix `4cd174c26e` ("fix(cluster new-p18-38): pair direct base-instrument note-offs
FIFO/channel with their note-ons") exists in history but is not an ancestor of this branch
(`git merge-base --is-ancestor 4cd174c26e HEAD` returned 1), and the buggy code was still present
before this change. The finding's historical line numbers point at:

- `src/core/InstrumentLayers.cpp` (before this fix, lines 473-474): direct base-instrument offs
  consumed the accepted counter first and the skipped counter only afterwards:

  ```cpp
  if (consumePending(m_baseAccepted[at])) { return true; }
  return !consumePending(m_baseSkipped[at]);
  ```

  `m_baseAccepted` / `m_baseSkipped` were plain per-key counters (`include/InstrumentLayers.h`,
  before this fix lines 208-210), filled in note-on order (`baseTakesNoteOn`). With a skipped
  same-key note-on followed by an accepted one `[S, A]`, the skipped note's off arrives first: it
  consumes the accepted count and is forwarded to the base instrument (extra note-off), while the
  accepted note's later off consumes nothing and is swallowed. The base instrument's pairing is
  inverted, exactly as the finding says.

This branch also carried `new-p18-37`'s trailing `int baseVelocity` parameter on `baseTakesNoteOn`
(defaulting to `MidiDefaultVelocity`) and its `volumeOfVelocity(velocity, baseVelocity)` scaling;
the port keeps both unchanged.

## Fix at the cause

Direct base-instrument note-on outcomes now live in bounded per-key FIFOs, consumed oldest-first
and channel-aware where the event carries a channel, matching the live-layer routes' design:

- `include/InstrumentLayers.h:90-98` documents the bounded FIFOs and declares
  `MaxActiveBaseNotesPerKey = 128`; `:161-163` adds trailing `int channel = -1` to
  `baseTakesNoteOn` (after the preserved `baseVelocity`) and `baseTakesNoteOff`; `:206-222`
  declares `BaseNoteQueue` / `BaseKeyRoutes` (`pending` + `overflow`) and the helpers; `:234`
  replaces the two counter arrays with `std::array<BaseKeyRoutes, NumKeys> m_baseRoutes`.
- `src/core/InstrumentLayersBaseNotes.cpp` (new TU, split out for the file-length ratchet):
  `baseTakesNoteOn` (`:83`) admits the outcome via `admitBaseNoteOn` (`:155`), keeping
  `volumeOfVelocity(velocity, baseVelocity)` (`:57-58`); `baseTakesNoteOff` (`:101`) takes the
  oldest overflow matching outcome, else the oldest pending matching outcome
  (`takeOldestBaseNote`, `:131`), returning its accepted bit; an unmatched off forwards as before.
  Channel code 0 is a wildcard (unknown channel `-1` or outside 0..15), otherwise MIDI channel + 1
  (`:64-70, 77-81`). When `pending` is full its oldest outcome is stolen into `overflow`; when
  both are full (256 pending outcomes for one key) the oldest overflow outcome is dropped
  (`:155-178`), the same bounded-FIFO trade-off documented for live routing.
- `src/tracks/InstrumentTrackNotes.cpp:381,408` - the only product callers pass
  `event.channel()` to both the note-on gate and the note-off gate (both audio-thread paths).
- Clearing/reconfiguration: `InstrumentLayers::clear()` (`src/core/InstrumentLayers.cpp:303`, also
  reached by `loadSettings`) and channel-wide clear controllers in `forwardInEvent`
  (`src/core/InstrumentLayers.cpp:564`) now call `clearBaseRoutes()` (`InstrumentLayersBaseNotes.cpp:180`).
  The `volumeOfVelocity` helper and base gate bodies moved out of `src/core/InstrumentLayers.cpp`.

Callers and siblings checked:

- Clip-handle path (`NotePlayHandle` play/`noteOff` through `processOutEventForNote`, carrying the
  per-handle `m_baseInstrumentNoteAccepted` atomic) bypasses the FIFOs unchanged; its exact pairing
  is covered by `InstrumentLayersCommandsTest::overlappingClipNotesKeepTheirOwnBaseNoteOffRouting`
  (passing).
- Live layer routing (`forwardInEvent` / `liveLayersFor` / `admitLiveNoteOn`) is unchanged except
  for the additional base-route clear on channel-wide stop controllers.
- Existing `baseTakesNoteOn` two-argument callers (`InstrumentLayersCommandsTest`,
  `InstrumentLayerZonePublishTest`) keep compiling via defaults; `baseTakesNoteOff` keeps its
  one-argument form with wildcard channel behavior.
- `basePlays` and the live-route `consumePending` path remain unchanged; `basePlays` is not
  re-decided by this fix.

Realtime: the entry rings are fixed-size atomic arrays (`entries` 128 each), with bounded scans and
CAS state transitions like `rememberLiveLayers`/`takeOldestLiveLayers`; no allocation, free, lock,
wait, log or Qt call was added on the note paths. No control command, undo step or saved format
changed. TSan does not run on this box, so the race reasoning is by construction (one CAS winner per
entry, losers rescan), not verified by TSan.

## Regression tests and test matrix

New binary `tests/src/core/InstrumentLayersBaseNoteOffTest.cpp` (registered in `tests/CMakeLists.txt`,
`tests/all-sources.txt`, `tests/fork-sources.txt`) needs no loadable instrument device (uses a
layer-0 zone to gate the base instrument and a counting probe instrument through the real
`processOutEvent` path):

- Normal + failure path: `directSkippedFirstBaseOffIsSwallowedBeforeAcceptedOff` (`:123`) sends
  skipped channel 0 velocity 127 then accepted channel 1 velocity 64, then offs in on-order:
  first off must deliver 0 base note-offs, second off must deliver 1.
- Channel order: `directAcceptedChannelBaseOffReleasesAcceptedNoteFirst` (`:143`) sends the same
  pair but channel 1's off first: accepted off delivers 1 at once; channel 0's later skipped off
  adds nothing.
- Exhaustion: `directBaseOffsKeepOrderBeyondPendingCap` (`:163`) sends an unmatched off (must
  forward: `true`), then 130 alternating skipped/accepted outcomes crossing the 128-pending cap
  into overflow, and asserts every off returns the on-order accepted bit. This fails on the
  unfixed counters (`orderKept` false).
- Reconfiguration: `InstrumentLayersCommandsTest::overlappingSameKeyBaseNotesKeepTheirNoteOffs`
  (`:166-207`) now expects the documented on-order pairing for its `[skipped, accepted]` mixed pair
  (`!firstMixedOff`, `secondMixedOff`), not the old accepted-first expectation; it still checks
  every off distinctly and all other same-key cases. `clearBaseRoutes` covers `clear()`/load and
  channel-wide controller clears.
- Determinism: fixed keys 115/116, fixed velocities 64/127, synchronous `processOutEvent` /
  public note-path calls read immediately; no wall clock, sleep, timer, thread or race; no QSKIP.
- Audio-thread constraints: as above; note paths use only preallocated atomics and bounded loops.
- Platform/build: uses C++20 `std::array` / `std::atomic` and existing test APIs; no Qt-6-only API.
  Only GCC/libstdc++ here; a Qt 5 or MSVC build was not run.

## Commands and exit codes (copied from this session's logs)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-38-port.r2/logs/`.

| Step | Command | Log | EXIT |
|---|---|---|---:|
| Build new test target before any fix (first attempt, CMake target not yet regenerated) | `cmake --build build --target InstrumentLayersBaseNoteOffTest -j4` | `build-5.log` | 2 |
| Trigger CMake regeneration with the existing product target | `cmake --build build --target zene -j4` | `build-6.log` | 0 |
| Build new test target on unfixed product | `cmake --build build --target InstrumentLayersBaseNoteOffTest -j4` | `build-7.log` | 0 |
| RED: run new test on unfixed product (2 slots fail) | `cd build/tests && ctest -R '^InstrumentLayersBaseNoteOffTest$' --output-on-failure` | `test-2.log` | **8** |
| Build product + family targets with fix | `cmake --build build --target zene InstrumentLayersBaseNoteOffTest InstrumentLayersCommandsTest InstrumentLayerZonePublishTest InstrumentRoutingTest -j4` | `build-8.log` | 0 |
| Family run before building needed instrument plugin (3 unrelated fixture slots fail: no loadable instrument) | `cd build/tests && ctest -R '^(InstrumentLayersBaseNoteOffTest\|InstrumentLayersCommandsTest\|InstrumentLayerZonePublishTest\|InstrumentRoutingTest)$' --output-on-failure` | `test-3.log` | 8 |
| Build loadable instrument plugin for fixture slots | `cmake --build build --target audiofileprocessor -j4` | `build-9.log` | 0 |
| GREEN family run (4/4 passed, including new test) | same ctest command as above | `test-4.log` | **0** |

Procedure 4b (save product patch, reverse it, prove test fails, reapply, prove passes):

| Step | Command | Log/evidence | EXIT |
|---|---|---|---:|
| Save product-only patch and reverse it | `git add -N src/core/InstrumentLayersBaseNotes.cpp && git diff -- include/InstrumentLayers.h src/core/CMakeLists.txt src/core/InstrumentLayers.cpp src/core/InstrumentLayersBaseNotes.cpp src/tracks/InstrumentTrackNotes.cpp > .../logs/fix.patch; git apply -R .../logs/fix.patch` | `fix.patch` created; shell `PATCH_EXIT=0`, `REVERSE_EXIT=0` | 0 / 0 |
| Rebuild with fix reverted | `cmake --build build --target InstrumentLayersBaseNoteOffTest -j4` | `build-10.log` | 0 |
| Run regression test without fix (must fail) | `cd build/tests && ctest -R '^InstrumentLayersBaseNoteOffTest$' --output-on-failure` | `test-5.log` (2 slots fail: `afterFirstOff` 1 vs 0, `orderKept` FALSE) | **8** |
| Reapply fix | `git apply .../logs/fix.patch` | shell `APPLY_EXIT=0` | 0 |
| Rebuild with fix restored | `cmake --build build --target zene InstrumentLayersBaseNoteOffTest InstrumentLayersCommandsTest InstrumentLayerZonePublishTest InstrumentRoutingTest -j4` | `build-11.log` | 0 |
| Run regression test with fix (must pass) | `cd build/tests && ctest -R '^(InstrumentLayersBaseNoteOffTest\|InstrumentLayersCommandsTest\|InstrumentLayerZonePublishTest\|InstrumentRoutingTest)$' --output-on-failure` | `test-6.log` (4/4 passed) | **0** |
| Rebuild other directly-including test targets after header change | `cmake --build build --target ArticulationPlaybackTest InstrumentSetupUiTest LayerRoutedBusMixTest -j4` | `build-13.log` | 0 |
| Run those tests | `cd build/tests && ctest -R '^(ArticulationPlaybackTest\|InstrumentSetupUiTest\|LayerRoutedBusMixTest)$' --output-on-failure` | `test-7.log` (3/3 passed) | 0 |
| Attempt full-tree build (refused by lane guard: full builds are parent's job) | `cmake --build build -j4` | `build-12.log` | 97 |

## Gates

| Command | Log | EXIT |
|---|---|---:|
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p18-38-port` before staging new files (manifest recipe sees only tracked files; fork-sources/all-sources failed only because the new test/source were untracked) | `gates-1.log` | 1 |
| Staged explicit paths (`include/InstrumentLayers.h`, `src/core/CMakeLists.txt`, `src/core/InstrumentLayers.cpp`, `src/core/InstrumentLayersBaseNotes.cpp`, `src/tracks/InstrumentTrackNotes.cpp`, `tests/CMakeLists.txt`, `tests/all-sources.txt`, `tests/fork-sources.txt`, `tests/src/core/InstrumentLayersCommandsTest.cpp`, `tests/src/core/InstrumentLayersBaseNoteOffTest.cpp`, `tests/upstream-modifications.txt`) and reran the same gate command | `gates-2.log` | **0** |

`gates-2.log` table:

```
feature-check kads-new-p18-38-port (base 1175fb927, 11 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Registration: `src/core/InstrumentLayersBaseNotes.cpp` added to `src/core/CMakeLists.txt` and the
scope manifests; new test added to `tests/CMakeLists.txt`, `tests/all-sources.txt`,
`tests/fork-sources.txt`; both inherited CMakeLists changes carry reasons in
`tests/upstream-modifications.txt`.

## Self-check

- **REAL/FIXED evidence (not ALREADY-FIXED or FALSE-POSITIVE).** Before the fix
  `src/core/InstrumentLayers.cpp:473-474` consumed `m_baseAccepted` before `m_baseSkipped`, and the
  branch's `4cd174c26e` fix was not an ancestor (`git merge-base --is-ancestor` returned 1). RED
  shows the regression test failing on that code (`test-2.log`, exit 8; `test-5.log`, exit 8) and
  GREEN shows it passing with the fix (`test-4.log`, `test-6.log`, exit 0). The
  ALREADY-FIXED/FALSE-POSITIVE code/contract check does not apply because the verdict is FIXED.
- **Fails without the fix, passes with it.** Both the initial RED (`test-2.log`) and the 4b
  patch-reversal loop (`build-10.log` exit 0, `test-5.log` exit 8 → `git apply` exit 0,
  `build-11.log` exit 0, `test-6.log` exit 0) were run in this session.
- **Deterministic.** No wall clock, sleep, timer, thread, signal or skip in the new test:
  fixed keys/velocities, synchronous calls, immediate counter reads. No QSKIP/QEXPECT_FAIL added.
- **Cause-complete and consistent.** Both product callers pass the event channel
  (`InstrumentTrackNotes.cpp:381,408`); clip-handle pairing keeps its exact per-handle atomic;
  `clear()`/`loadSettings` and channel-wide clear controllers clear both route families; the
  `new-p18-37` `baseVelocity` scaling is preserved in `InstrumentLayersBaseNotes.cpp:57-58,83`.
- **No collateral damage.** No project format, command schema, undo step or control command
  changed; existing two-argument callers keep wildcard behavior; unmatched offs still forward;
  family tests 4/4 and three directly-including UI/note tests 3/3 passed after the fix.
- **Realtime/undo/commands.** Fixed atomic arrays and bounded loops only; no allocation, lock,
  wait, log or Qt call on note paths; no command or undo change (ControlCommandsSnapshot canary
  untouched).
- **Not verified here.** TSan does not run on this box (race reasoning by construction only);
  TSan/Qt 5/MSVC builds not run. More than 256 pending same-key direct outcomes drops the oldest
  overflow outcome (documented bounded FIFO trade-off; 130-outcome exhaustion path tested).

## Other findings

- `InstrumentTrack::sendNoteOff`'s running-note count `m_runningMidiNotes[key]` is channel-blind,
  so a forwarded unmatched off on another channel can still decrement it. Pre-existing, outside
  this finding (pairing gate is fixed; the count belongs to parts/voice bookkeeping), not changed.
- A full-tree `cmake --build build -j4` is refused by the lane guard (exit 97); named targets were
  built instead, including all directly-including family/UI tests. Other unrelated test targets
  were not rebuilt after the header layout change by this session.
