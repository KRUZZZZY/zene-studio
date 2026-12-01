FIXED

# Cluster new-p16-97 - an infinite level sample pins the meter forever

Worktree `kads-new-p16-97`, branch `bugs/qwen-new-p16-97`, derived from the current train head
(050/m0-train-53 `3436a808b6`; `head_before == head_after == 3436a808b6`, so no earlier commit of this cluster is
claimed). `tests/src/gui/TrackIconsLevelBarTest.cpp` exists at that head and is registered
(`tests/CMakeLists.txt:1504`), as is `src/gui/LevelBar.cpp` (`tests/fork-sources.txt:2366`).

## The finding is REAL

`src/gui/LevelBar.cpp:65` (before the fix) folded the source straight into the held peak:

```cpp
m_level = std::max(m_source(), m_level * 0.85f);
```

`m_level` is a `float` (`include/LevelBar.h:63`, default `0.f`), and `+inf * 0.85f` is still `+inf`, so **one**
non-finite sample latched it for good. Both consumers then read the latched value:

- `paintEvent` (`src/gui/LevelBar.cpp:101-105` through `levelDb`, `src/gui/LevelBar.cpp:48-51`) clamps
  `(db + 60) / 60` to 1 and paints the bar full in `meterHigh`;
- `event()` (`src/gui/LevelBar.cpp:73-79`) prints `QString::number(db, 'f', 1)`, which renders `inf`.

Nothing decays it: every later poll computes `inf * 0.85f == inf`. The bug reaches the track headers
(`trackLevelBar`, `src/gui/LevelBar.cpp:104-116`, called from `src/gui/tracks/InstrumentTrackView.cpp:160` and
`src/gui/tracks/SampleTrackView.cpp:120`) and the Inspector's send rows
(`src/gui/shell/InspectorChannelRouting.cpp:191`).

This unit is the infinite/NaN sample only. The null-mixer and empty-source variants named in the send-back are separate
units: no test seam and no engine teardown were added here.

## The fix

`src/gui/LevelBar.cpp:64-69` - the constructor's timer lambda takes the sample once and folds it only when it is
finite; a non-finite reading decays the held peak instead of pinning it:

```cpp
connect(m_timer, &QTimer::timeout, this, [this] {
	// A faulty plugin can hand us one non-finite sample; folding it in would pin the bar, since inf * 0.85f is inf.
	const float sample = m_source();
	m_level = std::isfinite(sample) ? std::max(sample, m_level * 0.85f) : m_level * 0.85f;
	update();
});
```

`.cpp` only: no header change, no new product file, no `tests/fork-sources.txt` edit (the file is already registered).
`<cmath>` was already included. `m_level` is written in exactly one place (`src/gui/LevelBar.cpp:67`) and read in two
(`:78` tooltip, `:101` paint), so both consumers are fixed at the cause.

## Regression test

`tests/src/gui/TrackIconsLevelBarTest.cpp:252-285`, slot `aNonFiniteSampleNeverLatchesTheMeter`, added next to
`theTooltipReadsTheLevelInDecibelsWhenItOpens`. It injects `+inf` for one poll, then a NaN, then `0`, and asserts the
bar's bottom pixel stays at `pal.control`, the tooltip never contains `inf` or `nan`, and the reading becomes
`Send: < -60 dB`. It uses the file's existing QTRY/QHelpEvent harness; the poll counter is the observable.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-97.r1/logs`.

| # | command | log | exit |
|---|---------|-----|------|
| 1 | `cmake --build build --target TrackIconsLevelBarTest -j4` (test written, product code unmodified) | `build-1-red.log` | 0 |
| 2 | `cd build/tests && ctest -R TrackIconsLevelBarTest --output-on-failure` | `test-1-red.log` | **8** |
| 3 | `cmake --build build --target zene TrackIconsLevelBarTest -j4` | `build-2-green.log` | 0 |
| 4 | `cd build/tests && ctest -R TrackIconsLevelBarTest --output-on-failure` | `test-2-green.log` | **0** |
| 5 | `git diff -- src/gui/LevelBar.cpp > .../logs/fix.patch` (15 lines, sha256 `c5fd758d3f681b3f2d22ae830fd007af3dcc3195feed7f66e0fb60d656a42287`) | - | 0 |
| 6 | `git apply -R .../logs/fix.patch` | `apply-1.log` (`APPLY_R_EXIT=0`) | 0 |
| 7 | `cmake --build build --target zene TrackIconsLevelBarTest -j4` | `build-3-red-patched.log` | 0 |
| 8 | `cd build/tests && ctest -R TrackIconsLevelBarTest -V` | `test-3-red-patched.log` | **8** |
| 9 | `git apply .../logs/fix.patch` | `apply-2.log` (`APPLY_EXIT=0`) | 0 |
| 10 | `cmake --build build --target zene TrackIconsLevelBarTest -j4` | `build-4-reapplied.log` | 0 |
| 11 | `cd build/tests && ctest -R TrackIconsLevelBarTest -V` | `test-4-green-reapplied.log` | **0** |
| 12 | `FEATURE_CHECK_LOG_DIR=.../logs/gates python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 |
| 13 | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene .../logs/shots` | `gui-screenshot.log` | 0 |
| 14 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-97` (after the commit) | `submit-2.log` | **0** |

The completion check (`submit-2.log`) prints `RESULT: PASS - submit` with every row `PASS`: commits on the branch,
working tree clean, report, tests added or changed, gates. An earlier run before the commit existed
(`submit-1-precheck.log`, `EXIT=1`) is what its five pre-commit FAILs refer to; all five are `PASS` in `submit-2.log`.

The failure at #2 was, verbatim from `test-1-red.log`:

```
FAIL!  : TrackIconsLevelBarTest::aNonFiniteSampleNeverLatchesTheMeter() Compared values are not the same
   Actual   (pixelOf(bar, 3, 21)): #ffff5468
   Expected (pal.control)        : #ff292d33
   Loc: [../../tests/src/gui/TrackIconsLevelBarTest.cpp(268)]
0% tests passed, 1 tests failed out of 1
```

#8 repeated it with the product hunk reverse-applied (`FAIL!` on the same slot, `EXIT=8`), and #11 shows the slot with
the fix restored:

```
548: PASS   : TrackIconsLevelBarTest::aNonFiniteSampleNeverLatchesTheMeter()
100% tests passed out of 1
```

The other eight slots in the file pass in both runs, before and after the fix.

Gates (#12), all rows `PASS`:

```
feature-check kads-new-p16-97 (base 3436a808b, 2 changed files; logs in .../logs/gates)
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

GUI harness (#13): `PASS: shell control-surface driver (every check held)`, `EXIT=0`, three PNGs rendered by the real
binary over the control socket's `window.screenshot`:
`shots/shell-arrange.png` sha256 `0f76075ee2dfe8ac8c0e0e1a7075634ea84eb778221baadf701f2d5a989bba97`,
`shots/shell-mix.png` sha256 `5b3912fe614e6696bbd98eafe5bcbf4a361ecc7c18bd4fd97cd090eeeaeaa50b`.

## Registration

Nothing new to register: `src/gui/LevelBar.cpp` is already in `tests/fork-sources.txt:2366` (fork-new file), the test in
`tests/fork-sources.txt:3272`, and `tests/CMakeLists.txt:1504`. No `tests/upstream-modifications.txt` entry is needed
because the changed product file is fork-new, not inherited.

## Self-check

1. **Red/green with the product change reverted.** `fix.patch` (product file only, 15 lines) was reverse-applied
   (`APPLY_R_EXIT=0`), rebuilt (`build-3-red-patched.log`, `EXIT=0`), and the test failed with `EXIT=8`
   (`test-3-red-patched.log`). The patch was re-applied (`APPLY_EXIT=0`), rebuilt (`build-4-reapplied.log`, `EXIT=0`),
   and the test passed with `EXIT=0` (`test-4-green-reapplied.log`). The independent first red run before the fix is
   `test-1-red.log`, also `EXIT=8`.
2. **Deterministic.** The slot injects its sample values (`+inf`, NaN, `0`) into the constructor's `std::function` and
   waits on the widget's own 50 ms `QTimer` through the poll counter (`QTRY_VERIFY(polls > before)`); it never sleeps
   and asserts nothing about elapsed time. The `QTRY_*_WITH_TIMEOUT(..., 6000)` bounds are an upper limit on an event
   that the fix satisfies at the first observed poll; with the bug the state never changes at all, so it is a real
   failure, not a slower pass. Everything runs on the GUI thread (`QTimer` callback, `grab()`,
   `QApplication::sendEvent`), so there is no cross-thread race to lose.
3. **Cause and complete.** `m_level` is written only at `src/gui/LevelBar.cpp:67` and read only at `:78` (tooltip) and
   `:101` (paint); the member is declared once (`include/LevelBar.h:63`). Every meter is built by the same constructor -
   `trackLevelBar` (`src/gui/LevelBar.cpp:104`), the Inspector send rows
   (`src/gui/shell/InspectorChannelRouting.cpp:191`), the two track views
   (`src/gui/tracks/InstrumentTrackView.cpp:160`, `src/gui/tracks/SampleTrackView.cpp:120`) - and no other path folds a
   sample anywhere. `levelDb` (`src/gui/LevelBar.cpp:48-51`) therefore only ever receives a finite level.
4. **No collateral damage.** For a finite sample the expression is identical (`std::max(sample, m_level * 0.85f)`), so
   silent/normal/clipping readings, the colours and the dB tooltip are unchanged; only a non-finite reading behaves
   differently, and it now decays like silence. No limit or validation was added, no saved data or project format is
   touched, and the widget writes no project state.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. The pre-fix code is quoted above
   at `src/gui/LevelBar.cpp:65` (pre-fix numbering) and the failing run is `test-1-red.log`.

Realtime: the fold runs in the GUI thread's `QTimer` callback on a `QWidget`. It allocates nothing, frees nothing, takes
no lock, waits on nothing and logs nothing (`std::isfinite`/`std::max` are pure), and it is unchanged on that point
apart from taking the sample into a local. No undo or command change: no `ControlCommands*` file is touched and
`tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched.

Round-0 send-back, answered: the worktree is re-derived from the current train head rather than `2a7fd9f9`;
`head_before == head_after == 3436a808b6`, so this report claims no earlier commit; the snippet reference points at
`include/LevelBar.h`; the previous turn was read-only and this one edited; the null-mixer/empty-source findings are
unbundled into their own units; the fix is `.cpp`-only, with no seam and no engine teardown. The preferred model
routing (`opencode-go/deepseek-v4.1-flash`) is a queue setting outside this worktree and cannot be set from here.

## Other findings

- `levelDb` would print `inf`/`nan` if a non-finite level ever reached it; after this fix it cannot, and hardening it
  would be a second change. Left alone on purpose.
- The round-0 pipeline issues (treating `commits == []` at exit as finished) live in the queue's code, not in this
  repository; nothing to fix here.
