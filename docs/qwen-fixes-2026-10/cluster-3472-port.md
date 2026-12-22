ALREADY-FIXED

# Cluster 3472-port: a large time signature can overflow the bar-length calculation

## Verdict: ALREADY-FIXED on this branch (by cluster 3471, commit 90a3008549); this port adds only the regression test

The finding was real in the older code. Before 90a3008549, `musicXmlOf` computed the bar length in `int`
(`git show 90a3008549^:src/core/ScoreExport.cpp:314`:
`std::max(Grid, snapped(DefaultTicksPerBar * std::max(1, numerator) / std::max(1, denominator)))`).
For a huge numerator the int product wraps negative, so the bar length became a few ticks and a nonsense
score was written instead of a refusal.

90a3008549 is an ancestor of HEAD (`git merge-base --is-ancestor 90a3008549 HEAD` -> exit 0, printed `ANCESTOR_90a3008549`).
On this branch, with no product change in this port:

- `src/core/ScoreExport.cpp:59-63` `barTicksOf` multiplies in `std::int64_t`
  (`std::int64_t{DefaultTicksPerBar} * std::max(1, numerator) / std::max(1, denominator)`, line 61) and
  returns 0 when the snapped bar is over `INT_MAX / 4` (line 62). The 64-bit product (at most 192 * INT_MAX)
  cannot overflow.
- `src/core/ScoreExport.cpp:326-328` `musicXmlOf` returns an empty string when `barTicksOf` is 0
  (`barTicks64 > 0 ? voicesOf(...) : std::nullopt`, then `if (!voices) { return {}; }`), before writing anything.
- `src/core/ControlCommandsScoreExport.cpp:64-69` is the only non-test caller: it passes the meter model's
  numerator/denominator (line 64) and turns an empty score into a `Refused` failure, writing no file.
- Bounds: a numerator or denominator below 1 is clamped to 1 (unchanged). A huge numerator over an equally
  huge denominator is a small bar and is still exported (covered by the new test).

No product file is changed by this commit (`git diff --quiet HEAD -- src/` -> clean; `src/core/ScoreExport.cpp`
sha256 `7a09e66566a45ab688e9cbfc7d890ef07bf22c3d5ee0de038e9ebeb166004d02` before and after the RED run).
Per the port checkpoint, `TimePos.h` and `TempoMapPanel.cpp` are not touched.

## Regression test (hand-ported from 726d3467e4; no cherry-pick, no product change)

`ArrangeToolsTest::aScoreRefusesATimeSignatureTooLargeForTheBarLength`, body copied verbatim from
726d3467e4, inserted by hand:

- slot declaration at `tests/src/core/ArrangeToolsTest.cpp:228`, immediately after
  `aScoreRefusesTicksTooLargeToSnap()` (line 227).
- definition at `tests/src/core/ArrangeToolsTestParts1.h:502`, immediately after the end of
  `aScoreRefusesTicksTooLargeToSnap` (line 501) and before `aNegativeNoteKeepsItsOwnGridLine`.

Deterministic, fixed values, in-memory clip, no clocks, sleeps, threads or file-system reads. It checks
that numerators `INT_MAX`, `INT_MAX/2`, `INT_MAX/192 + 1` and `12000000` (over denominators 4 and 1) give an
empty score; that `INT_MAX/INT_MAX` is still exported; and that `7/8` is still exported.

## RED proof (temporary revert of only ScoreExport.cpp:61-62, then restored byte-identical)

The int64 expression at lines 61-62 was temporarily reverted to the old int form
(`const int ticks = snapped(DefaultTicksPerBar * std::max(1, numerator) / std::max(1, denominator));`
plus `return std::max(Grid, ticks);`, i.e. the pre-3471 int product and int maximum, with no `INT_MAX/4`
guard), rebuilt, and the new slot failed as expected; the product file was then restored
(sha256 above, `git diff --quiet HEAD -- src/` clean).

Note: reverting line 61 alone while keeping line 62's int64 guard did *not* reproduce the bug on this
compiler (build-3/test-3 and build-4/test-4, EXIT=0): with debug instrumentation the wrapped ticks were
negative (`ticks=-49`) but the int64 maximum returned 4294967247 (`slot-debug.log`), because the compiler
zero-extends under its no-overflow assumption, so the refusal still happened for the wrong reason.
Reverting both lines 61-62 to the old int form reproduces the pre-3471 behaviour.

Commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/3472-port.r2/logs`):

- RED build: `cmake --build build --target ArrangeToolsTest -j4 > build-7-red.log` EXIT=0
- RED test: `ctest -R ArrangeToolsTest --output-on-failure > test-7-red.log` EXIT=8
  (29 passed, 1 failed: `aScoreRefusesATimeSignatureTooLargeForTheBarLength()`
  `'musicXmlOf(*clip, numerator, 4, ...).isEmpty()' returned FALSE. (numerator 2147483647)`,
  `ArrangeToolsTestParts1.h(512)`)
- GREEN (restored product): `cmake --build build --target zene ArrangeToolsTest -j4 > build-8-green.log` EXIT=0;
  `ctest -R ArrangeToolsTest --output-on-failure > test-8-green.log` EXIT=0
  (the same slot also passed in the pre-RED `build-2.log`/`test-2-green.log` run, EXIT=0/EXIT=0)

## Other commands

- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-3.log` EXIT=0,
  RESULT: PASS (all eight rows PASS; final run with the complete test + report diff, 3 changed files).

Realtime/undo: no product change. Score export is a control-thread file write; nothing on the audio thread,
no state change, no undo step, no new control command (the ControlCommandsSnapshot canary does not move).
Only the `ArrangeToolsTest` family was run, not the whole suite. No TSan locally (not available on this box).

## Other findings

None. The sibling sites named in the checkpoint (`TimePos.h`, `TempoMapPanel.cpp`) were not touched.

## Self-check

- Red/green: with the already-present int64 bar-length expression at `src/core/ScoreExport.cpp:61-62`
  temporarily reverted to the old int form (only those two lines; see the RED note above on why reverting
  line 61 alone is not enough on this compiler), `ctest -R ArrangeToolsTest` EXIT=8 (`test-7-red.log`,
  29 passed / 1 failed, the new slot at `ArrangeToolsTestParts1.h(512)`); with it restored, EXIT=0
  (`test-8-green.log`). The committed diff contains no product change because the verdict is ALREADY-FIXED:
  the revert was a temporary proof, and `src/` was restored byte-identical (sha256 and clean-diff checks above).
- Deterministic: fixed integer numerators (`INT_MAX`, `INT_MAX/2`, `INT_MAX/192 + 1`, `12000000`, `INT_MAX/INT_MAX`,
  `7/8`) over denominators 4, 1, `INT_MAX` and 8, on an in-memory `MidiClip` with one fixed note. No wall-clock
  timing, sleeps, threads, randomness, injected timestamps needed, or file-system reads.
- Complete / at the cause: this port changes no product code. Every caller of `musicXmlOf` was checked:
  the only non-test caller is `src/core/ControlCommandsScoreExport.cpp:64`, which handles the empty refusal
  (lines 66-69), and the declaration is `include/ScoreExport.h:49`. Numerator and denominator are the only
  inputs to the bar length; both go through `barTicksOf` (`src/core/ScoreExport.cpp:59-63`). The sibling
  sites named in the checkpoint (`TimePos.h`, `TempoMapPanel.cpp`) were not touched.
- No collateral damage: no product file changed, so saved projects/data are read and written exactly as before.
  The pre-existing refusal limit (snapped bar over `INT_MAX/4` -> empty score) does not hit legitimate callers:
  the new test asserts `INT_MAX/INT_MAX` (one beat) and `7/8` are still exported, and every ordinary signature
  produces the same score as before.
- ALREADY-FIXED evidence: `src/core/ScoreExport.cpp:59-63` (int64 product at line 61, `INT_MAX/4` guard at
  line 62) and `src/core/ScoreExport.cpp:326-328` (empty score on refusal), from commit 90a3008549, an ancestor
  of HEAD (merge-base check EXIT=0 above); the caller handling is at `src/core/ControlCommandsScoreExport.cpp:64-69`.
- Gates: `feature_check.py` EXIT=0, RESULT: PASS (all eight rows PASS).
