FIXED

# Cluster new-p12-252 - GUI can read a mixed SlicerT playhead snapshot

Verdict: **FIXED** (round 2). Round 1's compare-exchange version claim was sent back on two
review points, both correct: the publisher could spin on the audio thread behind a preempted
holder, and the relaxed payload stores did not formally synchronize with the reader's acquire
fence, so a mixed tuple was still formally reachable. Round 2 replaces that design with one
packed atomic word; the round-1 design and its proofs are superseded by the evidence below
(round-1 logs remain in `new-p12-252.r1/logs`).

## The defect (unchanged from round 1)

- Originally `plugins/SlicerT/SlicerT.cpp:471-488` (pre-fix): `publishPlayhead` stored current,
  start and end as three separate relaxed atomics; `pollPlayhead` loaded them separately and
  emitted `isPlaying(current, start, end)`. A GUI poll between the stores combined one
  publication's current with another's bounds.
- Writers: every exit of `playNoteImpl` (`SlicerT.cpp:346-348` final form) and
  `deleteNotePluginData` (`:369`) publish either `(currentNote, sliceStart, sliceEnd)` or the
  stop tuple `(-1, 0, 0)`. Reader: the view's 20 ms timer (`SlicerTView.cpp:67-69`); receiver
  draws the three values as slice highlight + playhead line (`SlicerTWaveform.cpp:90,294-304`).
- Sibling checked: `AudioFileProcessor`'s playhead poll (`AudioFileProcessor.cpp:282-294`) is
  a single atomic frame count - one value cannot mix across publications. Its stutter
  continuation packing packed one word the same way (`AudioFileProcessor.h:160-184`).

## Round 2 design: one packed atomic word

- `plugins/SlicerT/SlicerT.h:180`: the three value atomics and the round-1 sequence are
  replaced by `std::atomic<std::uint64_t> m_playhead{0}`.
- `plugins/SlicerT/SlicerT.cpp:107-151`: the layout. Current occupies 22 bits (code 0 = stop
  sentinel; codes 1..2^22-1 map fraction 0..1), start and end 21 bits each (0..2^21-1 map
  0..1). `quantizeFraction` (`:125-130`) clamps and rounds to nearest (non-positive/NaN -> 0,
  >=1 -> max), is monotonic, and is branch-only integer/float arithmetic.
- `plugins/SlicerT/SlicerT.cpp:533-541`: `publishPlayhead` is the hook call plus **one**
  relaxed store of the packed word. No loop, no claim, no sequence: a publisher never waits
  for another publisher, a preempted publisher blocks nobody, and any number of render-thread
  publishers produce whole tuples (last store wins, whole).
- `plugins/SlicerT/SlicerT.cpp:543-553`: `pollPlayhead` makes **one** relaxed load and decodes
  it. Coherence needs no cross-object ordering argument: a load of one atomic object returns
  exactly one store's whole word from that object's modification order, so the decoded tuple
  is always one publication - the relaxed ordering is sufficient here precisely because there
  is a single object (the same reasoning as `AudioFileProcessor`'s stutter word). The round-1
  hole (new relaxed payload read under an old sequence) cannot arise: there is no payload
  outside the word.
- `plugins/SlicerT/SlicerT.cpp:45-51`: `static_assert` the word is always lock-free.
- Precision: the three fractions are GUI drawing coordinates (highlight rect + line position
  on a waveform at most ~10000 px wide). Quantization steps are 1/4194302 (current) and
  1/2097151 (bounds) of the sample - under 1e-6, i.e. under 0.01 px at any width, and zero
  effect on rendered audio (pack/unpack never touch the audio path's samples). Inputs outside
  [0,1] clamp; NaN maps to 0 (bounds) or the stop sentinel (current) instead of UB. The stop
  tuple `(-1, 0, 0)` packs to word 0, exactly the member's initial value, and shown-tuple
  coalescing (`:548`) is unchanged.
- All seven publish call sites, the `isPlaying` signature (`SlicerT.h:55`), save/load and the
  render path are untouched. No command or undo change.

## Regression test (round 2)

`tests/src/plugins/SlicerTPlayheadSnapshotTest.cpp` (sources compiled into the test binary with
`LMMS_TESTING`, the `SlicerTSliceDetectionTest` shape). Deterministic: the hook runs inside
`publishPlayhead` at the publication boundary on the publishing stack and polls or publishes
synchronously there; no thread, sleep or clock. Tuple equality uses a 1e-6 tolerance for the
packed fractions (`matches()` in the test); the stop tuple is exact; coherence (position
inside its own bounds, monotonic quantization preserves it) is asserted exactly.

| case | what it drives | what it asserts |
| --- | --- | --- |
| `pollInTheMiddleOfAPublishEmitsNothing` | seed A `(0.375, 0.25, 0.5)`; poll inside the publish of B `(0.75, 0.5, 1.0)`; poll inside the publish of the stop tuple | 0 emissions during either mid-publish poll; next poll emits B whole, then the stop tuple exactly |
| `soundingSliceNotePublishesOneCoherentTuple` | one real rendered period of slice note index 1 (`0.25..0.5`), poll inside its publish | 0 emissions at the hook; next poll emits one coherent tuple with bounds `0.25/0.5` |
| `interleavedSecondPublisherCannotMixTheTuple` (new in round 2) | hook publishes a second tuple C `(0.625, 0.5, 0.75)` whole and polls, while the outer publisher B is at its publication boundary; then B lands | emissions are exactly C whole, then B whole, each coherent; no mixed tuple; against the round-1 CAS design this case deadlocks (see table row 2) |

## Commands and EXIT codes (this run, logs in `.../new-p12-252.r2/logs`)

| # | command | log | EXIT |
|---|---------|-----|------|
| 1 | updated test (tolerance + interleaved case) built against the round-1 product; run the two round-1 cases directly | `build-1.log`, `test-1-red-old-cases.log` | 0 / 0 |
| 2 | `timeout 20 ./SlicerTPlayheadSnapshotTest interleavedSecondPublisherCannotMixTheTuple` against round-1 code: the nested publisher spins in the CAS claim loop behind the outer publisher waiting on the hook - killed by timeout, case never completes | `test-2-red-interleaved-hang.log` | **124** |
| 3 | packed-word fix; `cmake --build build --target SlicerTPlayheadSnapshotTest slicert -j4` | `build-2.log` | 0 |
| 4 | `ctest -R '^SlicerTPlayheadSnapshotTest$' --output-on-failure` from `build/tests` | `test-3-green.log` | 0 |
| 5 | literal 4b: `git diff -- plugins/SlicerT/SlicerT.cpp plugins/SlicerT/SlicerT.h > fix.patch`, `git apply -R fix.patch` (back to round-1 code), rebuild | `build-3-4b-revert.log` | 0 / 0 / 0 |
| 6 | literal 4b run without the fix: `timeout 30 ./SlicerTPlayheadSnapshotTest` - first two cases PASS, interleaved case hangs in the spin, killed | `test-4-4b-revert.log` | **124** |
| 7 | `git apply fix.patch`, rebuild, `ctest -R '^SlicerTPlayheadSnapshotTest$'` | `build-4-4b-restore.log`, `test-5-4b-restore.log` | 0 / 0 / 0 |
| 8 | torn-word mutant (publish writes current bits, hook, then start/end bits onto the then-current word): `git diff > mutant-red.patch`, rebuild, `ctest -R '^SlicerTPlayheadSnapshotTest$'` | `build-5-red.log`, `test-6-red.log` | 0 / 0 / **8** |
| 9 | restore green file, rebuild every target including the changed header (`zene slicert` + six SlicerT tests) | `build-6-final.log` | 0 |
| 10 | `ctest -R 'SlicerT' --output-on-failure` | `test-7-family.log` | 0 (7/7) |
| 11 | `python3 .../qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 |

RED outputs: row 2/6 (round-1 code): the test binary hangs inside
`interleavedSecondPublisherCannotMixTheTuple` - in `test-4-4b-revert.log` the first two cases
PASS and the third never prints, timeout EXIT=124. Row 8 (torn-word mutant, packed API kept):
all three cases fail - mid-publish polls emit 1 mixed tuple and the outer emission mixes the
two publications:

```
FAIL!  : ...::pollInTheMiddleOfAPublishEmitsNothing() Actual (emittedDuringPublish): 1 Expected (0) : 0
FAIL!  : ...::soundingSliceNotePublishesOneCoherentTuple() Actual (emittedDuringPublish): 1 Expected (0) : 0
FAIL!  : ...::interleavedSecondPublisherCannotMixTheTuple() 'matches(outer, 0.75f, 0.5f, 1.0f)' returned FALSE.
Totals: 2 passed, 3 failed, 0 skipped, 0 blacklisted
```

Gates (row 11), EXIT 0: `RESULT: PASS`, all eight rows PASS. Registration: the test file was
registered in round 1 (`fork-sources.txt`, `all-sources.txt`, `tests/CMakeLists.txt`);
`tests/upstream-modifications.txt` gained round-2 superseding reasons for
`plugins/SlicerT/SlicerT.cpp` and `plugins/SlicerT/SlicerT.h`. List files end with a newline.

## Self-check

- **The regression FAILS without the fix and PASSES with it.** Without round 2 (round-1 code):
  EXIT=124, the interleaved case hangs in the CAS spin (rows 2, 6). With the torn-word mutant
  (mixed tuples through the packed API): EXIT=8, all three cases fail (row 8). With the fix:
  EXIT=0 (rows 4, 7, 10). Literal 4b commands and both exits are rows 5-7.
- **The test is deterministic.** No wall-clock timing, sleeps or races: interleavings are
  injected by the `LMMS_TESTING` hook on the publishing stack (poll-inside-publish and
  publish-inside-publish), values are fixed fractions, the rendered case is one driven period.
  The only timeouts are the external `timeout` wrappers that *demonstrate* the round-1 hang;
  the shipped test itself completes in <1s. No skip added (0 skipped in every completed run).
- **The fix is at the cause and complete.** The cause was three separately stored values; now
  there is one stored value. Every writer (7 publish sites) and the one reader go through the
  single word. Multi-writer interleaving is covered by the new third case, not just argued.
  The sibling `AudioFileProcessor` playhead/stutter words were checked and are already
  single-word. Header and definition changed together; all including targets rebuilt (row 9).
- **No collateral damage.** Saved data, parameters, signal signature, coalescing and audio
  rendering are unchanged; old projects load as before. The only behavioural delta outside
  the bug is display-coordinate quantization under 1e-6 of the sample (sub-pixel at any
  realistic width), plus clamping of out-of-range fractions that no caller produces. No new
  limit rejects any caller: publish never waits, refuses or drops - it always stores.
- **Realtime/undo/commands.** Audio thread: one hook call (empty in shipping builds), one
  pack (clamp/round/shift arithmetic), one relaxed store. No allocation, free, lock, spin,
  wait or log. No command added (ControlCommandsSnapshot unaffected); undo untouched.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed - verdict FIXED. Round 1's design is
  explicitly superseded: its spin is demonstrated hanging by rows 2/6, and its relaxed-payload
  ordering hole is removed by construction (single atomic object, `SlicerT.cpp:540,547`).
- **Gates and completion check.** `feature_check.py` EXIT=0 all PASS (row 11);
  `submit_check.py` result is recorded in `new-p12-252.r2/logs/submit-check-*.log` and the
  proof manifest `new-p12-252.r2/logs/proof.json` names the final commit. Local TSan does not
  run on this box; threaded correctness rests on the single-object atomicity argument above
  plus the deterministic interleaving cases, as stated.

## Other findings

- The pre-existing untracked `Testing/` directory in the worktree (noted by the round-1
  reviewer) is still present and untouched; nothing in it was staged.
- `SlicerTPlayheadTest` keeps its pre-existing bounded `QTest::qWait(120)` timer wait
  (cluster 4468); unchanged, and not used by the new test.
