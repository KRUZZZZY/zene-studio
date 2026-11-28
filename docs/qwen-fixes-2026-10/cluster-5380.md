ALREADY-FIXED

# Cluster 5380 - Long track times wrap in the absolute-tick accumulator

## Verdict and evidence

The finding was real when reported and is already fixed on this branch by `d6d948ab16`
("a track time past the reader's range is refused, not wrapped"), which is an ancestor of
HEAD (`git merge-base --is-ancestor d6d948ab16 HEAD` -> exit 0). No product change is needed.

- `src/core/SmfInterchangeReader.cpp:324` - `quint64 absolute = 0;` (was `quint32`).
- `src/core/SmfInterchangeReader.cpp:333-340` - `absolute += delta;` then, past `SmfMaxFileTicks`,
  the track is refused with an error; the narrowing to the event's `quint32` happens only at
  `:342`, after that check.
- `include/SmfInterchange.h:133` - `constexpr quint64 SmfMaxFileTicks = 0xFFFFFFFFull;`.
- Sibling: the writer refuses ticks past the same limit (`src/core/SmfInterchange.cpp:218`), so
  writer and reader agree. No other `quint32 absolute` accumulator exists under `src/` or `include/`.
- Regression test: `SmfInterchangeRoundTripTest::aTrackTimeBeyondTheReadersRangeIsRefused`
  (`tests/src/core/SmfInterchangeRoundTripTest.cpp:680`), file built by `longTrackFile()` (:115):
  seventeen 0x0FFFFFFF deltas (4,563,402,735 file ticks) then a tempo event.

## Commands run (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5380.r1/logs)

The existing fix cannot be reversed with `git apply -R` of its own commit (the code moved since),
so I reproduced the pre-fix reader by hand: `quint64 absolute` -> `quint32 absolute` and the check
`if (absolute > SmfMaxFileTicks)` -> `if (absolute > SmfMaxFileTicks && false)` (saved as
`revert-fix.patch` in the log folder; applied and then reversed with `git apply -R`, tree clean after).

| Step | Command | EXIT |
| --- | --- | --- |
| GREEN build | `cmake --build build --target zene SmfInterchangeRoundTripTest SmfInterchangeTest -j4 > logs/build-1.log 2>&1` | 0 |
| GREEN test | `cd build/tests && ctest -R 'SmfInterchange' --output-on-failure > logs/test-1.log 2>&1` | 0 (2/2 passed) |
| Reverse the fix | `git apply logs/revert-fix.patch` | 0 |
| RED build | same build command > logs/build-2.log | 0 |
| RED test | same ctest command > logs/test-2.log | 8 - `aTrackTimeBeyondTheReadersRangeIsRefused() '!read.ok' returned FALSE. (a time past the reader's range was accepted)` at SmfInterchangeRoundTripTest.cpp:686; 17 passed, 1 failed |
| Restore the fix | `git apply -R logs/revert-fix.patch` | 0 (`git status` clean) |
| GREEN build again | same build command > logs/build-3.log | 0 |
| GREEN test again | same ctest command > logs/test-3.log | 0 (2/2 passed) |
| Gates | `python3 .../feature_check.py <worktree> > logs/gates.log 2>&1` | 0 - RESULT: PASS (0 changed files) |

## Self-check

- Regression test fails without the fix, passes with it: yes (RED exit 8, GREEN exit 0, above).
- Audio thread / realtime: not touched (SMF import reader only, no src/gui, no Song*/Record*/Undo* files).
- Undo / commands: no command added; no behavior change.
- Collateral: no product code changed in this job; the 4.29-billion-tick control in
  `SmfInterchangeTest::anAbsoluteFileTickBeyondTheReaderRangeIsRefused` still reads back (passed in test-3.log).
- Registration: nothing new added; no registration change needed.
- Determinism: the test writes a fixed byte sequence (`longTrackFile()`, 17 x 0x0FFFFFFF deltas) to a temp file and reads it; no clocks, sleeps, threads or randomness.
- Fix at the cause and complete: the accumulator type and its bound are the cause (`SmfInterchangeReader.cpp:324,334`); the writer-side sibling guard is `SmfInterchange.cpp:218`.
- ALREADY-FIXED evidence: `SmfInterchangeReader.cpp:324` (quint64) and `:334-340` (refusal), `include/SmfInterchange.h:133`.
- Tests gained no skips; no new function added.

Delegation: Haiku ran the green build+ctest, the red build+ctest and the final green build+ctest
(three starts); I wrote the reversal, read the logs, and wrote this report. DeepSeek was not used.

## Other findings

None.
