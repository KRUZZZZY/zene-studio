FIXED

Cluster new-p20-91: the no-offset sentinel may become a valid-looking unsigned frame count.

## Verdict and evidence

REAL, fixed. `include/LmmsTypes.h:43` is `using f_cnt_t = std::uint64_t;`, so the old
`include/NotePlayHandle.h:428` `kNoMpeStreamOffset = static_cast<f_cnt_t>(-1)` was UINT64_MAX
(18446744073709551615), not a negative value. `src/core/MpeExpressionStreamPlayback.cpp:232`
(pre-fix) returned it for a point at/past the period end, and the sole product caller at
pre-fix line 293 forwarded the result unchecked into `sendMpeExpressionAxisEvent` ->
`TimePos::fromFrames(offset, ...)` (line 180) and the raw `offset` argument of
`processOutEvent` (lines 191/196/202). It was unreachable there only because the pre-filter
at lines 280-290 re-derived the same window; any drift between the pre-filter and
`mpeStreamPointOffset()` would leak UINT64_MAX as a frame offset. `TimePos::fromFrames`
(`include/TimePos.h:135-146`) guards huge frames to `TimePos(0)` but does not guard the raw
`f_cnt_t offset` passed to `processOutEvent`, so the fix does not rely on it.

Fix (cause, not symptom): `mpeStreamPointOffset()` now returns
`std::optional<f_cnt_t>` (`include/NotePlayHandle.h:424-425`), absence is `std::nullopt`,
and `kNoMpeStreamOffset` is deleted. The sole product caller checks `has_value()` and skips
(`continue`) on absence (`src/core/MpeExpressionStreamPlayback.cpp:293-302` post-fix). The
int64/llround math, the pre-period clamp to `periodStart`, and the
`[startFrame, startFrame+framesThisPeriod)` window logic are unchanged, so points are
neither dropped nor double-sent. `std::optional` is allocation-free; no allocation, lock,
logging or Qt signal was added to the audio-thread path. No saved-data/format change: old
projects load exactly as before.

Callers checked with fff multi_grep (`mpeStreamPointOffset`, `kNoMpeStreamOffset`):
product code has exactly one caller (`scheduleMpeStreamAxis`) plus the definition; the only
other references were the test at `tests/src/core/MpeNoteStorageTest.cpp:672-673`, updated
to the new API. `include/NotePlayHandle.h` already includes `<optional>` (line 34).

Registration: `tests/upstream-modifications.txt:2829` (the inherited `include/NotePlayHandle.h`
entry) extended with the new-p20-91 reason in this commit.

## Regression test

`tests/src/core/MpeNoteStorageTest.cpp`: existing
`streamPointOffsetsStay64BitPast2ToThe31Frames` updated to the optional API (in-period and
>2^31 exactness and the pre-period clamp preserved; past-end now absent), plus new
`streamPointPastPeriodEndReportsNoOffset` (past-end and at-end are absent; in-period returns
the exact offset). Deterministic pure math, no sleeps/timing.

Round 2 (reviewer send-back: round-1 RED was a compile failure, proving nothing at
runtime): the test now compiles against BOTH return types. `AdaptedOffset` +
`adaptOffset()`/`mpeOffset()` overloads (test file lines 52-80) normalise the result:
`std::optional` -> present/value or absent; the old `f_cnt_t` sentinel -> present
`UINT64_MAX`, which the absence assertions (`!present`) reject at runtime. All round-1
assertions are preserved in adapted form, including
`QVERIFY( !mpeOffset( 10, 0, 100, 0, 24000.0 ).present )`.

Procedure 4b proof, r2 logs (product files only reversed/reapplied;
`git diff be86a89e2f HEAD -- include/NotePlayHandle.h src/core/MpeExpressionStreamPlayback.cpp`):
- GREEN (fix present): `cmake --build build --target MpeNoteStorageTest MpePlaybackTest zene -j4`
  EXIT=0 (`build-1.log`); `ctest -R MpeNoteStorageTest` EXIT=0 (`test-1.log`),
  `ctest -R MpePlaybackTest` EXIT=0 (`test-2.log`), from `build/tests`.
- RED (product change reversed): `git apply -R fix.patch` EXIT=0;
  `cmake --build build --target MpeNoteStorageTest -j4` EXIT=0 (`build-red-1.log` -- it
  compiles now); `ctest -R MpeNoteStorageTest` EXIT=8 (`test-red-1.log`):
  `FAIL! streamPointOffsetsStay64BitPast2ToThe31Frames() '!mpeOffset( 10, 0, 100, 0, ...).present' returned FALSE`
  and `FAIL! streamPointPastPeriodEndReportsNoOffset() '!pastEnd.present' returned FALSE`
  (9 passed, 2 failed). This is a runtime failure of the same test binary, not a compile
  error.
- GREEN (restored): `git apply fix.patch` EXIT=0;
  `cmake --build build --target MpeNoteStorageTest MpePlaybackTest zene -j4` EXIT=0
  (`build-green-2.log`); `ctest -R MpeNoteStorageTest` EXIT=0 (`test-green-2.log`),
  `ctest -R MpePlaybackTest` EXIT=0 (`test-green-3.log`).

Round-1 history (superseded): the original test called `.has_value()`/`.value()` directly,
so the pre-fix build failed to compile (EXIT=2) and the stale binary passed -- the reviewer
correctly sent that back as test-proves-nothing. An early r1 attempt also ran ctest from
the worktree root (bunny-guard EXIT=97); all results here are from `build/tests`.

Gates: `python3 feature_check.py <worktree>` EXIT=0 (`feature-check-1.log`), RESULT: PASS.

## Self-check

- "Is the verdict backed by code I read this session?" Yes: `LmmsTypes.h:43`,
  `NotePlayHandle.h:424-428` (pre-fix), `MpeExpressionStreamPlayback.cpp:213-235,277-296`
  (pre-fix), `TimePos.h:135-146`, test lines 651-674 -- all read this session.
- "Does the regression test fail without the fix and pass with it?" Yes, at runtime:
  with only the product change reversed (`git apply -R fix.patch` EXIT=0), the same test
  builds (EXIT=0) and fails with `ctest` EXIT=8 (`test-red-1.log`, two FAIL! lines);
  restored (`git apply fix.patch` EXIT=0) it passes with `ctest` EXIT=0. The
  `AdaptedOffset` helpers let one test source compile against both return types.
- "Did I check every caller/sibling?" Yes: fff multi_grep found the single product caller;
  it now checks the optional and skips. Downstream `sendMpeExpressionAxisEvent` and
  `TimePos::fromFrames` unchanged and not relied upon for safety.
- "Any collateral damage / old projects?" No format change; in-period offsets and the
  pre-period clamp are byte-identical to before (existing >2^31 assertions preserved).
- "Realtime/undo/commands?" `std::optional` return only; no new allocation/lock/log/signal
  on the audio thread; no control command added; no undo surface touched.
- "Is the test deterministic (no timing/sleeps/races)?" Yes: pure arithmetic on injected
  tick/frame arguments through `mpeStreamPointOffset()`; no clock, sleep, thread or audio
  device involved.
- "Registration and gates?" `tests/upstream-modifications.txt:2829` updated with reason;
  `feature_check.py` EXIT=0 PASS (`feature-check-1.log`). `submit_check.py` run after this
  commit; the tip report commit answers its ASK items here:
  (1) RED/GREEN exit codes -- runtime RED EXIT=8 / GREEN EXIT=0, see "Regression test";
  (2) deterministic -- bullet above;
  (3) single caller + downstream checked -- see "Verdict and evidence";
  (4) no format change, in-period/clamp unchanged -- bullet above;
  (5) n/a -- verdict FIXED, evidence above.

## Other findings

None.
