FIXED

# Cluster new-p16-6: changing an offset fade's length bypassed pair validation

`clip.set_fade` no longer accepts a fade length that turns an offset pair into a state the render drops. The pair is
judged by what the render will do with it (`withValidOffsetFades`), not only by whether the offsets changed.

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
`clip.set_fade {"fade_in": 0}` returned `ok` before the fix (`test-1-red.log`), and that stored state then renders with
no offsets at all while the reply still reports `fade_in_offset: 300`.

Correction to the patrol text: the "ramps overlap from tick 30 to 40" mechanism is **not** reachable —
`withValidOffsetFades`/`checkFadesFit` keep the two ramps adjacent at the shared edge
(`fade_in_offset == length - fade_out_offset`) and refuse a ramp that does not fit. The reachable defect is the pair
being silently **dropped**, which moves both ramps to the clip's edges. That is the case the regression test pins.

## The fix

`src/core/ControlCommandsClipEdits.cpp:230-246` (final):

- line 234 computes `kept` — the ClipEdits the render will actually use, from the same function the render uses.
- line 239 accepts only when the render uses the request as-is (`kept == edits`), or when the caller left both offsets
  alone **and** the render still keeps a pair (`kept.fadeInOffsetTicks != 0`). A length taken to 0 makes
  `withValidOffsetFades` drop the pair, so that edit now falls through to the existing refusal (lines 240-244), whose
  message already says "both ramps above 0 … both offsets 0 clear it".
- The rule is not duplicated: the pair-ness comes from `withValidOffsetFades`, so the command, the render, the gain
  curve, load and the GUI cannot drift apart. Nothing else changed — no header, no new control command, and a refusal
  writes nothing, so undo is still one honest step. The new work is one POD copy on the control thread; no per-period
  path gained an allocation, lock, wait or log.

Callers and siblings checked: `offsetFadesArePaired` has one caller (`validateFadeArguments`, now line 300) and one
path into it (`clip.set_fade`). `clip.set_gain`, `clip.set_polarity`, `clip.set_record` do not touch lengths or
offsets. `clip.crossfade` derives its pair from `ContainedCrossfade` and validates with `checkFadesFit`; it zeroes both
offsets itself (`crossfadeSides`, lines 142-149). `clip.move`, `clip.trim` and a resize change the clip's *length*,
which the exemption still tolerates on purpose (test `aStalePairStillTakesALengthEdit`).

The file-length ratchet shaped the implementation: this fork-new file was at exactly 500 code lines
(`tests/file-length-gate.sh --check`, limit 500), so the rule had to fit in the guard's existing line budget. That is
why there is one guard line rather than a named helper.

## Test matrix

| Path | Case | Where |
|---|---|---|
| normal | a shorter fade-in on a live pair is accepted, offsets kept | `aLengthEditCannotTurnAPairIntoEdgeFades` |
| failure | `fade_in: 0` and `fade_out: 0` next to a pair: refused, typed message, state unchanged | same test |
| reconfiguration | both offsets 0 with the length still clears the pair (the documented way out) | same test |
| stale (the exemption) | a pair a resize left behind still takes a length edit; the render repairs it | `aStalePairStillTakesALengthEdit` |
| audio thread | no render/process code touched; the added work is one `withValidOffsetFades` call (POD copy) in a command handler on the control thread — no allocation, lock, wait or log per period | `git diff` = 2 files (command + test) |
| platforms | C++20, no Qt-6-only API, no new Qt type, no header change (no dependent rebuild); Qt 5 / MSVC agnostic | uses `ClipEdits`/`tick_t` only |

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-6.r1/logs`. Builds ran from the worktree root, CTest
from `build/tests`. Every exit code is unpiped (`echo EXIT=$?` immediately after the command).

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| Build with the regression test in place, product untouched | `cmake --build build --target ClipOffsetFadePairTest -j4` | 0 | `build-1-red.log` |
| **RED against the base product** | `ctest -R ClipOffsetFadePairTest --output-on-failure` | 8 | `test-1-red.log` |
| Build the fix (final form) plus the family targets | `cmake --build build --target zene ClipOffsetFadePairTest ClipEditsTest ClipFadesRenderTest ClipPolarityTest ClipOffsetFadeTest ClipLinkTest ClipLinkPersistenceTest LinkedClipEditsTest LinkedClipGroupEditsTest ArrangementModesTest AudioAutomationToolsTest AudioEditingTest CrossfadeEditorTest MidiClipLinkedEditTest ClipEditsMenuTest SessionArrangementRecordTest -j4` | 0 | `build-4-family.log` |
| Family with the fix | `ctest -R "ClipEditsTest\|ClipFadesRenderTest\|ClipPolarityTest\|ClipOffsetFadeTest\|ClipOffsetFadePairTest\|ClipLinkTest\|ClipLinkPersistenceTest\|LinkedClipEditsTest\|LinkedClipGroupEditsTest\|ArrangementModesTest\|AudioAutomationToolsTest\|AudioEditingTest\|CrossfadeEditorTest\|MidiClipLinkedEditTest\|ClipEditsMenuTest\|SessionArrangementRecordTest\|ControlArrangementGroupEdits\|ControlAudioEditing\|ControlClipPolarity" --output-on-failure` | 0 | `test-8-family-v2.log` |
| Write the product-only patch against the base | `git diff 3436a808b6 -- src/core/ControlCommandsClipEdits.cpp > …/logs/fix.patch` | 0 | `step4b-v3-reverse.log` |
| Reverse it (step 4b) | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-6.r1/logs/fix.patch` | 0 | `step4b-v3-reverse.log` |
| Rebuild without the fix | `cmake --build build --target zene ClipOffsetFadePairTest -j4` | 0 | `step4b-v3-reverse.log` |
| **RED with the fix reverted** | `ctest -R ClipOffsetFadePairTest --output-on-failure` | 8 | `test-11-red-v2.log` |
| Re-apply it | `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-6.r1/logs/fix.patch` | 0 | `step4b-v3-reapply.log` |
| Rebuild with the fix | `cmake --build build --target zene ClipOffsetFadePairTest -j4` | 0 | `step4b-v3-reapply.log` |
| **GREEN with the fix** | `ctest -R ClipOffsetFadePairTest --output-on-failure` | 0 | `test-12-green-v2.log` |
| Family on the final tree | the family selector above | 0 | `test-13-family-final-v2.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-2.log` |
| File-length gate on its own | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length.log` |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-6` | 0 | `submit-3.log` (`RESULT: PASS - submit`) |

Both RED runs failed on the same assertion, which is the bug:

```
FAIL!  : ClipOffsetFadePairTest::aLengthEditCannotTurnAPairIntoEdgeFades() '!zeroed.ok' returned FALSE. (fade_in)
   Loc: [../../tests/src/core/ClipOffsetFadePairTest.cpp(152)]
Totals: 9 passed, 1 failed
```

`gates-2.log` (unpiped exit 0): `PASS fork-sources`, `PASS all-sources-reproduce`, `PASS no-upstream-regression`,
`PASS check-namespace`, `PASS no-tautology`, `PASS doc-figures`, `PASS complexity` (no new item in my files),
`PASS file-length` (no new item in my files) — `RESULT: PASS`.

## Re-verification on the final tree (later session, fresh logs)

The whole proof was re-run against commit `8b78c5ce1b` (the tree as committed), so the RED/GREEN claim does not rest on
the earlier session's logs alone. Nothing in the source changed: the patch below is the committed product change
diffed against base `3436a808b6`, reversed out of the working tree and applied back.

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| Write the product-only patch against the base | `git diff 3436a808b6 HEAD -- src/core/ControlCommandsClipEdits.cpp > …/logs/fix-2.patch` (20 lines) | 0 | this table |
| Reverse it | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-6.r1/logs/fix-2.patch` | 0 | this table |
| Rebuild without the fix | `cmake --build build --target zene ClipOffsetFadePairTest -j4` | 0 | `build-5-red.log` |
| **RED with the fix reverted** | `cd build/tests && ctest -R ClipOffsetFadePairTest --output-on-failure` | 8 | `test-14-red.log` |
| Re-apply it | `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-6.r1/logs/fix-2.patch` | 0 | this table |
| Rebuild with the fix | `cmake --build build --target zene ClipOffsetFadePairTest -j4` | 0 | `build-6-green.log` |
| **GREEN with the fix** | `cd build/tests && ctest -R ClipOffsetFadePairTest --output-on-failure` | 0 | `test-15-green.log` |
| Family on the final tree | the 19-test selector from the table above | 0 (19/19 passed) | `test-18-family-final.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`) | `gates-4.log` |

The RED run names the same assertion as before, so the test is still failing for the bug and not for its surroundings:

```
FAIL!  : ClipOffsetFadePairTest::aLengthEditCannotTurnAPairIntoEdgeFades() '!zeroed.ok' returned FALSE. (fade_in)
   Loc: [../../tests/src/core/ClipOffsetFadePairTest.cpp(152)]
```

Two selector mistakes in this session, kept because the exit codes are part of the record: `ctest -R Clip`
(`test-16-family.log`, exit 8) matches 1000+ names, among them binaries never built in this tree ("Not Run") and
`NoFfmpegVideoClipsCompileCheck (Failed)`, none of them in this change; and a selector whose pipes were passed as
`\|` matched nothing (`test-17-family-final.log`, exit 0 with "No tests were found", which proves nothing). The
19-test selector in `test-18-family-final.log` replaces both.

## Iteration notes (so the logs above are not the whole story)

- The first form of the fix (commit `596df60a5b`) used a named helper `keepsOffsetFades`; it was green
  (`build-2-green.log` exit 0, `test-2-green.log` exit 0) but the file-length ratchet failed it:
  `REGRESSION: new file over 500 lines: src/core/ControlCommandsClipEdits.cpp (508)` — the file was at exactly 500
  code lines, so +8 failed. Logs: `gates-1.log` (before the commit it still said PASS), `submit-1.log`, `submit-2.log`,
  `gate-file-length.log`. The rule was re-expressed in the guard's own line budget (final form above); the helper is
  gone, so nothing of it remains.
- One intermediate step-4b attempt reverted only the v1→v2 delta instead of the base change (`step4b-v2-reverse.log`,
  `test-10-green-v2.log`), because at that point HEAD already held the first fix. That attempt proves nothing and is
  superseded: the reversal above diffs against base `3436a808b6` and its RED run is `test-11-red-v2.log`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED: `test-1-red.log` exit 8
  (product untouched, before any fix) and `test-11-red-v2.log` exit 8 (product change reversed with `git apply -R`,
  exit 0, rebuild exit 0). GREEN: `test-12-green-v2.log` exit 0 after `git apply` exit 0 and rebuild exit 0. Both RED
  runs name the new test and the same assertion; the family runs around them are `test-8-family-v2.log` and
  `test-13-family-final-v2.log`, both exit 0. Re-run from the committed tree in a later session:
  `git apply -R …/fix-2.patch` exit 0 + `cmake --build build --target zene ClipOffsetFadePairTest -j4` exit 0 →
  `test-14-red.log` **exit 8**, `FAIL! … aLengthEditCannotTurnAPairIntoEdgeFades() '!zeroed.ok' returned FALSE.
  (fade_in)`; then `git apply …/fix-2.patch` exit 0 + the same build exit 0 → `test-15-green.log` **exit 0**, and
  `test-18-family-final.log` exit 0 with "100% tests passed out of 19".
- **Registration.** `src/core/ControlCommandsClipEdits.cpp` and `tests/src/core/ClipOffsetFadePairTest.cpp` are both
  already listed in `tests/fork-sources.txt` (fork-new files), so no registration line was added or needed;
  `gates-4.log` (`fork-sources` PASS, `all-sources-reproduce` PASS, exit 0) re-checks it on the committed tree.
- **Deterministic.** No sleeps, no wall-clock, no threads: the test builds its own 400-tick `SampleClip`, drives
  `ControlRegistry::invoke` on the control thread and reads `Clip::clipEdits()` plus the pure function
  `withValidOffsetFades`. No timestamps are involved; nothing runs on the audio thread.
- **Fix at the cause and complete.** The cause is the offsets-only exemption (old line 235); the guard (line 239) now
  asks the render's own function whether the pair survives, and the strict check (old line 236) is folded into the same
  guard. One caller (`validateFadeArguments`, line 300), one command (`clip.set_fade`); the sibling writers of
  `ClipEdits` were read and none of them takes a fade length from caller input except this command.
  `withValidOffsetFades` is unchanged, so no other user of the rule changes.
- **No collateral damage.** The load path (`src/core/Clip.cpp:684-692`) is untouched, so saved projects load exactly as
  before. The added refusal fires only when a `clip.set_fade` caller takes a ramp length to 0 while the stored state
  has offsets; the only known legitimate oddity — a pair a resize left stale — is still accepted and pinned by
  `aStalePairStillTakesALengthEdit`. A legacy state that already holds offsets next to a zero ramp (possible only via
  `setClipEdits` from code, never from load or from this command) now gets refused too; that is the same rule applied
  to the stored state rather than to the edit.
- **ALREADY-FIXED / FALSE-POSITIVE item:** not applicable, the verdict is FIXED. The decision rests on the file:line
  list above plus the accepted edit measured in `test-1-red.log`.

## Other findings

- The GUI's fade submenu (`src/gui/ClipEditsMenu.cpp:250-251` → `addFadeMenu`) passes one length only, so a GUI user
  who wants to clear an offset pair now gets the refusal message. There is still a GUI way out: re-crossfading the two
  clips in clamp mode zeroes both offsets (`crossfadeSides`, `ControlCommandsClipEdits.cpp:142-149`). Not changed here —
  it is a `src/gui` edit and outside this bug.
- `test-3-family.log` is exit 8 because 15 family binaries had never been built in this build tree ("Not Run"), not
  because of a product failure; after `build-3-family.log` (exit 0) the same selector passed 19/19. Listed rather than
  dropped so the exit-code record stays auditable.
