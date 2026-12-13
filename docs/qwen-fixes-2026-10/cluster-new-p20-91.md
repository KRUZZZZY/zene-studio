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
>2^31 exactness and the pre-period clamp preserved; past-end now `!has_value()`), plus new
`streamPointPastPeriodEndReportsNoOffset` (past-end and at-end are absent; in-period returns
the exact offset). Deterministic pure math, no sleeps/timing.

Procedure 4b proof (product files only reversed/reapplied via fix.patch):
- RED (initial, test written against old API): `cmake --build build --target MpeNoteStorageTest -j4`
  EXIT=2 (`build-red-1.log`): 12 `has_value`/`value is of non-class type` errors -- the new
  assertions cannot compile against the `f_cnt_t` return.
- GREEN: `cmake --build build --target MpeNoteStorageTest MpePlaybackTest zene -j4` EXIT=0
  (`build-green-1.log`); `ctest -R MpeNoteStorageTest` EXIT=0 and `ctest -R MpePlaybackTest`
  EXIT=0 from `build/tests` (`test-green-1.log`, `test-mpeplayback-1.log`).
- 4b reverse: `git diff -- include/NotePlayHandle.h src/core/MpeExpressionStreamPlayback.cpp > fix.patch`
  EXIT=0; `git apply -R fix.patch` EXIT=0; rebuild EXIT=2 (`build-proof-red2.log`, same 12
  errors). Note: the stale pre-fix binary left by the failed build still passes if run
  directly (`test-proof-red2.log` EXIT=0) -- a build failure, not a test pass; the RED
  evidence is the compile failure against the old API. A runtime RED via the old binary is
  not possible for an API-type change.
- 4b forward: `git apply fix.patch` EXIT=0; rebuild `MpeNoteStorageTest MpePlaybackTest zene`
  EXIT=0 (`build-final.log`); `ctest -R MpeNoteStorageTest` EXIT=0 and
  `ctest -R MpePlaybackTest` EXIT=0 from `build/tests` (`test-final.log`).

(Note: an early 4b attempt ran ctest from the worktree root; bunny-guard refused with
EXIT=97 in `test-proof-red.log`/`test-proof-green.log`. All reported results above are from
`build/tests` as required.)

Gates: `python3 feature_check.py <worktree>` EXIT=0 (`feature-check-2.log`), RESULT: PASS
(after the upstream-modifications.txt registration; earlier run in `feature-check.log` also
PASS before that edit).

## Self-check

- "Is the verdict backed by code I read this session?" Yes: `LmmsTypes.h:43`,
  `NotePlayHandle.h:424-428` (pre-fix), `MpeExpressionStreamPlayback.cpp:213-235,277-296`
  (pre-fix), `TimePos.h:135-146`, test lines 651-674 -- all read this session.
- "Does the regression test fail without the fix and pass with it?" Yes, by compile error
  against the old `f_cnt_t` API (EXIT=2, 12 errors) and pass with the fix (ctest EXIT=0);
  see 4b above and its stale-binary caveat.
- "Did I check every caller/sibling?" Yes: fff multi_grep found the single product caller;
  it now checks the optional and skips. Downstream `sendMpeExpressionAxisEvent` and
  `TimePos::fromFrames` unchanged and not relied upon for safety.
- "Any collateral damage / old projects?" No format change; in-period offsets and the
  pre-period clamp are byte-identical to before (existing >2^31 assertions preserved).
- "Realtime/undo/commands?" `std::optional` return only; no new allocation/lock/log/signal
  on the audio thread; no control command added; no undo surface touched.
- "Registration and gates?" `tests/upstream-modifications.txt:2829` updated with reason;
  `feature_check.py` EXIT=0 PASS. `submit_check.py <worktree> new-p20-91` EXIT=0 RESULT: PASS
  (`submit-check-1.log`); its five ASK items are answered by the bullets above/below:
  (1) RED/GREEN exit codes -- see "Regression test" (RED build EXIT=2, GREEN ctest EXIT=0);
  (2) deterministic pure math on injected tick/frame values, no sleeps (see test);
  (3) single caller + downstream checked (see "Verdict and evidence");
  (4) no format change, in-period/clamp behaviour unchanged (see test);
  (5) not applicable -- verdict is FIXED, evidence above.

## Other findings

None.
