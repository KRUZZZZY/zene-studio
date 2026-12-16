FIXED

# Cluster new-p15-223: Tap Tempo applies the reset after choosing the metronome accent

## Verdict

FIXED — the bug is REAL and is fixed at the cause.

## Evidence

Before the fix, `TapTempo::tap(bool)` (plugins/TapTempo/TapTempo.cpp:54) chose
the metronome accent from the stale beat first and advanced the beat before
`updateTempo()` checked the inter-tap gap:

- `plugins/TapTempo/TapTempo.cpp:58` (pre-fix) — click chosen from the old
  beat: `const auto metronomeFile = m_beat == 0 ? "misc/metronome02.ogg" : "misc/metronome01.ogg";`
- `plugins/TapTempo/TapTempo.cpp:62-63` (pre-fix) — beat advanced, then
  `updateTempo(clock::now())` evaluated the gap.
- `plugins/TapTempo/TapTempo.cpp:84-91` (pre-fix numbering) — the only
  long-gap reset (`delta >= 2000ms` -> `m_bpm = 0; m_taps = 0; m_beat = 0;`
  inside `updateTempo`) runs after the click choice, so a tap after a long
  pause clicks from the old beat, then the reset zeroes `m_beat`, pushing
  the accent to the following tap.

Fix (plugins/TapTempo/TapTempo.cpp:54-69): capture `clock::now()` once,
call `updateTempo(now)` first — applying the first-tap, zero-delta and
long-gap reset branches before the accent is chosen — then pick the click
from the (possibly reset) `m_beat`, then advance the beat. All `updateTempo`
branch semantics are unchanged (first-tap epoch at line 75-79, zero-delta
early return at line 84-87, reset at line 89-96), the public `tap(bool)`
signature is untouched (GUI callers at
plugins/TapTempo/TapTempoView.cpp:103-105 and 153-156 unaffected), and the
manual `reset()` (plugins/TapTempo/TapTempo.cpp:129-135) stays consistent
with the auto-reset. No realtime-thread code is touched (GUI-thread tap
path only), no values are serialized (`saveSettings`/`loadSettings` in
plugins/TapTempo/TapTempo.h:47-48 are empty no-ops), and no control
commands were added.

## Regression test

`aTapAfterALongPauseResetsBeforeTheAccentAndAdvancesFromIt` in
tests/src/core/TapTempoTest.cpp:92-129 (ctest target `TapTempoTest`).
Deterministic, no sleeps: with the existing `#define private public` seam
(tests/src/core/TapTempoTest.cpp:32-34) it sets numerator 4, `m_beat = 1`,
`m_taps = 3`, `m_bpm = 120`, `m_lastTap = now - 3000ms`, then calls
`tap(false)`. Pre-fix the reset overwrites the line-62 increment so
`m_beat` ends at 0; post-fix the reset tap is beat 0 (the accent) and the
counter ends at 1. A second phase covers numerator 1, where the reset tap
must still end at beat 0.

## Commands and results (logs under new-p15-223.r1/logs)

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED build | `cmake --build build --target TapTempoTest -j4` | build-red-1.log | 0 |
| RED test | `ctest -R '^TapTempoTest$' --output-on-failure` (from build/tests) | test-red-1.log | 8 — `FAIL! ... Actual (tapTempo.m_beat): 0 Expected (1) - Loc: TapTempoTest.cpp(113)` |
| GREEN build | `cmake --build build --target TapTempoTest -j4` | build-green-1.log | 0 |
| GREEN test | `ctest -R '^TapTempoTest$' --output-on-failure` | test-green-1.log | 0 |
| 4b reverse patch | `git diff -- plugins/TapTempo/TapTempo.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | — | 0 |
| 4b rebuild | `cmake --build build --target TapTempoTest -j4` | build-revert-1.log | 0 |
| 4b reverse test | `ctest -R '^TapTempoTest$' --output-on-failure` | test-revert-red-1.log | 8 — same assertion at TapTempoTest.cpp:113 |
| 4b re-apply | `git apply .../logs/fix.patch` | — | 0 |
| 4b rebuild | `cmake --build build --target TapTempoTest -j4` | build-reapply-1.log | 0 |
| 4b GREEN test | `ctest -R '^TapTempoTest$' --output-on-failure` | test-reapply-green-1.log | 0 |
| Guard build | `cmake --build build --target AudioPluginTest -j4` | build-audioplug-1.log | 0 |
| Guard test | `ctest -R '^AudioPluginTest$' --output-on-failure` | test-audioplug-1.log | 0 (covers `subMillisecondTapIntervalDoesNotProduceInfiniteTempo`, tests/src/plugins/AudioPluginTest.cpp:988, the zero-delta path) |
| Product build | `cmake --build build --target zene -j4` | build-zene-1.log | 0 |
| Gates | `python3 .../qwen/feature_check.py <worktree>` | gates-1.log | 0 — PASS on all eight gates |

## Changed files

- `plugins/TapTempo/TapTempo.cpp` — reorder `updateTempo` before the accent
  choice in `tap(bool)`; one captured timestamp.
- `tests/src/core/TapTempoTest.cpp` — regression test
  `aTapAfterALongPauseResetsBeforeTheAccentAndAdvancesFromIt`.

Both files were already registered (`plugins/TapTempo/TapTempo.cpp` and
`plugins/TapTempo/TapTempo.h` in tests/upstream-modifications.txt:2361-2363;
`tests/src/core/TapTempoTest.cpp` in tests/fork-sources.txt), so no
registration change was needed; the gates confirm this.

## Self-check

### Verdict evidence

- **Decision:** FIXED. The pre-fix code at plugins/TapTempo/TapTempo.cpp:58
  chose the accent from the stale `m_beat` before `updateTempo` (called at
  line 63 pre-fix) could reset it (reset branch at lines 84-91 pre-fix).
  The RED run proves the defect end-to-end (test-red-1.log, exit 8).

### Regression test

- **Deterministic, no wall-clock:** the test backdates `m_lastTap` via the
  existing `#define private public` seam and calls the real `tap(false)` —
  no sleeps. It fails pre-fix (exit 8, `m_beat` Actual 0 vs Expected 1 at
  TapTempoTest.cpp:113) and passes post-fix (exit 0).
- **4b proof:** `git diff -- plugins/TapTempo/TapTempo.cpp > logs/fix.patch`
  + `git apply -R` (exit 0) -> rebuild (exit 0) -> test exit 8
  (test-revert-red-1.log); `git apply` (exit 0) -> rebuild (exit 0) -> test
  exit 0 (test-reapply-green-1.log).

### Fix at the cause / siblings

- Only production caller is the GUI tap path
  (plugins/TapTempo/TapTempoView.cpp:103-105, spacebar via
  `animateClick` at 153-156); the public `tap(bool)` signature is unchanged.
- `updateTempo` keeps its synthetic-time contract (first-tap epoch,
  zero-delta early return, reset) — covered by
  `rollingIntervalWindowIsPreservedAcrossMedian` (TapTempoTest) and
  `subMillisecondTapIntervalDoesNotProduceInfiniteTempo`
  (tests/src/plugins/AudioPluginTest.cpp:988; AudioPluginTest exit 0).
- `reset()` (plugins/TapTempo/TapTempo.cpp:129-135) zeroes the same fields
  the auto-reset zeroes; `sync()` (lines 122-127) is unaffected. No header
  change, so no ABI rebuild was needed; both test targets and `zene` were
  rebuilt.

### Collateral damage

- `saveSettings`/`loadSettings` are empty no-ops
  (plugins/TapTempo/TapTempo.h:47-48) and `m_beat` is never serialized, so
  old projects load exactly as before. Normal-path tapping is unchanged:
  with no long gap, `updateTempo` touches only intervals/BPM, so the click
  choice and beat advance behave identically.

### Realtime / undo / commands

- `tap()` runs on the GUI thread (button/spacebar); the reorder adds no
  allocation, lock, wait or log anywhere, and nothing on the audio thread
  changed. No control commands were added; no undo surface exists in this
  plugin. No race is introduced: `now` is captured once and passed through.

### Registration and gates

- `feature_check.py` exit 0 — all eight gates PASS (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length; logs/gates-1.log).
  The two changed files were already registered, so no list-file edit was
  required and none was made.

## Other findings

None observed in this change's scope.
