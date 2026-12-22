FALSE-POSITIVE

# Cluster new-p20-107: time-scale test "may bless incorrect note scaling and undo"

## Verdict

The finding is conditional ("If `Note` uses the standard LMMS `(pos, length, key)`
constructor") and that premise is false in this codebase. The constructor is
`(length, pos, key)`, and the test's scaled assertions are exactly right. The
partial core of the finding is real but narrow: the old test never asserted the
pre-scale note or the note length / clip length after undo. That gap is closed
by strengthening the test; the product code needs no change. Luna's described
failure mode ("would pass despite incorrect scaling and failure to restore
the original position") does not occur: the product scales correctly and one
`control.undo` restores position, length and clip length, now all asserted.

## Evidence

- Constructor order: `include/Note.h:106-108` declares
  `Note(const TimePos& length, const TimePos& pos, int key = ...)`; the
  definition `src/core/Note.cpp:177-198` assigns `m_length(length)`,
  `m_pos(pos)`.
- The test at `tests/src/core/RangeEditsTest.cpp:275-276` (now `:275-278`)
  creates `Note(TimePos(48), TimePos(96), 60)`, i.e. length 48, position 96.
  Scaling by 2.0 must give position 192 (`96*2`) and length 96 (`48*2`) —
  exactly what the test asserted at the finding's line 197 area (now
  `:281-282`). Under the finding's hypothetical `(pos, length)` order the
  original would be pos 48 / len 96 and the scaled expectation would be
  pos 96 / len 192, which the test never claimed.
- Scaling implementation: `src/core/ControlCommandsClipArrange.cpp:94-102`
  (`scaleNotes`) multiplies both `pos` and `length` by the factor; `:207`
  scales the clip length the same way. Undo is the clip journal checkpoint
  (`:188`, `addJournalCheckPoint`, inverse `control.undo` at `:214`), restored
  via `MidiClip::loadSettings`/`Note::loadSettings` which round-trip `pos`
  and `len` attributes (`src/core/Note.cpp:574-575`).
- The sibling test `timeScaleByOneLeavesAMidiClipUntouched`
  (`RangeEditsTest.cpp:344-346`) already documented the same order explicitly:
  "Note(length, pos, key): the note starts at tick 96 and is 48 long".
- History: the test and `scaleNotes` were introduced together in `9c64bb7988`;
  the constructor order has been `(length, pos)` throughout. No product change
  since has altered scaling or undo semantics (relevant later commits:
  `40223ed57e` factor-1 identity, `7aa28d2883` tick-overflow guard — neither
  touches the asserted values).

## Change

Test-only strengthening of `timeScaleMovesNotesOrLeadsTheSample`
(`tests/src/core/RangeEditsTest.cpp`): pin the constructed note's position
and length before scaling, and after the single `control.undo` assert both
the original position (96), the original length (48) and the original clip
length (`3 * Bar`). No product file changed; no assertion removed or weakened.

## Regression proof (mutation, since there is no product fix to revert)

With the strengthened test in place, two temporary product mutations were
applied, rebuilt and run, then reverted (`git checkout`):

- Mutation A — `scaleNotes` does not scale length (`* 1.0`):
  build EXIT=0 (`build-mut-a.log`); run `FAIL! ... Actual 48 Expected 96
  Loc: RangeEditsTest.cpp(282)` (`test-mut-a.log`), ctest EXIT=8.
- Mutation B — `scaleNotes` does not scale position (`* 1.0`):
  build EXIT=0 (`build-mut-b.log`); run `FAIL! ... Actual 96 Expected 192
  Loc: RangeEditsTest.cpp(281)`, direct binary EXIT=1 (`run-mut-b.log`).
  (ctest was run via the direct binary here because the guard refuses
  `ctest --test-dir`; the equivalent `cd build/tests && ctest` form was used
  for the baseline and mutation-A runs.)
- Restored product code: build EXIT=0 (`build-3.log`); direct run EXIT=0,
  `Totals: 19 passed, 0 failed` (`test-3.log`). Baseline before the test
  change also passed (`test-1.log`, EXIT=0), confirming the product was
  already correct.

## Commands (all logged under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-107.r1/logs/`)

- `cmake --build build --target RangeEditsTest -j4` → EXIT=0 (`build-1.log` baseline; `build-2.log` strengthened test; `build-3.log` restored).
- `cd build/tests && ctest -R RangeEditsTest --output-on-failure` → EXIT=0 (`test-1.log`, `test-2.log`); EXIT=8 under mutation A (`test-mut-a.log`).
- `QT_QPA_PLATFORM=offscreen ./build/tests/RangeEditsTest` → EXIT=1 under mutation B (`run-mut-b.log`); EXIT=0 restored (`test-3.log`).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → EXIT=0, all 8 gates PASS (`gates-1.log`).

## Self-check

- **Regression test FAILS without / PASSES with:** no product fix exists to revert; instead the two mutations above stand in for "incorrect scaling" — each fails the strengthened test (EXIT=8 / EXIT=1) and the restored product passes (EXIT=0, `test-3.log`). This is the step-4b proof adapted to a test-only FALSE-POSITIVE closure, as in cluster 2068.
- **Deterministic:** yes — fixed ticks (48/96/192, `Bar=192`), no timers, sleeps, threads or wall-clock. Drives `clip.time_scale` and `control.undo` through `ControlRegistry::invoke`.
- **Cause and siblings:** no product code changed. Checked the caller chain (`timeScale` → `scaleNotes`/`scaleFits`, `ControlCommandsClipArrange.cpp:94-102,129-142,162-217`) and the sibling factor-1 tests in the same file, which already assert the `(length, pos)` reading. `Note` construction sites across the tree consistently use `(length, pos)` (e.g. `ControlCommandsAudioAnalysis.cpp`, `ControlCommandsClipImportFile.cpp`), so the test now matches house usage.
- **Collateral damage:** none. No product file, saved-data format, limit or command changed; old projects unaffected.
- **FALSE-POSITIVE contract:** constructor order `include/Note.h:106-108` + `src/core/Note.cpp:177-198`; scaling `src/core/ControlCommandsClipArrange.cpp:94-102`; undo via clip checkpoint `:188`/`:214` and `Note::saveSettings` `pos`/`len` round-trip (`src/core/Note.cpp:574-575`).

## Other findings

None.
