FIXED

# Cluster new-p16-79: A groove can move a note before tick zero

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-79`
Branch: `bugs/qwen-new-p16-79`. Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-79.r1/logs`.

## Decision: REAL

The finding is real, and it reproduces with the exact input it names: a valid groove with slot 0
timing `-1`, a note at tick 0, no random timing at full strength. The note lands on tick **-1**.

The chain, as it stood before the fix:

- `src/core/GrooveTemplate.cpp:192-197` (`targetTickFor`): slot 0 of a 48/12 template at `pos` 0 is
  `clampedTick(grid 0 + step.timing -1)` = **-1**. A negative target is what a valid groove may ask
  for; `setStep` accepts `-1` because it is strictly inside half a 12-tick slot
  (`src/core/GrooveTemplate.cpp:155-175`).
- `src/core/GrooveTemplate.cpp:477-480` (`applyGroove`): `moved = clampedTick(pos + lround(amount *
  (target - pos)))` = `clampedTick(0 + lround(1.0 * -1))` = **-1**. `clampedTick`
  (`src/core/GrooveTemplate.cpp:58-65`) clamps to `INT32_MIN..INT32_MAX`, **not** to 0, so `moved`
  stays -1.
- The pre-fix `jitteredTick` (`src/core/GrooveTemplate.cpp:426-437`, early return on line 429) read
  `if (randomTicks <= 0) { return moved; }` and returned -1 straight back. The random path below it
  did floor its result (`jittered < 0 ? 0 : jittered`), so the two paths disagreed.

The intended contract is stated in the function's own comment (`GrooveTemplate.cpp:419-421`):
"never before tick 0 (a position the engine cannot represent is clamped rather than produced,
exactly as quantizeNotes does)". The sibling operation keeps it on **both** of its paths:
`NoteTransform.cpp:340-341`, `moved = std::max(0, moved + jitterFor(...))` - and `jitterFor`
returns 0 when there is no jitter, so the non-random path is floored there too. The groove's
non-random path was the one place the floor was missing.

Reached from the control command `groove.apply` (`src/core/ControlCommandsGrooveEdit.cpp:251`
calls `applyGroove`). Not a render-path function; see the audio-thread answer in Self-check.

## The change

`src/core/GrooveTemplate.cpp:433` - the floor now holds on both paths:

```cpp
if (randomTicks <= 0) { return moved < 0 ? 0 : moved; }
```

and the doc comment (`:419-424`) now says `randomTicks` 0 leaves `moved` where it is *apart from
that same floor*. No other product line changes. The random path is untouched: for `moved >= 0` the
new expression is identity, and for `randomTicks > 0` nothing at all changed.

## Siblings and callers checked

- `jitteredTick` has exactly one caller, `applyGroove` (`src/core/GrooveTemplate.cpp:491-492`).
  `applyGroove` has exactly one product caller, the `groove.apply` handler
  (`src/core/ControlCommandsGrooveEdit.cpp:251`); everything else is tests. No signature, header or
  command contract changed, so no other target needs rebuilding beyond the ones below.
- The sibling random path (`GrooveTemplate.cpp:434-440`) already floored its result and is left
  alone; its `moved + offset` sum is in `long long` and was fixed for the end-of-timeline wrap in
  cluster new-p21-179, which this change does not touch.
- The other operation that moves notes, `quantizeNotes` (`NoteTransform.cpp:325-352`), already
  floors both its paths; it is the pattern this fix copies and is not edited.
- `jitteredVolume` (`GrooveTemplate.cpp:443-453`) is a velocity, not a tick; no floor applies.
- `extractGroove` writes template steps, never note positions; untouched.
- No control command was added or changed, so the ControlCommandsSnapshot canary and the
  reversibility table are unchanged. `groove.apply`'s single undo step is still recorded by the same
  unchanged handler code.

## Tests

New private slot `aGrooveCannotCarryANoteBeforeTickZero` in the existing file
`tests/src/core/GrooveTemplateTest.cpp:509` (the area's own test file). It asserts, on the
in-memory arithmetic the function is:

1. `targetTickFor(0)` is -1, so the case really is the one the finding names.
2. Full strength, no random timing: the take stays `{0@100}` and `applyGroove` reports 0 changed.
3. Half strength: still `{0@100}` and 0 changed (`lround(-0.5)` is -1, so the floor cannot sit on
   the strength alone).
4. A note inside the timeline at tick 12 with slot 1 at -1 still makes its whole one-tick move to 11
   and reports 1 changed: the floor is a floor, not a cap on the travel.
5. The random path stays floored: for fixed seeds 1..32 a note at tick 0 never lands before 0.

Determinism: no clock, sleep, thread, random device or file. Inputs are the constants 0, 12, -1,
strength 1.0f / 0.5f and the fixed seed range 1..32.

## Commands and results

All run from the worktree root unless the command says otherwise; logs in the folder above.

| step | command | EXIT | log |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target GrooveTemplateTest -j4` | 0 | `build-2-red.log` |
| RED test | `cd build/tests && ctest -R GrooveTemplateTest --output-on-failure` | **8** | `test-2-red.log` |
| GREEN build | `cmake --build build --target zene GrooveTemplateTest ControlGrooveCommandsTest -j4` | 0 | `build-3-green.log` |
| GREEN test family | `cd build/tests && ctest -R 'GrooveTemplateTest\|ControlGrooveCommandsTest' --output-on-failure` | **0** | `test-3-green.log` |
| GREEN direct | `cd build/tests && ./GrooveTemplateTest` | 0 | `test-4-green-direct.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-1-feature-check.txt` |

RED, verbatim from `test-2-red.log`:

```
FAIL!  : GrooveTemplateTest::aGrooveCannotCarryANoteBeforeTickZero() 'takeOf(timed.vector()) == (QVector<NoteAt>{{0, 100}})' returned FALSE. ([-1@100])
Totals: 22 passed, 1 failed, 0 skipped, 0 blacklisted, 3ms
```

`[-1@100]` is the note at tick 0 sitting on tick -1: the finding, reproduced.

GREEN, verbatim from `test-4-green-direct.log`:

```
PASS   : GrooveTemplateTest::aGrooveCannotCarryANoteBeforeTickZero()
Totals: 23 passed, 0 failed, 0 skipped, 0 blacklisted, 4ms
```

### 4b - the test catches the bug (fix reverted, then restored)

From the transcript in `step4b-codes.txt`, product files only (`src/core/GrooveTemplate.cpp`) in
`fix.patch`:

| command | EXIT |
| --- | --- |
| `git diff -- src/core/GrooveTemplate.cpp > .../logs/fix.patch` | 0 |
| `git apply -R .../logs/fix.patch` | 0 |
| `cmake --build build --target GrooveTemplateTest -j4` (`build-4-revert.log`) | 0 |
| `cd build/tests && ctest -R GrooveTemplateTest --output-on-failure` (`test-5-revert-red.log`) | **8** |
| `git apply .../logs/fix.patch` | 0 |
| `cmake --build build --target GrooveTemplateTest -j4` (`build-5-reapply.log`) | 0 |
| `cd build/tests && ctest -R GrooveTemplateTest --output-on-failure` (`test-6-reapply-green.log`) | **0** |

Reverted run, verbatim (`test-5-revert-red.log`):

```
FAIL!  : GrooveTemplateTest::aGrooveCannotCarryANoteBeforeTickZero() 'takeOf(timed.vector()) == (QVector<NoteAt>{{0, 100}})' returned FALSE. ([-1@100])
Totals: 22 passed, 1 failed, 0 skipped, 0 blacklisted, 1ms
```

Reapplied run (`test-6-reapply-green.log`): `1/1 Test #120: GrooveTemplateTest ... Passed`,
`100% tests passed out of 1`, EXIT 0.

### Family

`cd build/tests && ctest -R Groove --output-on-failure` (`test-7-family.log`, then
`test-8-family.log`):

- First attempt was EXIT 8 with `Test #591: GrooveMenuTest ... ***Not Run`: that binary had never
  been built in this build tree (`Could not find executable .../build/tests/GrooveMenuTest`), not a
  test failure. `cmake --build build --target GrooveMenuTest -j4` (`build-6-menu.log`, EXIT 0), then
  the rerun:

```
1/4 Test #120: GrooveTemplateTest ...............   Passed
2/4 Test #121: ControlGrooveCommandsTest ........   Passed
3/4 Test #591: GrooveMenuTest ...................   Passed
4/4 Test #967: ControlGrooveCommands ............   Passed
100% tests passed out of 4
EXIT=0
```

`ControlGrooveCommands` is the end-to-end socket test of the same command surface, so the fix also
holds through `groove.apply` over the wire.

### Gates

`gate-1-feature-check.txt`, EXIT 0:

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

`src/core/GrooveTemplate.cpp` and `include/GrooveTemplate.h` are registered in
`tests/fork-sources.txt`, and `tests/src/core/GrooveTemplateTest.cpp` with them, so no
`tests/upstream-modifications.txt` entry is involved and no list file changed.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `ctest -R GrooveTemplateTest` EXIT **8**, failure `... returned FALSE. ([-1@100])` in
  `test-5-revert-red.log`. Restored: EXIT **0**, `1/1 Passed` in `test-6-reapply-green.log`.
  Before the fix was ever written, the same test failed the same way (`test-2-red.log`, EXIT 8) on
  the untouched product code.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses).** No clock, sleep, thread, timer or random device. It calls the pure function
  `applyGroove` on an in-memory `NoteTable` with the literal inputs 0, 12, -1, 1.0f, 0.5f and the
  fixed seed range 1..32; `NoteRandom::rollUnit` is a pure hash of seed, key, slot, length and salt,
  so the random-path loop is reproducible rather than sampled.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent.** The cause is the missing floor on `jitteredTick`'s early return; the fix
  puts it there (`GrooveTemplate.cpp:433`), and the doc contract it violated
  (`GrooveTemplate.cpp:419-425`) is now true of both paths. One caller (`applyGroove`, `:491`), one
  product caller of that (`ControlCommandsGrooveEdit.cpp:251`); neither signature nor behaviour
  outside a negative travel changed. Siblings listed above: the random path already floored,
  `quantizeNotes` already floors both paths (`NoteTransform.cpp:340`), `jitteredVolume` is a
  velocity, `extractGroove` moves nothing.
- **No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers that legitimately exceed it.** No load, save or XML path is
  touched (`GrooveTemplate::loadXml`/`saveXml`, `Note::setPos`, the note reader are unedited), and
  `applyGroove` runs from the command only - a project is never re-grooved on load. The fix adds no
  bound on strength, slot width, template length or travel: the case that must still move fully
  (a note inside the timeline) is asserted in the test and moves its whole step. The one behaviour
  that changes is exactly the reported one: a position before tick 0 is no longer produced. A note
  that a pre-fix project already saved at tick -1 keeps that tick on load; applying a groove to it
  now lifts it to 0 instead of moving it further negative, which is what the random path already
  did and what the function documents.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** Not applicable - the verdict is FIXED, and the un-fixed early return is
  quoted above from the pre-fix file (`groove.apply` produced `[-1@100]` in `test-2-red.log`).
- **Nothing added runs on the audio thread (allocates, frees, locks, waits, I/O, signals)?** Yes.
  `jitteredTick` is a file-static pure function; its only caller `applyGroove` is reached only from
  the `groove.apply` handler on the control thread, never from a play handle, mixer channel or
  render loop. The added code is one comparison and one conditional. No allocation, lock, log or
  I/O.
- **Undo stays one honest step; no control command added?** Yes. `grooveApply`'s undo recording
  (`ControlCommandsGrooveEdit.cpp:250-251`) is not edited; the command table, its reversibility
  class and the ControlCommandsSnapshot are untouched.
- **Registration and gates pass?** `gate-1-feature-check.txt` is `RESULT: PASS`, EXIT 0, with no
  new complexity or file-length item.
- **Qt 5.15 / MSVC / macOS portability?** Yes. No Qt API, no platform macro, no `std::filesystem`;
  only `tick_t` comparison and a conditional expression already used three lines below.
- **Was any test weakened or skipped?** No. One existing test file gained a slot; no `QSKIP`,
  `QEXPECT_FAIL`, assertion change or deletion anywhere.

## Other findings

None in the code I touched. Two environment notes for the next run, not defects: `GrooveMenuTest`
(#591) is registered but its binary is not built by `--target zene`, so a `ctest -R Groove` on a
fresh tree reports it as `Not Run` until that target is built; and the `ctest` wrapper refuses to
run outside `<lane>/build/tests`, which matches AGENTS.md.
