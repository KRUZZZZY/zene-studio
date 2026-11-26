FIXED

# Cluster new-p16-6: changing an offset fade's length bypassed pair validation

`clip.set_fade` no longer accepts a fade length that turns an offset pair into a state the render drops. The pair is
now guarded by the same rule the render, the gain curve, project load and the GUI already use
(`withValidOffsetFades`), and the offsets-only exemption stays where it was needed.

## What was wrong (file:line on this branch, before the fix)

- `src/core/ControlCommandsClipEdits.cpp:232-236` (before): `offsetFadesArePaired` returned `true` as soon as the two
  *offsets* matched the stored ones, so a change to either *ramp length* skipped pair validation entirely.
- `src/core/ClipEdits.cpp:171-174`: `isOffsetFadePair` — a pair is both offsets above 0 **and both ramps above 0**.
- `src/core/ClipEdits.cpp:202-213`: `withValidOffsetFades` answers a non-pair with `clearOffsetFades`, so the render
  uses `fadeInOffsetTicks = fadeOutOffsetTicks = 0`: the fade-in moves back to the clip's first tick and the fade-out
  to its last. The gain curve (`clipGainCurveAt`), the play handle (`SamplePlayHandle`) and the GUI
  (`src/gui/clips/SampleClipView.cpp:267`) all go through it.
- `src/core/Clip.cpp:684-692`: project load already treats "an offset next to a zero-length ramp" as no pair, so the
  saved-data rule and the command rule now agree.
- Owner decision `docs/m0-owner-decisions-2026-10-08.md:119` (round 3, R2): the pair is "both set, both ramps above 0";
  the `clip.set_fade` refusal excepted only offsets "untouched by the caller". Lines 129-131 of the same document say a
  stale pair is repaired where it is used, not refused — so the exemption could not simply be deleted.

Measured, not assumed: with a 400-tick clip holding `fade_out 50 @ offset 100` / `fade_in 50 @ offset 300`,
`clip.set_fade {"fade_in": 0}` returned `ok` before the fix (`test-1-red.log`), and the stored state then renders with
no offsets at all while the reply still reports `fade_in_offset: 300`.

Correction to the patrol text: the "ramps overlap from tick 30 to 40" mechanism is **not** reachable —
`withValidOffsetFades`/`checkFadesFit` keep the two ramps adjacent at the shared edge
(`fade_in_offset == length - fade_out_offset`) and refuse a ramp that does not fit. The reachable defect is the pair
being silently **dropped**, which moves both ramps to the clip's edges. That is the case the regression test pins.

## The fix

`src/core/ControlCommandsClipEdits.cpp:229-257`:

- `keepsOffsetFades(edits, lengthTicks)` (line 232) asks the render's own function whether the offsets survive.
- The early return (line 249) now requires the offsets to be unchanged **and** the render's use of the pair to be
  unchanged. A length edit that would drop the pair falls through to the existing strict check and is refused with the
  message that already states the rule ("both ramps above 0 … both offsets 0 clear it").
- Nothing else changes: `withValidOffsetFades` itself is untouched, so render, gain curve, load and GUI behaviour are
  bit-identical. No header changed, no new control command, no new undo step (a refusal writes nothing).

Consistency check of callers and siblings: `offsetFadesArePaired` has one caller (`validateFadeArguments`, line 286
before / 300 after) and one path into it (`clip.set_fade`). `clip.set_gain`, `clip.set_polarity`, `clip.set_record` do
not touch lengths or offsets. `clip.crossfade` derives its pair from `ContainedCrossfade` and validates with
`checkFadesFit`; it zeroes both offsets itself (`crossfadeSides`, lines 142-149), so it is unaffected. `clip.move`,
`clip.trim` and a resize change the clip's *length*, which the exemption still tolerates on purpose (test
`aStalePairStillTakesALengthEdit`).

## Test matrix

| Path | Case | Where |
|---|---|---|
| normal | a shorter fade-in on a live pair is accepted, offsets kept | `aLengthEditCannotTurnAPairIntoEdgeFades` |
| failure | `fade_in: 0` and `fade_out: 0` next to a pair: refused, typed message, state unchanged | same test |
| reconfiguration | both offsets 0 with the length still clears the pair (the documented way out) | same test |
| stale (the exemption) | a pair a resize left behind still takes a length edit; the render repairs it | `aStalePairStillTakesALengthEdit` |
| audio thread | no render/process code touched; the added work is one POD copy plus `withValidOffsetFades` in a command handler on the control thread — no allocation, lock, wait or log per period | `git diff` is 2 files, both control/test |
| platforms | C++20, no Qt-6-only API, no new Qt type, no header change (so no dependent target rebuild); Qt 5 / MSVC agnostic | `src/core/ControlCommandsClipEdits.cpp` uses `tick_t`/`ClipEdits` only |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-6.r1/logs`. Builds ran from the worktree root,
CTest from `build/tests`. Exit codes are unpiped (`echo EXIT=$?` right after the command).

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| Build with the regression test added, before the fix | `cmake --build build --target ClipOffsetFadePairTest -j4` | 0 | `build-1-red.log` |
| RED, before the fix | `ctest -R ClipOffsetFadePairTest --output-on-failure` | 8 | `test-1-red.log` |
| Build the fix | `cmake --build build --target zene ClipOffsetFadePairTest -j4` | 0 | `build-2-green.log` |
| GREEN, with the fix | `ctest -R ClipOffsetFadePairTest --output-on-failure` | 0 | `test-2-green.log` |
| Build the family's 15 missing test binaries | `cmake --build build --target ClipEditsTest ClipFadesRenderTest ClipPolarityTest ClipOffsetFadeTest ClipLinkTest ClipLinkPersistenceTest LinkedClipEditsTest LinkedClipGroupEditsTest ArrangementModesTest AudioAutomationToolsTest AudioEditingTest CrossfadeEditorTest MidiClipLinkedEditTest ClipEditsMenuTest SessionArrangementRecordTest -j4` | 0 | `build-3-family.log` |
| Family run (first attempt, 15 binaries not yet built: "Not Run") | `ctest -R "ClipEditsTest\|…\|ControlClipPolarity" --output-on-failure` | 8 | `test-3-family.log` |
| Family run after that build | same command | 0 | `test-4-family.log` |
| Write the product-only patch | `git diff -- src/core/ControlCommandsClipEdits.cpp > …/logs/fix.patch` | 0 | `fix.patch` |
| Reverse the product change | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-6.r1/logs/fix.patch` | 0 | `step4b-reverse.log` |
| Rebuild without it | `cmake --build build --target zene ClipOffsetFadePairTest -j4` | 0 | `step4b-reverse.log` |
| RED without the fix (step 4b) | `ctest -R ClipOffsetFadePairTest --output-on-failure` | 8 | `test-5-red-without-fix.log` |
| Re-apply the product change | `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-6.r1/logs/fix.patch` | 0 | `step4b-reapply.log` |
| Rebuild with it | `cmake --build build --target zene ClipOffsetFadePairTest -j4` | 0 | `step4b-reapply.log` |
| GREEN again (step 4b) | `ctest -R ClipOffsetFadePairTest --output-on-failure` | 0 | `test-6-green-with-fix.log` |
| Family on the final tree | `ctest -R "ClipEditsTest\|…\|ControlClipPolarity" --output-on-failure` | 0 | `test-7-family-final.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |

The two RED runs failed on the same assertion, which is the bug:

```
FAIL!  : ClipOffsetFadePairTest::aLengthEditCannotTurnAPairIntoEdgeFades() '!zeroed.ok' returned FALSE. (fade_in)
   Loc: [../../tests/src/core/ClipOffsetFadePairTest.cpp(152)]
Totals: 9 passed, 1 failed
```

`gates-1.log` (unpiped exit 0): `PASS fork-sources`, `PASS all-sources-reproduce`, `PASS no-upstream-regression`,
`PASS check-namespace`, `PASS no-tautology`, `PASS doc-figures`, `PASS complexity` (no new item in my files),
`PASS file-length` (no new item in my files) — `RESULT: PASS`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED: `test-1-red.log` exit 8
  (before any product change) and `test-5-red-without-fix.log` exit 8 (patch reversed with `git apply -R`, exit 0,
  rebuild exit 0). GREEN: `test-2-green.log` exit 0 and `test-6-green-with-fix.log` exit 0 (patch re-applied, exit 0,
  rebuild exit 0). Both RED runs name the new test and the same assertion.
- **Deterministic.** No sleeps, no wall-clock, no threads: the test drives `ControlRegistry::invoke` on one clip it
  builds itself (`sampleClipAt`) and reads `Clip::clipEdits()` and the pure function `withValidOffsetFades`. Nothing is
  driven from the audio thread; no timestamps are involved at all.
- **Fix at the cause and complete.** The cause is the offsets-only exemption at
  `src/core/ControlCommandsClipEdits.cpp:235` (before); the fix compares what the render does with the pair (line 249)
  and keeps the strict check (line 250). One caller (`validateFadeArguments`), one command (`clip.set_fade`); the
  siblings that write `ClipEdits` were read and none of them sets a fade length from caller input except this command.
  `withValidOffsetFades` is unchanged, so no other user of the pair rule changes.
- **No collateral damage.** The load path (`src/core/Clip.cpp:684-692`) is untouched, so saved projects load exactly as
  before. The added check fires only when a caller of `clip.set_fade` takes a ramp length to 0 while an offset pair is
  stored; the only known legitimate oddity — a pair a resize left stale — is still accepted and is pinned by
  `aStalePairStillTakesALengthEdit`. `clip.crossfade` and `arrangement.modes` do not go through this function.
- **ALREADY-FIXED / FALSE-POSITIVE item:** not applicable, the verdict is FIXED. The evidence for the decision is the
  file:line list above plus the measured accepted edit in `test-1-red.log`.

## Other findings

- The GUI's fade submenu (`src/gui/ClipEditsMenu.cpp:250-251` → `addFadeMenu`) passes one length only, so a GUI user
  who wants to *clear* an offset pair now gets the refusal message. There is still a GUI way out: re-crossfading the two
  clips in clamp mode zeroes both offsets (`crossfadeSides`, `ControlCommandsClipEdits.cpp:142-149`). Not changed here —
  it is a `src/gui` edit and outside this bug.
- `test-3-family.log` is exit 8 because 15 family binaries had never been built in this build tree ("Not Run"), not
  because of a product failure; after `build-3-family.log` (exit 0) the same selector passed 19/19. Reported rather than
  dropped so the exit-code table stays auditable.
