FIXED

# Cluster new-p22-70 — clip speed fades can overlap

`clip.speed` clamped `fade_in` and `fade_out` (the tape start and the tape stop) each to
`0..length` on its own and never compared the pair, so a caller could store a pair whose sum
exceeds the clip's length. The handler now refuses that pair (`invalid_args`), which is the rule
its gain-fade sibling already applies; accepted inputs are unchanged.

Round 2 answers the external check that sent round 1 back: the fit check had been added inline and
pushed `lmms::speed` to CCN 12 (target 10). The write half of that function — "checkpoint and
write when the speed envelope changed" — is now the function `writeSpeedIfChanged`, a pure move of
the same condition and the same three statements. With the gate's own tool (`lizard`, installed in
a scratch venv for the measurement) `lmms::speed` measures **CCN 8** and `writeSpeedIfChanged`
**CCN 5**; before the fix `lmms::speed` was 9, after round 1 it was 12. `tests/complexity-baseline.tsv`
is unchanged (`git diff --stat tests/complexity-baseline.tsv` is empty): nothing was re-anchored.

## Decision: REAL

Pre-fix code, at the parent commit `34b5e30a2` (`git show 34b5e30a2:src/core/ControlCommandsSampleTools.cpp`),
lines 145-146:

- `src/core/ControlCommandsSampleTools.cpp:145-146` (pre-fix) — `speedInTicks` and `speedOutTicks`
  were `std::clamp(..., 0, clip->length().getTicks())` independently, and nothing between them and
  `clip->setClipEdits(after)` compared their sum.
- What the overlap does: `src/core/SamplePlayHandle.cpp:306-307` clamps each ramp to the clip's
  frames separately, and `src/core/ClipEdits.cpp:158-167` (`clipSpeedAt`) multiplies BOTH ramps
  into the rate. With the ramps overlapping the clip never reaches the requested speed anywhere
  and the product dips to the `1/32` floor, while `include/ClipEdits.h:144-147` documents the
  envelope as "rises from nothing over the first `speedInTicks` … falls to nothing over the last
  `speedOutTicks`" — a shape an overlapping pair cannot have.
- The intended contract, from the sibling command family:
  `src/core/ControlCommandsClipEdits.cpp:244-264` (`checkFadesFit`) refuses exactly this shape for
  the gain fades — "a pair that overlaps would make the clip's own envelope ambiguous, and the
  caller asked for something else" — and its comment names invariant I4 ("the rejected-edit rule
  and not a clamp"). `clip.set_fade`'s description says "fade_in + fade_out must fit inside the
  clip" (`src/core/ControlCommandsClipEdits.cpp:438-441`).
- The user path can produce it: `src/gui/shell/ShellMenuEntries.cpp:69-73` writes Tape Start as
  `fade_in = min(48, length/2)` and Tape Stop as `fade_out = min(48, length/2)`; on a clip whose
  length is in `(48, 96)` ticks (or on any clip after a resize) the pair sums past the length.
- The loader is untouched and still accepts stored values without a new rejection
  (`src/core/Clip.cpp:451-452`), so projects written before this check load and render exactly as
  before; the check only fires when the caller itself sets `fade_in`/`fade_out`.

Not by design: no AGENTS.md "Verified facts" entry covers speed fades, and the same shape is
refused for the gain fades. Not already fixed: the pre-fix clamps above show no sum check.

## The fix

`src/core/ControlCommandsSampleTools.cpp` (line numbers after round 2):

- `src/core/ControlCommandsSampleTools.cpp:158-173` — the clip length is read once
  (`const tick_t length`), both clamps use it, and when the caller sets `fade_in` or `fade_out` the
  resulting pair is compared as `std::int64_t(speedInTicks) + speedOutTicks > length`. A pair that
  does not fit fails with `ControlErrorKind::InvalidArgs` and a message naming both values and the
  length, before any checkpoint (int64 so two `int32` values cannot overflow).
- `src/core/ControlCommandsSampleTools.cpp:130-142` — `writeSpeedIfChanged(clip, before, after)`:
  the old inline `if (four speed fields changed) { addJournalCheckPoint(); setClipEdits(); setModified(); }`,
  moved out unchanged. `speed()` calls it at line 174. This is the split the complexity ratchet
  asked for; undo still one Clip checkpoint.
- `src/core/ControlCommandsSampleTools.cpp:167-168` — the check is gated on the caller passing a
  fade, so a pair already stored by an older project is not refused when the caller only changes
  the speed ramp (the `Speed Ramp...` menu keeps working on legacy data).
- Accepted states are unchanged, including one ramp alone still being clamped to the clip's length.

## Regression tests

`tests/src/core/AudioAutomationToolsTest.cpp` (existing area test file; already registered; not
changed in round 2):

- `aSpeedFadePairMustFitTheClip` (lines 130-148): a legal tape start is stored; a pair one tick
  past the clip is refused `invalid_args` with "overlap" in the message, writes nothing and adds no
  undo step.
- `aSpeedFadePairMayFillTheWholeClip` (lines 152-166): a pair that exactly fills the clip is
  accepted and stored; a single ramp of `3 × length` is still clamped to `length`.

## Test matrix

| Path | Case | Result |
|---|---|---|
| normal | one tape start, one tape stop stored and reported | accepted before and after (`aSpeedFadePairMustFitTheClip` first call, `aSpeedFadePairMayFillTheWholeClip` first call) |
| failure | `fade_in + fade_out > length` | refused `invalid_args`, no write, no undo step — FAILED with the product change reverted (test-2.log), PASSES with it (test-3.log) |
| boundary | sum exactly `length` | accepted (equal-to-length is a fit; `used <= length` as in `checkFadesFit`) |
| exhaustion / clamp | one ramp larger than the clip | clamped to `length`, accepted, unchanged from before |
| reconfiguration | set fades, then change them again / clear a fade with `0` | accepted; the "Normal Speed" menu arguments (`fade_in`/`fade_out` = 0) still fit |
| undo | refused call | `ProjectJournal::undoDepth()` unchanged; an accepted call is still one Clip checkpoint (`writeSpeedIfChanged`) |
| audio thread | nothing added to a render/process path | the handler is a control command ("Handlers always run on the UI thread", `include/ControlRegistry.h:108`); the added code is an integer comparison, and the `QString` message is built only on the refusal path |
| platforms | Qt 5.15 / Qt 6 / MSVC | `std::int64_t` from `<cstdint>`, `std::clamp`, `QStringLiteral`/`arg`, no platform API, no Qt-6-only call |

## Commands (EXIT codes as printed, unpiped)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-70.r2/logs` (below as `$LOG`).
Builds ran from the worktree root, ctest from `build/tests`. Each command ended in
`> $LOG/<file> 2>&1; echo EXIT=$?`; the echoed value is the EXIT shown.

```sh
cmake --build build --target zene AudioAutomationToolsTest -j4 > $LOG/build-1.log 2>&1; echo EXIT=$?   # 0, split compiled
cd build/tests && ctest -R '^(AudioAutomationToolsTest|ClipTransposeTest|ControlCommandsSnapshot)$' --output-on-failure > $LOG/test-1.log 2>&1; echo EXIT=$?   # 0, 3/3 passed
$LOG/ccnvenv/bin/python -m lizard src/core/ControlCommandsSampleTools.cpp > $LOG/ccn-1.log 2>&1; echo EXIT=$?   # 0, speed CCN 8, writeSpeedIfChanged CCN 5 (HEAD's file: 12, the base's: 9)
git diff 34b5e30a24 -- src/core/ControlCommandsSampleTools.cpp > $LOG/fix.patch; echo EXIT=$?   # 0, the whole product change
git apply -R $LOG/fix.patch; echo EXIT=$?   # 0, product change removed
cmake --build build --target zene AudioAutomationToolsTest -j4 > $LOG/build-2.log 2>&1; echo EXIT=$?   # 0
cd build/tests && ctest -R AudioAutomationToolsTest --output-on-failure > $LOG/test-2.log 2>&1; echo EXIT=$?   # 8, RED
git apply $LOG/fix.patch; echo EXIT=$?   # 0, product change restored
cmake --build build --target zene AudioAutomationToolsTest -j4 > $LOG/build-3.log 2>&1; echo EXIT=$?   # 0
cd build/tests && ctest -R AudioAutomationToolsTest --output-on-failure > $LOG/test-3.log 2>&1; echo EXIT=$?   # 0, GREEN
PATH=$LOG/ccnvenv/bin:$PATH bash tests/complexity-gate.sh --check > $LOG/gate-complexity-1.log 2>&1; echo EXIT=$?   # 0, PASS, 29108 functions, no regression
bash tests/file-length-gate.sh --check > $LOG/gate-filelength-1.log 2>&1; echo EXIT=$?   # 0, PASS
PATH=$LOG/ccnvenv/bin:$PATH python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOG/gate-1.log 2>&1; echo EXIT=$?   # 0, RESULT: PASS with the real ratchet
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOG/gate-2.log 2>&1; echo EXIT=$?   # 0, RESULT: PASS (prescribed command; see the lizard note)
PATH=$LOG/ccnvenv/bin:$PATH python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/kads_submit_extra.py --base 34b5e30a24 --worktree <worktree> > $LOG/extra-2.log 2>&1; echo EXIT=$?   # 0, no problems
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/kads_submit_extra.py --base 34b5e30a24 --worktree <worktree> > $LOG/extra-1.log 2>&1; echo EXIT=$?   # 0 (blind: no lizard)
```

- RED evidence (`test-2.log`): `FAIL! : AudioAutomationToolsTest::aSpeedFadePairMustFitTheClip()
  '!overlap.ok' returned FALSE. ()\n   Loc: [../../tests/src/core/AudioAutomationToolsTest.cpp(142)]`
- GREEN evidence (`test-3.log`): `AudioAutomationToolsTest … Passed … 100% tests passed out of 1`;
  the family run (`test-1.log`) is 3/3: `ClipTransposeTest`, `AudioAutomationToolsTest`,
  `ControlCommandsSnapshot` (the last is the evidence no command id, description, schema or
  reversibility row moved).
- CCN evidence (`ccn-1.log`, `lizard`): working tree `lmms::speed` CCN 8,
  `lmms::writeSpeedIfChanged` CCN 5; `HEAD` (round 1) `lmms::speed` CCN 12; base `34b5e30a24`
  `lmms::speed` CCN 9.
- Gate evidence: `gate-complexity-1.log` says `complexity-gate: 29108 functions in the fork scope;
  61 exceed CCN 10` and `PASS (check mode: no regressions; baseline not written)`; `gate-1.log` is
  the feature-check table with that real ratchet. `gate-filelength-1.log` PASS.
- The lizard note: this box's `python3` has no `lizard` (`complexity-plain.log`:
  `complexity-gate: lizard is not installed — run: pip install lizard`), so the prescribed plain
  run's complexity row cannot see anything — that is how round 1 passed locally and failed
  externally. For round 2 the tool was installed into a throw-away venv inside the log folder
  (`$LOG/ccnvenv`, `python3 -m venv` + `pip install lizard`, EXIT 0) and every gate above was run
  with it first on `PATH`; the plain run is reported as well, and the venv was deleted afterwards.
- Registration: `src/core/ControlCommandsSampleTools.cpp` is already in `tests/fork-sources.txt:1940`
  and `tests/src/core/AudioAutomationToolsTest.cpp` in `tests/fork-sources.txt:2782`; the
  `fork-sources` gate passes.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** The product
   change from the base (`git diff 34b5e30a24 -- src/core/ControlCommandsSampleTools.cpp`, saved as
   `$LOG/fix.patch`) was reverted with `git apply -R` (EXIT 0), rebuilt (`build-2.log`, EXIT 0),
   and `ctest -R AudioAutomationToolsTest` exited 8 with `FAIL! … '!overlap.ok' returned FALSE`
   (`test-2.log`). Re-applied with `git apply` (EXIT 0), rebuilt (`build-3.log`, EXIT 0), reran →
   EXIT 0 (`test-3.log`). The patch is the complete base→worktree product diff and `git apply -R`
   exited 0, so the RED run was made on the base file, i.e. on the buggy code, not merely on the
   absence of this round's split.
2. **The test is deterministic.** It drives the registry synchronously (`ControlRegistry::setReady(true)`
   in `initTestCase`) and asserts on return values and `undoDepth()`; no timers, sleeps, threads or
   wall-clock values. The only inputs are the clip's computed `length()` and integer fade values.
3. **The fix is at the cause and complete.** `clip.speed` is the only authoring path for
   `speedInTicks`/`speedOutTicks` (grep: only `Clip.cpp:433-434/451-452` save/load,
   `SamplePlayHandle.cpp:306-307` and `ClipEdits.cpp` read them). Callers checked:
   `src/gui/shell/ShellMenuEntries.cpp:68-73` (Speed Ramp, Tape Start, Tape Stop, Normal Speed) —
   the first three still work for fitting pairs, "Normal Speed" sends zeros, and a refusal is
   reported through the same command-result path the menu already uses.
   `src/core/ControlReversibilityTableDevices.cpp:201` still classes `clip.speed` as `TrueInverse` on
   the Clip journal checkpoint: the refusal returns before the checkpoint, so no undo class changed.
4. **No collateral damage.** The loader (`src/core/Clip.cpp:451-452`) and the renderer
   (`src/core/SamplePlayHandle.cpp:306-307`, `src/core/ClipEdits.cpp:158-167`) are untouched, so
   saved projects load and render exactly as before. A stored legacy pair is only refused when the
   caller itself sets a fade; a `from`/`to`-only call (the Speed Ramp menu) is still accepted. A pair
   summing exactly to the clip length is accepted, and one ramp alone is still clamped to the
   length, so no other caller that legitimately fills the clip is rejected. The round-2 split moves
   the write block verbatim; `aNoOpSpeedEditDoesNotAddUndoCheckpoint` and the undo assertions in
   the new tests still pass (`test-1.log`, `test-3.log`).
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED.
6. **Sibling commands in `src/core/ControlCommandsSampleTools.cpp`:** `sample.crop`, `sample.make_unique`,
   `clip.fade_curve` (same file) and the `clip.*` / `sample.*` families. `sample.crop` /
   `sample.make_unique` replace the source buffer and never touch `ClipEdits`; `clip.fade_curve` is
   read-only. `clip.set_fade` is the gain-fade sibling and already refuses an overlapping pair
   (`ControlCommandsClipEdits.cpp:244-264`), so this change makes the two consistent; `clip.resize`,
   `clip.truncate`, `clip.split` and `clip.move` do not read or write `speedInTicks`/`speedOutTicks`
   and are unchanged. No command id, description, schema or reversibility row changed
   (`ControlCommandsSnapshot` passed).
7. **The other `sample.*` ids the check lists** (`sample.amplify`, `sample.edit_range`, `sample.fade`,
   `sample.generate`, `sample.normalize`, `sample.reverse`, `sample.spectrogram`, `sample.split_stereo`)
   are not in the file this change touches: they live in `ControlCommandsSample.cpp:196`,
   `ControlCommandsSampleEdit.cpp:161/213/287/322`, `ControlCommandsSampleRange.cpp:277`,
   `ControlCommandsSampleStereo.cpp:233` and `ControlCommandsAudioAnalysis.cpp:196`. They operate on
   the clip's source buffer (or read it, for `sample.spectrogram`) and never read or write
   `ClipEdits::speedInTicks`/`speedOutTicks` — grep for `speedInTicks`/`speedOutTicks` finds only
   `Clip.cpp` (save/load), `SamplePlayHandle.cpp`, `ClipEdits.cpp`/`ClipEdits.h` and `clip.speed`
   itself — so the new refusal cannot affect them, and their registration and reversibility rows are
   untouched (`ControlCommandsSnapshot` passed).
8. **Round 1's send-back — the complexity ratchet — is resolved without weakening the gate.**
   The external check measured `new function over target: lmms::speed … (CCN 12)`; `lizard` on the
   round-1 commit reproduces CCN 12 (`ccn-1.log`). The write block is now `writeSpeedIfChanged`
   (CCN 5) and `lmms::speed` is CCN 8, below both the target and its pre-fix 9; the file has no
   function over CCN 10 (`ccn-1.log`). `tests/complexity-gate.sh --check` passes with the real tool
   (`gate-complexity-1.log`, 29108 functions measured, no REGRESSION line). `kads_submit_extra`
   against base `34b5e30a24` also passes (`extra-2.log`) when run with the same venv first on
   `PATH`: its `bash tests/complexity-gate.sh` resolves `python3` through the inherited `PATH`
   exactly as `feature_check`'s gate log shows (29108 functions), and the run took the same time as
   the direct gate above instead of returning instantly; the direct gate log is the authoritative
   measurement. The baseline file is untouched: only `src/core/ControlCommandsSampleTools.cpp`,
   `tests/src/core/AudioAutomationToolsTest.cpp` and this report differ from the base
   (`git diff --name-only 34b5e30a24..HEAD`), and `git diff --stat tests/complexity-baseline.tsv`
   is empty.

## Other findings

- `src/gui/shell/ShellMenuEntries.cpp:69` computes the Tape Start/Tape Stop length as
  `min(48, length/2)` per ramp, which is why a clip of 49-96 ticks can no longer be given both
  ramps; the refusal says why, but a future change could size the second ramp to the room left.
  Not fixed here: it changes menu behaviour outside the reported defect.
- This box has no `lizard` for the project's `python3`, so `feature_check.py`'s complexity and
  file-length rows silently pass here (the gate prints `lizard is not installed` into
  `build/feature-check/complexity.log`). Not fixed here (gate tooling, not the product); it is why
  round 1's report wrongly said the gates covered the ratchet.
