FIXED

# Cluster new-p16-147 — Humanise jitter can overflow the note tick

Finding: `src/core/NoteTransform.cpp` (Luna patrol, "BUG 4", historical lines 296-300 — they had moved).
Worktree `kads-new-p16-147`, branch `bugs/qwen-new-p16-147`, base `3f0657056d`.

## Verdict and evidence

**REAL** — the humanise jitter was added to the quantised position in a signed 32-bit `int`, so a note near
`tick_t`'s ceiling plus a positive draw overflowed the addition (undefined behaviour; on this build it wrapped to a
large negative that the floor at 0 turned into tick 0, i.e. the note jumped to the start of the song).

Code before the fix (`src/core/NoteTransform.cpp:339-341`, `quantizeNotes()`):

```cpp
int moved = pos + static_cast<int>( std::lround( strength * ( target - pos ) ) );
moved = std::max( 0, moved + jitterFor( static_cast<int>( options.humaniseTicks ),
    options.seed, *note, target, HumaniseTimingSalt ) );
```

- `tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`), and `TimePos` stores exactly a `tick_t`
  (`include/TimePos.h:95-96`), so `moved + jitter` is a signed-`int` addition over the whole tick range.
- `jitterFor()` (`src/core/NoteTransform.cpp:305-320`) returns a value in `[-span, span]`, so a positive draw of
  even one tick crosses `tick_t`'s maximum from a note sitting on it.
- The intended contract is stated by the product, not invented here: `include/NoteTransform.h:202-210`
  ("never moves a note before tick 0: a jitter that would take it negative is clamped there", "A note is never
  moved more than this from where the grid put it"), and `include/NoteTransform.h:166-171`
  (`QuantizeOptions::humaniseTicks`, "never before tick 0"). The buggy code breaks the bound at the other rail.

Reachability, stated honestly:

- Saved projects **cannot** carry it: `Note::loadSettings` clamps a note's position to
  `[0, MaxSongLength-1]` (`src/core/Note.cpp:677-681`), `MaxSongLength = 9999 * DefaultTicksPerBar` =
  1,919,808 (`include/Song.h:81`).
- The note-edit and groove command surfaces clamp too: `ControlCommandsNoteEdit.cpp:73-74` (`"position"` in
  `[0, MaxSongLength]`) and `ControlCommandsGrooveEdit.cpp:129-137` (`humanise_ticks` in `[0, (grid-1)/2]`).
- Outside those, nothing bounds a note's tick: `MidiClip::addNote` clones and inserts with no check
  (`src/tracks/MidiClip.cpp:190-202`), the MIDI import filter feeds it notes built from file delta times
  (`plugins/MidiImport/MidiImport.cpp:233-238`), and `Note::setPos` is a plain setter (`src/core/Note.cpp:370-373`).
  So the engine can be handed a note above the song-length clamp, and `quantizeNotes()` then violates its own
  documented bound with UB. The regression test drives that input deterministically at the engine seam.

## Fix (product code)

`src/core/NoteTransform.cpp:339-352` — the sum is computed in 64 bits and saturated to the range a tick can hold,
which is the rule the sibling `Note::quantized()` already applies (`src/core/Note.cpp:510-536`, "saturate instead of
converting an out-of-range value back to tick_t", also the new-p16-141 fix in this same area):

```cpp
const std::int64_t quantized = static_cast<std::int64_t>( pos )
    + std::lround( strength * ( target - pos ) );
const std::int64_t jittered = quantized
    + jitterFor( static_cast<int>( options.humaniseTicks ), options.seed, *note, target,
        HumaniseTimingSalt );
const int moved = static_cast<int>( std::clamp( jittered, std::int64_t{ 0 },
    static_cast<std::int64_t>( std::numeric_limits<tick_t>::max() ) ) );
```

For every input that did not overflow, the result is bit-for-bit what it was: the 64-bit sum of two values that fit
in `int` equals the old `int` sum, and `std::clamp(x, 0, INT_MAX)` equals the old `std::max(0, x)` whenever `x`
fits — so the floor at tick 0, the strength interpolation, the velocity draw, the `changed` count and
`rememberTiming()`/`setPos()` are untouched. The only behaviour that changes is the one the finding names: the
addition no longer overflows, it saturates at the last representable tick.

Callers and siblings checked:

- `quantizeNotes()`'s only product caller is `groove::quantize` (`src/core/ControlCommandsGrooveEdit.cpp:358`), which
  passes the note list through unchanged and applies swing after it; it does not re-validate the position, so the
  bound has to live here (it does now).
- `Note::quantized()` (`src/core/Note.cpp:510-536`) — the same "quantise a tick" family: already 64-bit and
  saturating; this fix makes `quantizeNotes()` consistent with it rather than introducing a new rule.
- The velocity humanise in the same loop (line 353) is already `std::clamp`ed to `[MinVolume, MaxVolume]`; the
  `int` arithmetic there cannot overflow (`|velocity| <= 200`, `|jitter| <= 200`).
- `quantizePositions()` (lines 258-287) and `gridTarget()` (lines 293-302) have no jitter at all, so this finding does
  not reach them; their own `(pos + grid/2)` rounding is a separate latent overflow, listed under Other findings.
- No header changed, so no other target had to be rebuilt beyond `zene` and the test (both were).

## Regression test

`tests/src/core/NoteTransformTest.cpp` (the existing file for this area), two slots plus two helpers
(`humanisedPosition`, `insideHumaniseBound`, lines 97-125):

- `humaniseOnACeilingNoteStaysWithinItsBound` (lines 503-534): a note at `tick_t`'s maximum, grid 7, Floor,
  `humanise_ticks = 3` — the widest jitter the control surface allows on that grid (`(grid-1)/2`) and the smallest
  surface-reachable configuration whose Floor target is fewer than `span` ticks below the ceiling, so a +2 or +3 draw
  crosses it. Seeds 0..63; every result must lie in `[target - span, tick_t max]`, and at least one draw must land on
  the ceiling (so the bound cannot pass vacuously).
- `humaniseSaturatesAtTheCeilingInEveryMode` (lines 536-558): grid 1, span 8, Nearest/Floor/Ceil, seeds 0..63 — the
  engine takes the span as given, and every mode must saturate at the last tick instead of wrapping.

Determinism: no wall clock, no sleeps, no threads, no Engine. The only inputs are the note's fixed identity
(key 60, length 24, position `tick_t` max), the grid, the mode, the span and the seed; `quantizeNotes()` draws from
`NoteRandom::rollUnit()`, a pure function of those (`include/NoteRandom.h:67`). The same 64 seeds are replayed on
every run.

Under the reverted product change the first slot fails with the defect's own fingerprint:

```
FAIL!  : NoteTransformTest::humaniseOnACeilingNoteStaysWithinItsBound() 'insideHumaniseBound( moved, target, span )'
         returned FALSE. (seed 10 left the note at 0, outside [2147483643, 2147483647])
```

Red/green history, stated plainly: an earlier draft of slot 1 used grid 3 / span 1, whose Floor target is exactly one
tick below the ceiling, so it could never overflow and it passed on the unfixed build (`build-red-1.log`,
`test-red-1.log`). It was replaced by the grid 7 / span 3 case above and the RED run was repeated
(`build-red-2.log`, `test-red-2.log`), where both slots fail.

## Commands and exit codes

`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-147`,
`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-147.r1/logs`. Builds use `CCACHE_DISABLE=1`
(ccache's temp directory is not writable from this lane). Nothing was piped where an exit code is reported; every
build's exit code is appended to its own log as `BUILD_EXIT=n`.

| Step | Command | EXIT |
| --- | --- | --- |
| RED build | `CCACHE_DISABLE=1 cmake --build WT/build --target NoteTransformTest -j4 > LOGS/build-red-2.log 2>&1` | 0 |
| RED run | `cd WT/build/tests && ctest -R '^NoteTransformTest$' --output-on-failure > LOGS/test-red-2.log 2>&1` | 8 |
| GREEN build | `CCACHE_DISABLE=1 cmake --build WT/build --target zene NoteTransformTest -j4 > LOGS/build-green-1.log 2>&1` | 0 |
| GREEN run | `cd WT/build/tests && ctest -R '^NoteTransformTest$' --output-on-failure > LOGS/test-green-1.log 2>&1` | 0 |
| family build | `CCACHE_DISABLE=1 cmake --build WT/build --target NoteRandomTest -j4 > LOGS/build-green-family-1.log 2>&1` | 0 |
| family run | `cd WT/build/tests && ctest -R '^(NoteTransformTest\|NoteRandomTest\|ControlGrooveCommands)$' --output-on-failure > LOGS/test-green-family-1.log 2>&1` | 0 |
| 4b: save fix | `git diff -- src/core/NoteTransform.cpp > LOGS/fix.patch` | 0 |
| 4b: revert fix | `git apply -R LOGS/fix.patch` | 0 |
| 4b: unfixed build | `CCACHE_DISABLE=1 cmake --build WT/build --target zene NoteTransformTest -j4 > LOGS/build-4b-unfixed-1.log 2>&1` | 0 |
| 4b: unfixed run | `cd WT/build/tests && ctest -R '^NoteTransformTest$' --output-on-failure > LOGS/test-4b-unfixed-1.log 2>&1` | 8 |
| 4b: re-apply fix | `git apply LOGS/fix.patch` | 0 |
| 4b: fixed build | `CCACHE_DISABLE=1 cmake --build WT/build --target zene NoteTransformTest -j4 > LOGS/build-4b-fixed-1.log 2>&1` | 0 |
| 4b: fixed run | `cd WT/build/tests && ctest -R '^NoteTransformTest$' --output-on-failure > LOGS/test-4b-fixed-1.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gate-1.log 2>&1` | 0 |

Gate table (`LOGS/gate-1.log`):

```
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

(The complexity row is the gate's own verdict: it printed `complexity-gate: lizard is not installed` and treats the
ratchet as unchanged for these files, so the ratchet was not measured locally. Nothing in this change adds a function
to product code — the fix rewrites two statements inside the existing loop — and the two new test helpers are a
straight-line builder (no branch) and a two-operand range check (one branch).)

Registration: no list change was needed. `src/core/NoteTransform.cpp` is a fork-NEW file already in
`tests/fork-sources.txt:2189`; the test file is under `tests/**`, which the ledger gate allows by rule
(`tests/no-upstream-regression-gate.sh:14`). The gate above confirms both.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R LOGS/fix.patch` (EXIT 0), rebuild (EXIT 0), `ctest -R '^NoteTransformTest$'` (EXIT **8**), both new
  slots fail — see the `FAIL!` line quoted above from `test-4b-unfixed-1.log`. Restored: `git apply LOGS/fix.patch`
  (EXIT 0), rebuild (EXIT 0), same ctest (EXIT **0**), `test-4b-fixed-1.log`. The original RED run before the fix is
  `test-red-2.log` (EXIT 8); the GREEN run after it is `test-green-1.log` (EXIT 0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It injects every value the draw depends on:
  the note's identity (key 60, length 24, position `tick_t` max), the grid, the mode, the span and the seed; it
  replays seeds 0..63. `quantizeNotes()` is a pure function of those through `NoteRandom::rollUnit()`
  (`include/NoteRandom.h:67`); no Engine, no thread, no timer, no file, no environment.
- **The fix is at the cause and complete: every caller and sibling checked.** Caller `groove::quantize`
  (`ControlCommandsGrooveEdit.cpp:358`) passes the list through and does not re-check the position, so the bound is
  applied where the addition happens. Siblings: `Note::quantized()` (`Note.cpp:510-536`) already saturates in 64
  bits and this makes `quantizeNotes()` consistent with it; the velocity draw in the same loop is already clamped to
  the volume rails and cannot overflow; `quantizePositions()`/`gridTarget()` carry no jitter and are untouched (their
  own rounding overflow is a separate latent defect, listed below). No header changed, so no other target needed a
  rebuild; `zene` and the test were rebuilt anyway for every run.
- **No collateral damage.** No file format, serialiser, save path or command schema was touched. `Note::setPos`,
  `Note::loadSettings`, `MidiClip::loadSettings` and the groove command's argument ranges are unchanged, so old
  projects load exactly as before. The new upper bound is `tick_t`'s own maximum, which no legitimate caller can
  exceed (it is the type's range), and the lower bound stays the existing floor at tick 0, so no caller that
  legitimately moves a note above the song length is refused: the note is placed at the last representable tick
  instead of wrapping. The family run (`test-green-family-1.log`, EXIT 0) covers the engine test the draw comes from
  (`NoteRandomTest`) and the real-binary socket test of the caller (`ControlGrooveCommands`).
- **ALREADY-FIXED/FALSE-POSITIVE evidence is not claimed:** the verdict is FIXED, and the baseline code is quoted
  above and measured by the RED runs.

## Other findings

Not fixed here (outside this finding's cause; listed so they are not lost):

- `src/core/NoteTransform.cpp:293-302` (`gridTarget`) and `:258-287` (`quantizePositions`) round with
  `(pos + grid/2)` / `(pos + grid - 1)` in `int`. A note within `grid/2` ticks of `tick_t`'s ceiling overflows there
  before any jitter is added, in Nearest/Ceil mode. Same class, different value: a separate finding.
- `src/core/ControlCommandsGrooveEdit.cpp:320-327` (`applySwing`) adds the swing `delay` to the tick in `int` with no
  bound. Reachable with a note near the ceiling, before and after this fix (the swing delay is applied after the
  quantise and is independent of it), so this change neither introduces nor worsens it.
- `src/gui/ArrangerLandmarks.cpp:66` still computes `std::abs(marker.tick - tick)` in `tick_t`; already flagged by
  `docs/qwen-fixes-2026-10/cluster-new-p16-282.md`.
