FALSE-POSITIVE

# Cluster new-p16-343 - comp swipe tick arithmetic "can overflow"

## Verdict

**FALSE-POSITIVE.** The expression the finding names is real - `CompSwipeStrip::tickAt()` computes its
span as `m_end - m_begin` in `int` (`src/gui/CompSwipeStrip.cpp:173-177`) - but the state the
finding needs cannot reach the widget. `m_begin` can never be negative and `m_end` can never exceed
`INT_MAX` (it is an `int` read from the composite, whose segments hold `int` ticks capped by the
schema at `0x7fffffff`), so the span is always in `[1, 2147483647]`: a range `int` represents
exactly. The finding's `when` clause - "state contains `begin = INT_MIN` and `end = INT_MAX`" - has
no writer in the tree.

The widest state the product can produce is `begin = 0`, `end = 0x7fffffff` (`comp.select` takes
`tickProperty()` ends, `src/core/ControlVocabulary.cpp:117-120`). There the span is exactly
`INT_MAX`, and `tickAt()` still answers correctly at every `x`: `fraction` is clamped to `[0, 1]`
(`src/gui/CompSwipeStrip.cpp:175`), so the product is at most `1.0 * 2147483647.0` = `2147483647.0`,
whose conversion to `int` is in range, and `m_begin +` that is at most `INT_MAX`. `begin = INT_MIN`
is also not merely absent but refused at three layers (model, schema, project load) - see Evidence.

No product and no test file changed in this session: this is a claim-only closure. The tree's own
`TakeLaneCompTest` (model) and `TakeLanesPanelTest` (the strip's GUI) both pass on this branch - run
this session, EXIT 0 both - so the behaviour the finding describes as broken is the behaviour the
existing tests pin as correct.

## Where `m_begin` / `m_end` get their values (the whole state space)

| Step | Code | Bound it imposes |
| --- | --- | --- |
| the strip's only writer | `src/gui/CompSwipeStrip.cpp:128-171` (`setState`), assignments at `:142`, `:150`, `:155`, `:161` | `m_end > m_begin` in every branch; the fallback is `0 .. 4*ticksPerBar()` (`:159-163`) |
| its only product caller | `src/gui/TakeLanesPanel.cpp:280-290` - `comp.get_state`, then `m_strip->setState(state.result)` | the strip's state IS `comp.get_state`'s answer (`include/CompSwipeStrip.h:53`) |
| composite begin/end | `src/core/ControlCompSupport.cpp:208-230` -> `TakeLaneModel::span()` `src/core/TakeLane.cpp:514-520` | first segment's `beginTick`, last segment's `endTick` |
| segment writers | `TakeLaneModel::selectSegment` -> `canSelect`, `src/core/TakeLane.cpp:374-376`: `if (beginTick < 0 \|\| endTick <= beginTick \|\| sourceOffset < 0) { return false; }` | no negative begin, ever |
| wire args | `tickProperty()` = `integerProperty(0, 0x7fffffff)` (`src/core/ControlVocabulary.cpp:117-120`), validated before the handler (`src/core/ControlRegistry.cpp:255-259`), then `checkRange()` refuses `begin < 0` (`src/core/ControlCommandsCompEdits.cpp:84-98`) | `0 <= begin < end <= INT_MAX` |
| project load | `readNonNegativeInt` (`src/core/TakeLanePersistence.cpp:84-96`) drops any segment with a negative `begin`/`end`/`slip` (`:186-192`) | `0 <= begin < end <= INT_MAX` |
| take clips (`takeSpan`, the other half of the span) | `src/gui/CompSwipeStrip.cpp:59-73` reads `clip->startPosition()`/`endPosition()`; `m_startPosition` is written only by the constructors (`src/core/Clip.cpp:67`, `:106`) and `Clip::movePosition` (`src/core/Clip.cpp:284-291`, `std::max(0, pos.getTicks())`), which every loader calls and only for a non-negative `pos` (`src/core/SampleClip.cpp:1087-1092`, `src/tracks/MidiClip.cpp:518-520`, `src/core/PatternClip.cpp:74-80`, `src/core/AutomationClip.cpp:1283`) | `0 <= takeBegin < takeEnd` |

So in `tickAt()`: `0 <= m_begin < m_end <= INT_MAX`, therefore `1 <= m_end - m_begin <= INT_MAX`.
No signed overflow is possible, and no tick can come back wrong: `m_begin + cast(...)` is bounded by
`m_end`.

## Commands I ran this session

| # | Command (from the worktree unless noted) | Exit | Log / key output |
| --- | --- | ---: | --- |
| 1 | `cmake --build build --target TakeLanesPanelTest TakeLaneCompTest -j4` | 0 | `build-1.log`: `[100%] Built target TakeLaneCompTest`, `EXIT=0` |
| 2 | `cd build/tests && ctest -R '^(TakeLanesPanelTest\|TakeLaneCompTest)$' --output-on-failure` | 0 | `test-1.log`: `TakeLaneCompTest 0.73 s`, `TakeLanesPanelTest 1.43 s`, `100% tests passed out of 2`, `EXIT=0` |
| 3 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-343` | 0 | `gate-1-feature-check.log`: all 8 gates `PASS`, `RESULT: PASS`, `EXIT=0` |
| 4 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-343 new-p16-343` | 0 | `submit-1.log`: 5 `PASS`, no `FAIL`, `RESULT: PASS - submit`, `EXIT=0`; the same command re-run after the second report commit (`submit-2.log`) also exited 0 with 5 `PASS` |

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-343.r1/logs`.

The `cat -n` slices that back every `file:line` above are in `evidence-1-strip-setsState-tickAt.log`,
`evidence-2-tickAt-xOf.log`, `evidence-3-xOf-movedTick-compAtCursor.log`,
`evidence-4-movedTick-compAtCursor-bodies.log`, `evidence-5-contract-chain.log` and
`evidence-6-compositeState.log` in the same folder.

## Changed files

Product: none. Tests: none. Docs: `docs/qwen-fixes-2026-10/cluster-new-p16-343.md` (this report).

No new source file (so no `tests/fork-sources.txt` entry), no inherited file changed (so no
`tests/upstream-modifications.txt` entry), no new control command, no snapshot or gate change.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes):** not
  applicable - there is no product change to revert. This is the claim-only closure that
  `submit_check.py` names for `ALREADY-FIXED`/`FALSE-POSITIVE` ("independent QA must verify its
  cited code/contract"). The standing tests for the two halves were run instead: `TakeLaneCompTest`
  and `TakeLanesPanelTest`, both exit 0 (`test-1.log`).
- **The test is deterministic:** no test added. The two tests cited use fixed tracks, fixed segments
  and fixed ticks; nothing reads a clock, sleeps or races.
- **The fix is at the cause and complete:** no fix. What I did check is every writer of the two
  fields the arithmetic uses, which is the whole "caller and sibling" set for this expression:
  `m_begin`/`m_end` are written only in `setState` (`CompSwipeStrip.cpp:142`, `:150`, `:155`,
  `:161`); the composite half is written only by `selectSegment`/`rebuild` (`src/core/TakeLane.cpp:395`,
  `:467`), both of which refuse a negative begin (`:376`, `:480`); the take half only by
  `Clip::movePosition` (`src/core/Clip.cpp:284-291`). All four readers of the span
  (`tickAt` `:173`, `xOf` `:269`, `movedTick` `:466`, `compAtCursor` `:498`) were read; see Other
  findings for the one that is not protected by the `[1, INT_MAX]` range.
- **No collateral damage:** nothing changed, so old projects, saved data and every other caller behave
  exactly as before. I added no limit or check.
- **If the verdict is FALSE-POSITIVE, the code/contract that shows it:**
  `src/core/TakeLane.cpp:374-376` (the model itself refuses a negative composition begin),
  `src/core/ControlVocabulary.cpp:117-120` with `src/core/ControlCommandsCompEdits.cpp:121-127`
  (wire ticks are `0..INT_MAX`, i.e. `INT_MIN` is not expressionable), and
  `src/core/TakeLanePersistence.cpp:84-96` + `:186-192` (a project file's negative `begin` is
  dropped) - with `src/core/Clip.cpp:284-291` closing the take-clip half at `>= 0`. The tree's own
  test of the first of these is `tests/src/core/TakeLaneCompTest.cpp:108`
  (`QVERIFY(!model.canSelect(-1, 10, 0)); // negative start`) and of the third `:154-155`
  (`begin="-1"` dropped), and I ran that test this session (exit 0).
- **Sibling commands in the command files I changed:** I changed no command file. This run's only
  change is this report, so no sibling command's behaviour is touched.

## What I did not verify

- I did not build with UBSan and drive the strip with a hand-crafted `INT_MIN` state, because no
  product path can produce one - showing that is the whole verdict, and a test that injects it would
  prove only that an unreachable input is handled. The range proof above is the evidence instead: the
  span cannot leave `[1, INT_MAX]`.

## Other findings

- **A reachable `int` overflow exists in the same file, one expression away, and it is not the
  reported one.** `movedTick()` returns `m_keyTick + step` (`src/gui/CompSwipeStrip.cpp:474`) and
  `compAtCursor()` computes `m_keyTick + beatTicks()` (`:502`) - both in `int`. `End` puts the cursor
  at `m_end` (`:472`), so when the composite's end is the schema ceiling (`comp.select` with
  `end = 0x7fffffff`, `src/core/ControlCommandsCompEdits.cpp:121-127`) the cursor sits at or near
  `INT_MAX` and those sums overflow: pressing `Right` there wraps the cursor back to `m_begin`, and
  pressing `Enter` `beatTicks()` before the end comps nothing. This needs a state the GUI cannot
  author (the panel's `PositionBox` caps at `MaxSongLength`, `src/gui/TakeLanesPanel.cpp:52-64`) but
  a control client or a project file can. It is a different expression from the one this cluster
  names, with a different symptom, so per the scope rule ("do not fix unrelated problems here") I
  left it alone; it should be its own cluster (fix: clamp the sums, e.g. in `qint64`, then to
  `[m_begin, m_end]`).
- `xOf()` (`src/gui/CompSwipeStrip.cpp:269-272`) has the same `m_end - m_begin` shape as `tickAt()`,
  so it is covered by the same range proof: no change needed.
- Not checked (so not claimed either way): `paintMidiNotes()` also sums in `int` -
  `midi.startPosition() + midi.startTimeOffset() + note->pos()` and then
  `songTick + note->length()` (`src/gui/CompSwipeStrip.cpp:233-235`). Whether a take clip can legally
  sit close enough to `INT_MAX` for those sums to overflow depends on `clip.add`/`clip.move`'s tick
  bound, which I did not verify in this session.
