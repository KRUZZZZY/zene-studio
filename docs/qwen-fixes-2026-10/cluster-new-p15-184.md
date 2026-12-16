FIXED

Cluster `new-p15-184`, "Negative positions skip the next grid boundary" (reported against
`src/core/ScriptClock.cpp:96`). Verdict: REAL. The interval index in `nextBoundaryAfter` used C++'s
truncating `/`, so a boundary just above a negative position was skipped; the function now uses floor
division. Three new regression tests in `tests/src/core/ScriptClockTest.cpp` fail on the old code
(EXIT=8) and pass on the fixed code (EXIT=0).

## Evidence (file:line, read this session)

- `src/core/ScriptClock.cpp:99-110` — `nextBoundaryAfter(qint64 pos, qint64 stride, qint64* next)`: the
  helper that stores the first grid boundary strictly after `pos` (before the fix it was lines 94-105
  with the same body). Before the fix, line 96 was
  `const qint64 quotient = pos / stride;`. With `pos = -1`, `stride = 192` that quotient is `0`
  (truncation toward zero), so `next = (0 + 1) * 192 = 192` — the bar line at tick 0 is skipped.
- `include/ScriptClock.h:74-77` — the stated contract of the class the helper serves:
  "A bar (or beat) \"fires\" when the closed interval (previous, current] contains a grid boundary."
  For `previous = -1`, `current = 0` the boundary 0 IS in that interval, so the old result violated the
  documented rule. The header puts no non-negative precondition on the positions it takes.
- Callers, both fixed by the same helper: `src/core/ScriptClock.cpp:130` (`consume`'s coalesced
  re-anchor) and `src/core/ScriptClock.cpp:152-153` (`regrid`, used by `prime` and by `advance` on
  first observation / backward seek / meter change). No third caller exists (grep for
  `nextBoundaryAfter`: lines 99, 130, 152, 153).
- Negative positions are in the design space of the surrounding code: `consume` measures its distance
  as `static_cast<quint64>(pos) - static_cast<quint64>(*next)` (`src/core/ScriptClock.cpp:123-124`),
  which is the signed-safe idiom, i.e. the file already assumes positions across all of `qint64`.
- The type admits negatives: `include/LmmsTypes.h:35` (`using tick_t = std::int32_t;`),
  `include/Song.h:363-379` (`getPlayPos`/`setPlayPos`, no clamp) and `include/Timeline.h:54-61`
  (`setTicks` stores the tick as given). Reach through the agent surface is narrow: `transport.seek`'s
  argument schema is `integerProperty(0, 0x7fffffff)`
  (`src/core/ControlCommandsTransport.cpp:217`), so the command refuses a negative seek; the negative
  state is produced by `Song::setPlayPos` callers (engine, GUI and tests all call it directly).
- Sibling precedent for the exact idiom, with the same reasoning, in this tree:
  `src/core/GrooveTemplate.cpp:44-53` (`floorDiv`: "the slot of a tick must be the same for a positive
  and a negative position, and C++'s `/` truncates toward zero").

## The fix

`src/core/ScriptClock.cpp:101-102`:

```cpp
	const qint64 truncated = pos / stride;
	const qint64 quotient = (pos % stride != 0 && pos < 0) ? truncated - 1 : truncated;
```

Floor division, and nothing else: for every `pos >= 0` the value is bit-identical to the old
expression (`pos % stride != 0 && pos < 0` is false there), so no existing navigation, seek, cap,
saturation or meter-change behaviour moves. The saturation check and `(quotient + 1) * stride` are
untouched, and the negative quotient is further from the overflow guard, never nearer.

## Regression test (deterministic, no timing)

`tests/src/core/ScriptClockTest.cpp` — three cases on the pure `ScriptClockGrid`, fed synthetic
positions; no audio device, no timer, no sleep:

- `negativePositionsKeepTheZeroBoundary` — playing, seek back to -1: `nextBar()/nextBeat()` must be
  0/0 and the next observation at 0 must report one bar and one beat.
- `negativePositionsAnchorMoreThanOneStrideBack` — first observation at -193: `nextBar()` must be
  -192, and -192 must fire one bar.
- `negativePositionsCoalesceToTheNextBoundary` — anchored at -2000, one jump to -100 burns the cap
  (`bars == CrossCap`) and must re-anchor at 0, then 0 fires.

Test matrix:

| Path | Case | Result |
| --- | --- | --- |
| normal (positive positions) | `barAndBeatCrossings`, existing | PASS (test-5-final.log) |
| failure (negative position) | 3 new cases above | FAIL before, PASS after |
| exhaustion/saturation | `maximumPositionSaturatesGrid`, `coalescedCountSaturates`, existing; plus the new coalesce case | PASS |
| reconfiguration | backward seek (`negativePositionsKeepTheZeroBoundary`), meter change (`meterChangeRegridsWithoutFiring`) | PASS |
| audio thread | the grid is pure integer arithmetic on the control thread (poll is a QTimer; `include/ScriptClock.h:24-28`); the changed lines allocate, lock, wait, log and signal nothing | by inspection |
| platform | `qint64` `/` and `%`; C++11 and later define truncation toward zero, so the correction is portable (GCC/Clang/MSVC, Qt 5/Qt 6). No Qt API added; `ScriptClockQt5JsonIntegerPortCheck` PASS | PASS |

## Commands and exit codes (from the logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-184.r1/logs`)

| Step | Command | Exit |
| --- | --- | --- |
| RED build | `cmake --build build --target ScriptClockTest -j4` (build-1-red.log) | 0 |
| RED test | `cd build/tests && ctest -R ScriptClock --output-on-failure` (test-1-red.log) | **8** — 3 failures: `nextBar()` 192 vs 0, 0 vs -192, 192 vs 0 |
| GREEN build | same, fixed tree (build-2-green.log) | 0 |
| GREEN test | same ctest (test-2-green.log) | **0** — 2/2 |
| 4b revert | `git diff -- src/core/ScriptClock.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 |
| 4b build | `cmake --build build --target ScriptClockTest -j4` (build-3-reverted.log) | 0 |
| 4b test | same ctest (test-3-reverted.log) | **8** — ScriptClockTest failed |
| 4b restore | `git apply .../logs/fix.patch` | 0 |
| 4b build | `cmake --build build --target ScriptClockTest -j4` (build-4-restored.log) | 0 |
| 4b test | same ctest (test-4-restored.log) | **0** |
| final build | `cmake --build build --target ScriptClockTest -j4` (build-5-final.log) | 0 |
| final test | `cd build/tests && ctest -R ScriptClock --output-on-failure` (test-5-final.log) | **0** — 2/2 |
| product link | `cmake --build build --target zene -j4` (build-6-zene.log) | 0 |
| livecode transcript | `ctest -R Livecode --output-on-failure` (test-6-livecode-family.log) | 8 — `ControlLivecodeCommands` Passed; `LivecodePanelTest` reported *Not Run*: its binary was not built in this tree |
| livecode panel build | `cmake --build build --target LivecodePanelTest -j4` (build-7-livecode-panel.log) | 0 |
| livecode family | `ctest -R Livecode --output-on-failure` (test-7-livecode-family.log) | **0** — 2/2 |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (gate-1-feature-check.log) | **0** — 8 rows PASS |

Gate table (`gate-1-feature-check.log`):

```
feature-check kads-new-p15-184 (base 34b5e30a2, 2 changed files; logs in .../logs/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

Registration: the touched files are already registered product/fork files —
`tests/fork-sources.txt:1419` (`include/ScriptClock.h`), `:2271` (`src/core/ScriptClock.cpp`), `:3055`
(`tests/src/core/ScriptClockTest.cpp`) — so no list change was needed and the fork-sources gate passed.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `git apply -R logs/fix.patch` (EXIT=0), rebuild `build-3-reverted.log` (EXIT=0), `ctest -R
   ScriptClock` `test-3-reverted.log` **EXIT=8**, three failures. Restored: `git apply logs/fix.patch`
   (EXIT=0), rebuild (EXIT=0), same ctest `test-4-restored.log` **EXIT=0**. The RED run is also
   recorded before any fix existed: `test-1-red.log` **EXIT=8**.
2. **The test is deterministic.** It injects positions into the pure `ScriptClockGrid` (`advance`/
   `nextBar`) — no wall clock, no sleep, no timer, no audio device, no thread. The values it drives
   (-1, -193, -2000, -100, 0) are the seam.
3. **The fix is at the cause and complete.** `nextBoundaryAfter` is the single place the interval
   index is computed; both callers — `consume`'s coalesced re-anchor (`ScriptClock.cpp:130`) and
   `regrid` (`:152-153`, used by `prime` and `advance`) — reach it, and both are covered by the new
   cases (the coalesce one hits the cap branch from a negative anchor). The sibling idiom in
   `src/core/GrooveTemplate.cpp:44-53` uses the same rule; that file needs no change. The header was
   not modified, so no include-wide rebuild was required (the `zene` target was relinked anyway,
   build-6-zene.log EXIT=0).
4. **No collateral damage.** `pos >= 0` gives the identical quotient, so the positive grid, the
   CrossCap coalescing, the `qint64` saturation, the meter-change re-anchor and the stopped/edge
   paths are unchanged — the whole pre-existing `ScriptClockTest` suite still passes (test-5-final.log
   EXIT=0), as do `ScriptClockQt5JsonIntegerPortCheck` and the `livecode.*` transcript
   `ControlLivecodeCommands` and `LivecodePanelTest` (test-7-livecode-family.log EXIT=0). No save/load
   path, project format, limit or check was touched: nothing reads or writes `.mmp`/`.mmpz` here.
5. **ALREADY-FIXED / FALSE-POSITIVE** — not the verdict; the code at `src/core/ScriptClock.cpp:96`
   before this commit truncated, and the RED run proves it (`nextBar()` 192 where the contract at
   `include/ScriptClock.h:76-77` requires 0).

Undo/commands: no control command, registry row, reversibility entry or undo step was added or
changed; the snapshot canary is untouched. Realtime: the changed function runs only from the control
thread (QTimer poll and tests), performs no allocation, lock, wait, I/O or logging.

## Other findings

- `transport.seek` refuses negative ticks by schema (`src/core/ControlCommandsTransport.cpp:217`),
  and the song editor's Left-arrow clamps at 0 (`src/gui/editors/SongEditor.cpp:438-443`). So the
  negative grid state is reachable through `Song::setPlayPos` (unclamped, public, used directly by the
  engine, GUI and tests), not through that command. Left as is — the helper's contract is the defect.
- Unrelated, not touched: `Timeline::setTicks` computes `m_elapsedSeconds` with `ticks *
  Engine::framesPerTick()` in `tick_t` (int32) arithmetic (`include/Timeline.h:58`), which can overflow
  for very long songs. Out of this cluster's scope.
