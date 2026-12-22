FIXED

Cluster review-d6fdb3dfe-port: MIDI learn pending clear does not cancel late
old-generation publication. This is a port onto this branch (base
`c0482f9ec4`) of the review-d6fdb3dfe fix (`fe96d4a284` seam+tests,
`7620aff725` revalidation), which was not an ancestor of this branch
(`git merge-base --is-ancestor 7620aff725 HEAD` failed this session).
Port commits: `67e1e5269d` (seam + regression tests, red) and
`a56d55b2a8` (revalidation fix, green), plus this report. Combined diff
stat is identical to upstream's: 3 files, 310 insertions, 2 deletions;
the only substantive port difference is preserving this branch's
channel-range constants (`MidiChannelCount`/`MidiControllerCount`,
`src/core/MidiLearn.cpp:78-80`) and its
`outOfRangeChannelIsNotQueuedForTheGuiThread` test, which upstream's
base did not have.

## What was already true here, and what was not

The off-thread publish path was already generation-coherent: the whole
learn state is one lock-free word (pending, armed, channel, controller,
generation `src/core/MidiLearn.cpp:56-74`), every GUI-side change
(`setEnabled`, `setFocusTarget`, `cancelPendingBinding`) bumps the
generation and clears pending in one CAS, and the MIDI input thread
publishes with a single compare-and-swap against the exact word its
armed/focus checks read (`requestBinding`,
`src/core/MidiLearn.cpp:234-235` after the probe). A control-change
parked between check and publish therefore already failed its CAS after
a disarm/cancel/re-arm - the new test
`StaleCcIsNotPublishedAfterDisarmAndRearmInterleave`
(`tests/src/core/MidiLearnThreadTest.cpp:535`) proves that half
deterministically and passed both before and after the fix.

The two GUI-thread binds did **not** revalidate, which is the remaining
hole ("passed armed/focus checks before disarm, then publishes
afterward; stale CC binds new focus on rearm"):

- The immediate path in `handleMidiEvent` captured `seen`, checked
  armed/focus from it, then called `bindFocusedControl` unconditionally.
- `applyPendingBinding` claimed the pending slot by clearing the pending
  bit, but then trusted that claim forever and bound whatever control
  was focused when `bindFocusedControl` read `m_focusTarget`.

Fix (`a56d55b2a8`, `src/core/MidiLearn.cpp` only):

- Immediate path (`src/core/MidiLearn.cpp:285-290`): after the probe
  point, build only if the slot word still equals `seen`; a mismatch
  (a MIDI thread claimed first, changing pending/armed/payload at the
  same generation, or a GUI change moved the generation) drops the CC.
- Deferred path (`src/core/MidiLearn.cpp:322-333`): after claiming,
  build only if the generation still equals the claimed state's
  generation (`kGenerationShift`, `src/core/MidiLearn.cpp:73`); every
  GUI-side change bumps it, so a mismatch drops the already-claimed
  request and leaves nothing waiting.
- Seam (`include/MidiLearn.h:133-146,165,181` `ProbeStage`/
  `ProbeFunction`/`setProbeForTesting`/`invokeProbe`,
  `src/core/MidiLearn.cpp:197-213`, invoked at `:234`, `:285`, `:322`):
  null in production, one lock-free atomic load on armed-CC paths only
  (pinned by a `static_assert`, `src/core/MidiLearn.cpp:51-52`),
  following the codebase's existing probe pattern. No allocation, lock,
  wait or logging added to the MIDI input thread; the disarmed path is
  unchanged (one atomic load in `handleMidiEvent`).

Tests (`tests/src/core/MidiLearnThreadTest.cpp`, existing registered
file, no new file): three deterministic interleavings, each followed
by a fresh control-change that must still bind the re-armed focus
(channel/controller round-trip asserted), proving the drop does not
wedge the learn.

- `:535 StaleCcIsNotPublishedAfterDisarmAndRearmInterleave` - MIDI
  thread parked by the probe immediately before publish; main thread
  runs disarm + cancel + focus-null + re-arm + focus-second; release.
- `:571 StaleCcIsNotBoundImmediatelyAfterRearmInterleaves` - probe runs
  the same sequence re-entrantly on the GUI thread between the
  immediate path's checks and its bind.
- `:597 StaleClaimIsNotBoundAfterRearmInterleavesBeforeApply` - probe
  runs the sequence between the deferred claim and its bind.

Synchronisation is a condition variable inside the probe (plus
re-entrant calls on the GUI thread); there are no sleeps, wall-clock
assertions or scheduler races. The only bounded wait is a 30 s deadlock
guard around `awaitProbeReached()`; no assertion depends on its
duration.

Callers/siblings checked on this branch: `bindFocusedControl` has
exactly two callers (`src/core/MidiLearn.cpp:290` immediate, `:333`
deferred after this fix); production `handleMidiEvent` callers are
`src/core/midi/MidiAlsaSeq.cpp:1109` and
`src/core/midi/MidiClient.cpp:311` (off-thread, unchanged semantics);
the deferred drain is `src/gui/MidiLearnGui.cpp:74` (timer,
unchanged). Behaviour when nothing interleaves is unchanged: the reload
equals `seen` / the generation equals the claimed one, and the
pre-existing immediate, deferred, round-trip and off-state tests pass.

## Commands and EXIT codes (all output in the run log folder)

RED (seam + tests, before the fix):

- `cmake --build build --target MidiLearnThreadTest -j4` (build-1.log)
  EXIT=0
- `ctest -R '^MidiLearnThreadTest$' --output-on-failure` from
  `build/tests` (test-1.log) EXIT=8: exactly the two new bind
  interleavings FAIL (`StaleCcIsNotBoundImmediatelyAfterRearmInterleaves`
  at `tests/src/core/MidiLearnThreadTest.cpp:581` pre-fix numbering in
  the log, `StaleClaimIsNotBoundAfterRearmInterleavesBeforeApply` at
  `:609`); the publish interleaving and all pre-existing tests,
  including `outOfRangeChannelIsNotQueuedForTheGuiThread`, pass.

GREEN (after `a56d55b2a8`):

- `cmake --build build --target MidiLearnThreadTest -j4` (build-2.log)
  EXIT=0
- `ctest -R '^MidiLearnThreadTest$' --output-on-failure` (test-2.log)
  EXIT=0

4b proof (revert the fix commit only; the seam is a separate commit
because the tests compile against its API, so reverting the whole
product diff would remove the API rather than the behaviour):

- `git diff HEAD~1 -- src/core/MidiLearn.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` EXIT=0
- `cmake --build build --target MidiLearnThreadTest -j4` (build-3.log) EXIT=0
- `ctest -R '^MidiLearnThreadTest$' --output-on-failure` (test-3-red.log) EXIT=8
- `git apply .../logs/fix.patch` EXIT=0
- `cmake --build build --target MidiLearnThreadTest -j4` (build-4.log) EXIT=0
- `ctest -R '^MidiLearnThreadTest$' --output-on-failure` (test-4.log) EXIT=0

Family (`zene` rebuilt, header changes included):

- `cmake --build build --target zene MidiLearnTest MidiLearnGuiTest ControllerSurfaceTest ControlSuccessPathsTest AccessibilityHelperTest -j4` (build-5.log) EXIT=0
- `ctest -R '^(MidiLearnTest|MidiLearnThreadTest|MidiLearnGuiTest|ControllerSurfaceTest|AccessibilityHelperTest|ControlSuccessPathsTest)$' --output-on-failure` (test-5.log) EXIT=8: MidiLearnTest, MidiLearnThreadTest, MidiLearnGuiTest and AccessibilityHelperTest pass; ControllerSurfaceTest (1 failure: `TemplatesSaveListReadAndApply`) and ControlSuccessPathsTest (3 failures, template/cache file writes under `~/Documents/Zene Studio/...`) fail on filesystem writes this diff does not touch. Proven pre-existing below.
- Baseline with fix reverted: build ControllerSurfaceTest +
  ControlSuccessPathsTest (build-6.log) EXIT=0, same two tests
  (test-6-baseline.log) EXIT=8 with the identical 4 failures; fix
  restored and `zene` + MidiLearnThreadTest rebuilt (build-7.log)
  EXIT=0.

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (gates-1.log) EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS).

No new product file, so no `tests/fork-sources.txt` change was needed
(`MidiLearnThreadTest.cpp` was already registered; `include/MidiLearn.h`
and `src/core/MidiLearn.cpp` are fork-new files already in the
manifest, and the gate confirms). No control command was added. No
saved-data format changed: bindings are still ordinary
`MidiController`/`ControllerConnection` pairs serialised as before
(`MidiLearnTest`, including the project round-trip and off-state flood
cases, passes in the family run).

Realtime/undo: nothing new runs on the audio thread; the MIDI input
thread gains only the probe-pointer load on the already-armed CC path
(null in production, lock-free per the added `static_assert`), no
allocation, lock, wait, log or signal. The two revalidations are single
atomic loads on the GUI thread. No undo or command surface is touched.

## Self-check

- "The regression test FAILS with your product change reverted and PASSES with it (exit codes)." - Yes, twice: first red run test-1.log EXIT=8 (the two bind interleavings fail; publish passes, as its CAS was already correct), and the 4b revert/restore cycle test-3-red.log EXIT=8 -> test-4.log EXIT=0, builds EXIT=0 throughout (build-3/build-4). The reverted unit is the fix commit `a56d55b2a8` (seam kept, see above for why).
- "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)." - Seam: `MidiLearn::ProbeStage` probe (`include/MidiLearn.h:133-146`, `invokeProbe` at `src/core/MidiLearn.cpp:234,285,322`), installed via `setProbeForTesting`. Mode 1 parks the MIDI thread on a condition variable before publish while the main thread performs disarm/cancel/re-arm/refocus in a fixed order; modes 2/3 run that same fixed sequence re-entrantly on the GUI thread at the bind points. No sleeps; the 30 s `wait_for` is a deadlock guard only.
- "The fix is at the cause and complete: every caller and sibling checked." - All three publication points are covered coherently: MIDI-thread publish (pre-existing CAS on `seen`, `src/core/MidiLearn.cpp:235`, now deterministically tested), GUI immediate bind (full-word revalidation, `:286`), deferred bind (generation revalidation, `:329`). `bindFocusedControl` has exactly those two callers (`:290`, `:333`). Production callers checked: `src/core/midi/MidiAlsaSeq.cpp:1109`, `src/core/midi/MidiClient.cpp:311`, `src/gui/MidiLearnGui.cpp:74`. No control-command file changed; no command added.
- "No collateral damage: old projects and saved data still load as before; limits do not hit legitimate callers." - No format, limit or threshold added. `MidiLearnTest` (round-trip, off-state flood) passes (test-5.log). The two family failures reproduce identically with the fix reverted (test-6-baseline.log EXIT=8), so they are pre-existing environment failures, listed under Other findings.
- ALREADY-FIXED/FALSE-POSITIVE item: not claimed. Verdict is FIXED as a port: the publish half was already generation-correct on this branch (cited above), the immediate/deferred bind halves were not, and upstream commits `fe96d4a284`/`7620aff725` were not ancestors of this branch this session (`git merge-base --is-ancestor` check above). Local TSan does not run on this box (per brief); races are argued from the atomics/CAS design and the deterministic interleavings, not from a TSan run.

## Other findings

- `ControllerSurfaceTest::TemplatesSaveListReadAndApply` and
  `ControlSuccessPathsTest` template/cache tests fail in this
  environment on writes under `~/Documents/Zene Studio/presets/...` and
  the QStandardPaths cache location (test-5.log, test-6-baseline.log;
  identical with this fix reverted). Unrelated to MIDI learn; not fixed
  here.
