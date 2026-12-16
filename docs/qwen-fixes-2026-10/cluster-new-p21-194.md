ALREADY-FIXED

## new-p21-194 - ALREADY-FIXED

The finding is the instrument-teardown timing hole already fixed on this branch by clusters
5186 / new-p12-159 (and re-checked as new-p15-133). The finding's line numbers are the pre-fix
snapshot: `src/core/Instrument.cpp:92-99` is `Instrument::~Instrument()` at today's `:77-83`.

What the code does now (all read this session):

- `src/tracks/InstrumentTrack.cpp:252-258` - `InstrumentTrack::destroyInstrument()` emits
  `m_instrument->aboutToBeDestroyed()` and only then deletes the instrument. The emit runs on the
  control thread BEFORE the instrument's derived destructor, so a handler sees the instrument
  intact.
- `src/tracks/InstrumentTrack.cpp:236, 1343, 1378, 1408, 1415, 1496, 1517` - every place an
  instrument is deleted goes through that helper (the track destructor plus the load/replace/
  failure paths of `loadTrackSpecificSettings`, `loadConvertedInstrument`, `loadInstrument` and
  `setInstrumentForTest`). There is no other `delete` of an `Instrument` in product code.
- `src/core/Instrument.cpp:77-83` - `~Instrument()` keeps its emit as the documented fallback for
  an instrument destroyed outside a track. It is not the path the product uses for a track's
  instrument.
- `src/core/ModulationLayerPublisher.cpp:240-246` - the only handler connected to
  `Instrument::aboutToBeDestroyed` in the product retires its own per-slot atomics
  (`retireTarget`), it never dereferences the instrument's derived members or output buses, so
  even the fallback emit cannot use destroyed derived state.
- `include/Instrument.h:294-296` - the signal's contract, "emitted before Instrument's state is
  torn down", is honoured by the owner-side emit above.
- The two fix commits are ancestors of HEAD:
  `git merge-base --is-ancestor eb81efcba1 HEAD` EXIT=0 and
  `git merge-base --is-ancestor f5cd870bbd HEAD` EXIT=0.

Existing regressions (`tests/src/core/ModulationAudioViewTest.cpp`):

- `:374` `anInstrumentTargetIsRetiredWhenDestroyed` - destroying an instrument retires its slot
  (the standalone fallback path).
- `:410` `aLoadedInstrumentReplacementClosesTheTargetBeforeTheInstrumentTearsDown` - the probe
  instrument reads the publisher token from its OWN destructor and asserts the target was already
  closed when teardown began.
- `:428` `aLegacyInstrumentReplacementClosesTheTargetBeforeTheInstrumentTearsDown` - the same
  through the legacy loader branch.

They are deterministic: the probe checks `publisher.targetAlive(0, token)` synchronously from its
destructor, inside `destroyInstrument()`'s emit. No sleep, timer, thread or wall clock.

## Commands and EXIT codes (run in this worktree this session)

```
cmake --build build --target ModulationAudioViewTest -j4 > <logs>/build-1.log 2>&1        EXIT=0
cd build/tests && ctest -R '^ModulationAudioViewTest$' --output-on-failure > <logs>/test-1.log 2>&1   EXIT=0
./build/tests/ModulationAudioViewTest > <logs>/test-1b.log 2>&1                          EXIT=0  ("Totals: 17 passed, 0 failed")
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/feature-check-1.log 2>&1  EXIT=0  (RESULT: PASS)
```

`<logs>` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-194.r1/logs`.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  This unit has no new product change (ALREADY-FIXED), so there is no product diff of this unit to
  revert. The existing regressions pass on HEAD: `ctest -R '^ModulationAudioViewTest$'` EXIT=0,
  and the direct run EXIT=0 with 17 passed. The negative control for the underlying fix was run in
  the new-p15-133 unit (removing the publisher's instrument watch: EXIT=8 with the three
  instrument tests failing); it is prior evidence, not re-run here.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is the probe
  instrument's own destructor calling `publisher.targetAlive(0, g_probeToken)` synchronously
  inside `destroyInstrument()`'s emit; the token is a captured constant and the driving thread is
  the control thread. No timer, no thread, no sleep.
- **The fix is at the cause and complete.** The cause is "the token protected only the model and
  the notification came from a base destructor". The owner now notifies before deletion at all 7
  deletion sites; the only `delete` of an instrument is inside the helper; the four
  `Instrument::instantiate()` call sites all follow a `destroyInstrument()`; `InstrumentLayer`'s
  instrument is hosted in a private `InstrumentTrack`, so it is covered too.
- **No collateral damage.** No product, save-format or control-command file is changed in this
  unit, so old projects load, save and render exactly as before. The fallback emit stays for
  instruments destroyed outside a track.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** `src/tracks/InstrumentTrack.cpp:255` (emit) + `:256` (delete);
  `src/core/ModulationLayerPublisher.cpp:242-245` (the handler only retires its own atomics);
  `include/Instrument.h:294-296` (the contract); and the two ancestor commits confirmed above.

## Other findings

- None in this unit's scope. The finding duplicates the instrument half of cluster 5186 /
  new-p12-159 / new-p15-133; the patrol's line numbers predate those fixes.
