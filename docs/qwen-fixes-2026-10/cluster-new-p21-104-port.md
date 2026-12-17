FIXED

Title: Port: ControlScaleSupport::scaleContextState can throw std::out_of_range when ctx.root is outside 0..11

## Verdict: REAL (fixed)

`scaleContextState()` indexed `scaleRootNames().at(ctx.root)` with the raw
context root (pre-fix `src/core/ControlScaleSupport.cpp:247`). The context is
mutable process state exposed by reference (`include/ControlScaleShared.h:74`,
`scaleContext()`), and one writer took its root from stored project data with
no range check: `scale.from_detected_key` wrote `key.tonicPitchClass()`
straight into the context (`src/core/ControlCommandsScale.cpp`, pre-fix
line 263; the empty/-1 cases were checked, nothing else). A project file whose
`<detected-key pitch-class="99" ...>` survives `ProjectKey::loadSettings`
(which accepts any parseable integer, `src/core/ProjectKey.cpp:104-106,125`)
therefore put the context root at 99, and the next `scaleContextState()` call
indexed past the twelve names.

Note on the symptom wording: on this machine's Qt 6.12.0 `QList::at` is
`noexcept` with "i must be a valid index" as its precondition, so the
out-of-range index is undefined behaviour rather than a thrown
`std::out_of_range`. Observed RED evidence (`test-1.log` lines 37 and
245-246): SIGSEGV inside `lmms::control::scaleContextState()` called from the
new test. Either way the unchecked index is the defect.

## Fix (at the cause, in the shared vocabulary)

- `src/core/ControlScaleSupport.cpp:125` — new `normalizedScaleRoot(int)`:
  `((root % 12) + 12) % 12`, declared in `include/ControlScaleShared.h:94`.
  A root is a pitch class; `scalePitchClasses()` (`ControlScaleSupport.cpp:115-123`)
  already treated it modulo twelve, so this is the same arithmetic at the
  publish/index point. Identity for 0..11, so valid behaviour is unchanged.
- `src/core/ControlScaleSupport.cpp:251-257` — `scaleContextState()` normalizes
  the context root once and uses it for `root`, `root_name` and the pitch
  classes: it can no longer index out of range whatever the context holds.
- `src/core/ControlScaleSupport.cpp:268` — `resolveScale()` normalizes the
  context root it starts from, so every `ResolvedScale` it returns already
  carries a root in 0..11 (contract documented at
  `include/ControlScaleShared.h:133-136`).

Siblings checked and kept consistent (each published `root`/`root_name` from a
resolved or context root through the same unchecked `.at()`):

- `src/core/ControlCommandsScale.cpp:122-124` (scale.list) and `:138-140`
  (scale.get_state): `resolved_root` / `resolved_root_name` now normalized.
- `src/core/ControlCommandsScaleEdit.cpp:123-125` (scale.snap_notes): same.
- `src/core/ControlCommandsNoteStep.cpp:172-173` (note.step scale block): same.
- The other `scaleRootNames()` uses are safe as-is and unchanged:
  the bounded loop at `ControlCommandsScale.cpp:116-120`, the index loop in
  `readScaleRoot` (`ControlScaleSupport.cpp:205-213`), and
  `ControlCommandsNoteMoves.cpp` uses `.value()` (no indexing).

Writers (so a corrupt root is not recorded or replayed either):

- `src/core/ControlCommandsScale.cpp:267-273` — `scale.from_detected_key`
  refuses a stored pitch class outside 0..11 with a typed `InvalidArgs`
  failure (the same rule `readScaleRoot` applies to a named root), leaving
  the context untouched, instead of writing it into the context.
- `src/core/ControlCommandsScale.cpp:176-177` — `contextTransaction`
  normalizes the recorded previous/requested pair, so the undo step and its
  published pair are always key indices.
- `src/core/ControlCommandsScale.cpp:215,218,242,277` — the three writers
  capture `previousRoot` (and rootSet's fallback root) normalized.

No new control commands. No audio-thread code is touched (all of this is
control-surface state on the command thread; the helper is integer
arithmetic, no allocation/lock/log added). Undo stays the one recorded
ACTION step per writer; normalization is the identity on every valid pair.

## Collateral damage check

- Valid roots 0..11: normalization is the identity; existing tests
  (`theScaleContextIsReversibleAndSnapRefusesWithoutOne`,
  `theDetectedKeyVerbAdvertisesAnInverseThatRestoresTheContext`, vocabulary
  tests) still pass unchanged.
- Project loading/saving: `ProjectKey` is not changed at all, so old projects
  load and re-save exactly as before, including a malformed pitch-class
  (it still loads; only `scale.from_detected_key` now refuses it typed
  instead of crashing — previously that path crashed, so no legitimate
  caller loses behaviour).
- The only new refusal hits values that are not pitch classes (outside
  0..11); wire roots were already refused in that range by `readScaleRoot`.
- Sibling scale commands: `scale.list`/`scale.get_state` (normalized at
  ControlCommandsScale.cpp:122-124,138-140), `scale.root_set`/`scale.set`
  (validated/normalized previous root and transaction,
  ControlCommandsScale.cpp:176-177,215,218,242) and `scale.from_detected_key`
  (typed refusal + normalized previous root, :267-273,277) are made consistent
  by the fix; `scale.snap_notes` publishes its root normalized
  (ControlCommandsScaleEdit.cpp:123-125). `scale.custom` only returns the
  stored custom-scale map (ControlCommandsNoteHarmony.cpp:192) and
  `scale.define` validates each degree to 0..11 and never publishes a root
  name (:163-190) — neither indexes `scaleRootNames()`, so neither is
  affected. `scale.detect` builds its own candidates for roots 0..11 and
  publishes names via `.value(root)` on a bounded index
  (ControlCommandsNoteMoves.cpp:179-194) — unaffected.

## Regression tests

Added to `tests/src/core/ControlNoteScaleVerbsTest.cpp`:

- `:1302 scaleContextStateToleratesARootOutsideTheKeyRange` — sets the context
  root directly to 99, -1 and 12 (the seam is the public mutable
  `scaleContext()`), then calls `scaleContextState()` and `scale.get_state`
  and asserts root/root_name/mask/resolved_root for the normalized pitch
  classes 3/D#, 11/B, 0/C.
- `:1330 fromDetectedKeyRefusesAPitchClassOutsideTheKeyRange` — stores a
  project key with pitch-class 99 via `ProjectKey::set`, runs
  `scale.from_detected_key`, asserts typed `InvalidArgs` and an unchanged
  context (root 4, scale Minor).

Deterministic: no timing, sleeps or races; values are injected directly.

## Commands and EXIT codes (all logs in the run log folder)

- RED build: `cmake --build build --target ControlNoteScaleVerbsTest -j4`
  (build-2.log) EXIT=0. (build-1.log EXIT=2 was a first-draft test compile
  error — `QStringLiteral` on variables — fixed to `QString::fromLatin1`.)
- RED test: `ctest -R '^ControlNoteScaleVerbsTest$' --output-on-failure`
  from build/tests (test-1.log) EXIT=8 — SIGSEGV in `scaleContextState()`
  from the new test, as quoted above.
- GREEN build: `cmake --build build --target zene ControlNoteScaleVerbsTest -j4`
  (build-3.log) EXIT=0.
- GREEN test: `ctest -R '^ControlNoteScaleVerbsTest$' --output-on-failure`
  (test-2.log) EXIT=0; direct run of the two new cases
  `./ControlNoteScaleVerbsTest scaleContextStateToleratesARootOutsideTheKeyRange fromDetectedKeyRefusesAPitchClassOutsideTheKeyRange`
  (test-3.log) EXIT=0, both PASS by name.
- Proof the test catches the bug (procedure 4b):
  `git diff -- <5 product files> > .../logs/fix.patch && git apply -R .../logs/fix.patch` EXIT=0;
  rebuild (build-4.log) EXIT=0;
  `ctest -R '^ControlNoteScaleVerbsTest$' --output-on-failure` (test-4.log) EXIT=8 (fails without the fix);
  `git apply .../logs/fix.patch` EXIT=0;
  rebuild `zene ControlNoteScaleVerbsTest` (build-5.log) EXIT=0;
  same ctest (test-5.log) EXIT=0 (passes with the fix).
- Related families: `cmake --build build --target ImportDetectionTest -j4`
  (build-7.log) EXIT=0; `ctest -R '^(ControlNoteStep|ImportDetectionTest)$' --output-on-failure`
  (test-6.log) EXIT=0. (build-6.log EXIT=2 was a wrong-target invocation:
  `ControlNoteStep` is a ctest script test over the `zene` binary, which
  build-5.log had just built.)
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  (feature-1.log) EXIT=0 — all 8 items PASS, RESULT: PASS.
- Completion check: see Self-check below; runs saved as submit-*.log in the
  log folder (the last one is the post-commit RESULT: PASS).

## Self-check

- The regression test FAILS with the product change reverted and PASSES with
  it: reverted run EXIT=8 (test-4.log, crash in scaleContextState), applied
  run EXIT=0 (test-5.log); first RED EXIT=8 (test-1.log) vs GREEN EXIT=0
  (test-2.log, test-3.log PASS lines for both new cases).
- Deterministic, no wall-clock timing/sleeps/races: the seam is direct
  injection — `control::scaleContext().root = {99,-1,12}` and
  `ProjectKey::set(..., 99, ...)` — then synchronous calls.
- Fix at the cause and complete: the cause was the unchecked context root at
  the publish/index point; fixed in the shared vocabulary
  (ControlScaleSupport.cpp:125,251,268) with `resolveScale` guaranteeing
  0..11. Every sibling `.at(root)` publish site was checked and normalized
  (ControlCommandsScale.cpp:122-124,138-140; ControlCommandsScaleEdit.cpp:123-125;
  ControlCommandsNoteStep.cpp:172-173), the safe `.value()`/bounded-loop sites
  were verified unchanged, and all three context writers plus the recorded
  undo pair were normalized/refused consistently
  (ControlCommandsScale.cpp:176-177,215,218,242,267-273,277). Other direct
  readers of `scaleContext().root` (NoteMelody/NoteTools via
  `scalePitchClasses`, NoteEditorToolbar comparison, BrowserMedia songKey)
  do only modulo-safe arithmetic or comparison — no indexing — so they stay
  consistent without changes.
- No collateral damage: normalization is identity on 0..11; ProjectKey
  load/save untouched so old projects load exactly as before; the one new
  refusal only triggers on pitch classes outside 0..11, which previously
  reached the crash and which no legitimate caller produces (wire roots in
  that range were already refused by readScaleRoot).
- Sibling commands in the changed command files, each checked:
  `scale.list` and `scale.get_state` publish normalized
  resolved_root/root_name (ControlCommandsScale.cpp:122-124,138-140);
  `scale.root_set` and `scale.set` capture and record normalized previous
  roots (ControlCommandsScale.cpp:176-177,215,218,242);
  `scale.from_detected_key` refuses out-of-range stored pitch classes typed
  and records a normalized previous root (:267-273,277);
  `scale.snap_notes` publishes normalized root/root_name
  (ControlCommandsScaleEdit.cpp:123-125). `scale.custom` (returns the stored
  map, ControlCommandsNoteHarmony.cpp:192) and `scale.define` (validates
  degrees 0..11, publishes no root name, :163-190) never index
  `scaleRootNames()` — not affected. `scale.detect` iterates roots 0..11 and
  uses `.value(root)` (ControlCommandsNoteMoves.cpp:179-194) — not affected.
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable — verdict is
  FIXED, with the pre-fix unchecked index at ControlScaleSupport.cpp:247
  (pre-fix numbering) and the RED crash stack in test-1.log as evidence it
  was real on this branch.

## Other findings

- `ProjectKey` itself still stores any parseable pitch-class integer
  (`src/core/ProjectKey.cpp:104-106,125`), so a malformed project can carry
  e.g. 99 into other consumers: `detectProjectKeyJson` publishes it raw
  (`ControlDetectSupport.cpp:145`) and `LoopImportWarp::applyKey` only
  guards `< 0` (`LoopImportWarp.cpp:68`) before modulo arithmetic. Neither
  indexes an array with it (checked — no crash found there), so it was left
  unchanged here to keep old-project loading byte-identical; a future
  consumer of `tonicPitchClass()` must range-check or normalize first.
