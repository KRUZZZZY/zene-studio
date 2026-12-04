ALREADY-FIXED

# Cluster 4556 - MIDI-mapped parameter changes lose their sample offsets

## Verdict
The defect described (parameter point always added at sample 0) is not present on this branch. It was
fixed by commit d92e543437 ("0.5.0 catch-up wave 1", W4), an ancestor of HEAD
(`git merge-base --is-ancestor d92e543437 HEAD` -> exit 0), and refined by 35b6c80662.

## Evidence (code)
- `plugins/Vst3Effect/Vst3MidiMapping.cpp:62` `MidiControllerMap::apply(midi, changes, sampleOffset)` takes the
  offset; `:82` adds the point at `sampleOffset` (`addBoundedPoint(queue, sampleOffset, value)`), and the
  deferred (full-queue) path at `:87-110` / `:112-131` keeps the newest point at its own `sampleOffset`.
- The caller passes the event's own frame, clamped to the request: `plugins/Vst3Effect/Vst3MidiEvent.cpp:194-200`
  (`lastFrame = max(frames-1, 0)`; `controllers->apply(scratch[i], changes, std::clamp(scratch[i].frameOffset, 0, lastFrame))`).
  This is exactly the finding's proposed fix (clamped `frameOffset`).
- The old code (`queue->addPoint(0, value, ...)`) was removed in d92e543437
  (`git show d92e543437 -- plugins/Vst3Effect/Vst3MidiMapping.cpp`).
- The only product caller of `apply` is `drainMidiIntoEventList` (Vst3MidiEvent.cpp:199); the header default
  `sampleOffset = 0` (Vst3MidiMapping.h:66) is used only by direct test calls.

## Evidence (existing regression tests, run this session)
`tests/src/plugins/Vst3HostTest.cpp:521` `testMappedControllersKeepTheirFrame` (pressure at 700, CC at 300,
a frame past the block bounded to Frames-1), also `testAFullParameterQueueKeepsTheNewestValue` (:576) and
`testAliasedControllersKeepNewestDeferredPoint` (:601).

Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4556.r1/logs/):
- Unmodified code: `cmake --build build --target Vst3HostTest -j4 > build-1.log 2>&1` EXIT=0;
  `cd build/tests && ctest -R Vst3Host --output-on-failure > test-1.log 2>&1` EXIT=0 (1/1 passed).
- Mutation proving the tests catch the bug (temporarily changed Vst3MidiMapping.cpp:82 to use offset `0`,
  i.e. the reported behaviour; restored afterwards, `git status` clean): build-2.log EXIT=0; test-2.log
  ctest EXIT=8, failures `testMappedControllersKeepTheirFrame` (Vst3HostTest.cpp:538),
  `testAFullParameterQueueKeepsTheNewestValue` (:596), `testAliasedControllersKeepNewestDeferredPoint` (:620).
- Restored code: `cmake --build build --target Vst3HostTest -j4 > build-3.log 2>&1` EXIT=0;
  `ctest -R Vst3Host --output-on-failure > test-3.log 2>&1` EXIT=0; `./Vst3HostTest > test-3-direct.log 2>&1`
  EXIT=0, "Totals: 25 passed, 0 failed, 0 skipped" including `PASS testMappedControllersKeepTheirFrame()`.

No product change was made, so there is no new regression test and no fix.patch.

## Self-check
- Verdict backed by file:line and by a mutation run in this session (above).
- Test fails reverted / passes with fix: no product change is made, so the "fix" is already in place. The
  existing tests fail with the reported behaviour reinstated (test-2.log, ctest EXIT=8) and pass with the
  branch code (test-3.log ctest EXIT=0, direct run EXIT=0).
- Determinism: the tests push `MidiEventIn` values with explicit `frameOffset`s into a `MidiQueue` and call
  `drainMidiIntoEventList` synchronously; no clocks, sleeps or threads.
- Callers/siblings: sole product caller of `apply` is Vst3MidiEvent.cpp:199; `defer`/`flush` and
  `sliceParameterChanges` (Vst3MidiMapping.cpp:87-173) all keep offsets. Non-controller events keep the
  inherited `clamp(frameOffset, 0, frames)` rule (Vst3MidiEvent.cpp:207).
- Collateral damage: none, nothing changed.
- ALREADY-FIXED proof: Vst3MidiMapping.cpp:82 and Vst3MidiEvent.cpp:199-200 (above).
- No product or test file changed; no registration, complexity or file-length impact.
- Delegation: Haiku ran the three build + ctest runs; I made and reverted the temporary mutation myself.

## Other findings
None.

Delegation: Haiku ran the builds/test runs (build-1..3, test-1..3).

## Round 2 re-verification (run 4556.r2, logs in /home/kruzzzzy/.config/kads/zene/state/runs/4556.r2/logs/)
Round 1 produced the same verdict; round 2 re-ran every step in this session so the evidence is fresh.
- Unmodified code: `cmake --build build --target Vst3HostTest -j4 > build-1.log 2>&1` EXIT=0;
  `cd build/tests && ctest -R Vst3Host --output-on-failure > test-1.log 2>&1` EXIT=0 (1/1 passed).
- Mutation (Vst3MidiMapping.cpp:82 temporarily changed to `addBoundedPoint(queue, 0, value)` / `defer(key, 0, value)`,
  the reported behaviour): build-2.log EXIT=0; test-2.log ctest EXIT=8, "22 passed, 3 failed":
  `testMappedControllersKeepTheirFrame` (Vst3HostTest.cpp:538, 1 point vs expected 2),
  `testAFullParameterQueueKeepsTheNewestValue` (:596), `testAliasedControllersKeepNewestDeferredPoint` (:620).
- Restored (`git status` clean, no product diff): build-3.log EXIT=0; test-3.log ctest EXIT=0;
  `./Vst3HostTest > test-3-direct.log` EXIT=0, "Totals: 25 passed, 0 failed, 0 skipped".
- No product or test file changed, so there is no fix.patch; the mutation stands in for the revert.
- Delegation (round 2): Haiku ran build-1/test-1, build-2/test-2 and build-3/test-3/test-3-direct; I made and reverted the mutation myself.
