FALSE-POSITIVE

# Cluster new-p9-404: the documented `bars` suffix is "passed through unparsed"

**Verdict: FALSE-POSITIVE.** `samplerange::frameFromText` does pass the untouched text to
`barsFrom()` (`src/gui/SampleRangeFields.cpp:256-259`), but the suffix is not left unparsed: it is
taken off one layer down, by `musicaltime::unitOf` (`src/core/MusicalTime.cpp:185`), before the
number is read. The reported interaction works. Typing `2 bars` into a range field accepts and
applies bar 2, and the pass-through is load-bearing: the finding's own fix ("strip the suffix before
calling `barsFrom`") makes `1.5 bars` - a form an existing regression test pins - stop parsing.

## Where the finding points, and where the suffix is actually read

* The reported branch: `src/gui/SampleRangeFields.cpp:256-259` detects the `bars`/`bar` word with
  `endsWith` and calls `barsFrom(body, ...)` with `body` unchanged.
* `barsFrom` (`src/gui/SampleRangeFields.cpp:188-204`) calls `musicaltime::positionFromText` for a
  position (`:193`) and `musicaltime::lengthFromText` for a length (`:198`) - both with the text as
  given.
* `musicaltime::spanFrom` (`src/core/MusicalTime.cpp:273-286`) trims the text and calls
  `unitOf(&text, as)` (`:180-190`), whose documented job is exactly this:
  "The unit `text` is written in (its suffix taken off): a suffix names it" (`:180-181`).
  Line `:185` is `if (stripSuffix(text, barWords())) { return Unit::Bars; }`, and `barWords()`
  (`:162-167`) holds `bars`, `bar` (translated and literal). `stripSuffix` is `:149-160`.
* A **length** (`base == 0`) then takes `decimalBarsFrom` (`src/core/MusicalTime.cpp:280-282`,
  `:201-208`): a decimal number of bars. A **position** (`base == 1`) falls through to
  `barsBeatsFrom` (`:250-270`): bar, beat, sixteenth.
* So `"2 bars"` reaches the music parser as `"2"` plus the unit decision, not as an unparsed word.

The suffix is also the only way to write a decimal bar length. `"1.5 bars"` means one and a half
bars (288 ticks at 192 a bar); the bare `"1.5"` is bar 1 beat 5, which is not a beat in 4/4
(`barsBeatsFrom`'s beat bound at `src/core/MusicalTime.cpp:259`) and is rejected. Both readings are
already pinned independently of the GUI at `tests/src/core/RecordingPassTest.cpp:323-325`:
`!positionFromText("1.5")`, `lengthFromText("2") == 384`, `lengthFromText("1.5 bars") == 288`.
Stripping the word in `frameFromText`, as the finding asks, therefore does not "complete" the parse -
it removes the information that selected the decimal-bars reading.

## Contract evidence

* `include/SampleRangeFields.h:69-70`: typed text is "`1:02.500` or `62.5 s` as a time, `3.2.1` as
  bars|beats, `2756 smp` as frames - a suffix names its unit".
* `src/gui/SampleEditorDialog.cpp:196-198` (the Units tooltip the user sees): "A typed suffix
  (`s`, `smp`, `bars`) overrides it."
* The suffix contract is pinned in the existing suite at
  `tests/src/gui/SampleEditorDialogTest.cpp:369`:
  `QVERIFY(samplerange::frameFromText(QStringLiteral("1.5 bars"), ctx, Unit::BarsBeats, &frame, true, 0));`
  expecting `288` ticks' worth of frames at `:370`.

## Reproduction evidence: the reported interaction works on the branch as it stands

I wrote a temporary probe in the existing area file (the exact source is saved as
`logs/probe.patch`), built it, and ran it against **untouched product code**:

* Unit level, `Context{44100, 0}`: `"2 bars"` reads as bar 2 (the frames of tick 192, 75600 at this
  song's tempo); `"2 bar"` (singular) reads the same; `"1.5 bars"` as a length reads as 1.5 bars;
  `musicaltime::lengthFromText("1.5 bars")` is `288` ticks while `lengthFromText("1.5")` is refused -
  the direct proof that the word is meaningful, not noise.
* Widget level: a `SampleFrameField` (the range field class) typed `2 bars` with Enter holds
  `75600` frames as a position and `151200` as a length.
* Real user path: a `SampleEditorDialog` on a three-second source, range `0..132300`, unit Time,
  typed `2 bars` into the accessible field "Range start"; `view()->from()` becomes `75600`. It is
  accepted and applied, not "rejected or left as an intermediate value".

The probe run passed, exit 0 (`logs/probe-3.log`, `PASS : SampleEditorDialogTest::barSuffixProbe()`),
and the full suite passed with it in place (`logs/test-probe-full-1.log`). It was then reverted:
`logs/probe.patch` reversed cleanly and `git status` was empty. No test is committed for this
verdict, because a test of behaviour that is already correct cannot fail without a fix.

For transparency: my first probe run (`logs/probe-1.log`) failed on **my own** expected value - I
expected `2 bars` to be two bars of song time (151200) when bar 2 starts one bar in (75600). The
observed value was already correct; the probe was corrected (`logs/probe-3.log`). No product code
was involved in that correction.

## The finding's own fix breaks the existing contract

I applied exactly the proposed change - `if (stripWord(&body, barWords)) { return barsFrom(...); }`
in place of the `endsWith` test, `logs/proposed-fix.patch` - rebuilt `zene` and
`SampleEditorDialogTest`, and ran the suite:

```
FAIL!  : SampleEditorDialogTest::hugeTypedTimesAreRejected() 'samplerange::frameFromText(QStringLiteral("1.5 bars"), ctx, Unit::BarsBeats, &frame, true, 0)' returned FALSE. ()
   Loc: [../../tests/src/gui/SampleEditorDialogTest.cpp(369)]
0% tests passed, 1 tests failed out of 1
```

Exit 8 (`logs/test-proposed-fix-1.log`). With the patch reversed and rebuilt, the same suite passes,
exit 0 (`logs/test-restored-1.log`). A change that makes an existing pinning test fail is not the fix
for this finding.

## Commands and exit codes

All paths below are relative to the worktree; logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-404.r1/logs`.

| Step | Exact command | Exit |
| --- | --- | ---: |
| Probe patch saved, test file temporarily extended | `git diff -- tests/src/gui/SampleEditorDialogTest.cpp > <logs>/probe.patch` | 0 |
| Probe build (worktree cwd) | `cmake --build build --target SampleEditorDialogTest -- -j4 > <logs>/build-3-probe.log 2>&1` | 0 |
| Probe run (cwd `build/tests`) | `./SampleEditorDialogTest barSuffixProbe -v1 > <logs>/probe-3.log 2>&1; echo EXIT=$?` | 0 (`PASS`) |
| Full suite with the probe present (cwd `build/tests`) | `ctest -R SampleEditorDialogTest --output-on-failure > <logs>/test-probe-full-1.log 2>&1; echo EXIT=$?` | 0 (1/1) |
| Probe reverted | `git apply -R <logs>/probe.patch; echo REVERT_EXIT=$?` | 0, `git status --porcelain` empty |
| Rebuild the reverted tree | `cmake --build build --target SampleEditorDialogTest -- -j4 > <logs>/build-4-clean.log 2>&1` | 0 |
| Clean baseline suite (cwd `build/tests`) | `ctest -R SampleEditorDialogTest --output-on-failure > <logs>/test-clean-1.log 2>&1; echo EXIT=$?` | 0 (1/1) |
| Finding's fix applied, patch saved | `git diff -- src/gui/SampleRangeFields.cpp > <logs>/proposed-fix.patch` | 0 |
| Build with the finding's fix | `cmake --build build --target zene SampleEditorDialogTest -- -j4 > <logs>/build-5-proposed-fix.log 2>&1` | 0 |
| Suite with the finding's fix (cwd `build/tests`) | `ctest -R SampleEditorDialogTest --output-on-failure > <logs>/test-proposed-fix-1.log 2>&1; echo EXIT=$?` | **8** (fails at `SampleEditorDialogTest.cpp:369`) |
| Finding's fix reversed | `git apply -R <logs>/proposed-fix.patch; echo REVERT_EXIT=$?` | 0, `git status --porcelain` empty |
| Rebuild restored tree | `cmake --build build --target zene SampleEditorDialogTest -- -j4 > <logs>/build-6-restored.log 2>&1` | 0 |
| Restored suite (cwd `build/tests`) | `ctest -R SampleEditorDialogTest --output-on-failure > <logs>/test-restored-1.log 2>&1; echo EXIT=$?` | 0 (1/1) |
| Gates (clean tree, before the report) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gate-feature-check-1.log 2>&1; echo EXIT=$?` | 0, all 8 rows PASS |
| Gates (final file set: report present, pre-commit) | same command, `> <logs>/gate-feature-check-2.log 2>&1; echo EXIT=$?` | 0, all 8 rows PASS |

## Scope of the change

Product code: **none**. Test code: **none** (the probe was temporary and reverted; its source is in
`logs/probe.patch`). The commit holds this report only, so there is no `src/gui` change to screenshot,
no save/load, undo, control-command, registration or audio-thread surface touched. `tests/fork-sources.txt`
and `tests/upstream-modifications.txt` are unchanged because no product or test file changes.

## Self-check

* **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  There is no product change to revert: the finding's defect does not exist. The direction is the
  other way round and is measured. The probe of the reported interaction **passes on the branch code**
  (`logs/probe-3.log`, exit 0; full suite `logs/test-probe-full-1.log`, exit 0). The finding's own
  proposed product change **fails** the existing pinning test (`logs/test-proposed-fix-1.log`,
  exit 8, `SampleEditorDialogTest.cpp:369`), and restoring the branch code passes again
  (`logs/test-restored-1.log`, exit 0). I did not commit a test that passes without a fix.
* **The test is deterministic: no wall-clock timing, sleeps or races.** The probe used a fixed
  `Context{Rate = 44100, origin = 0}`, a synthetic three-second `SampleFrame` buffer, and
  `QTest::keyClicks`/`keyClick` into the real widgets; exposure waits are
  `QTest::qWaitForWindowExposed`, the same seam the existing file uses. No clock, no sleep, no
  thread, no I/O (`logs/probe.patch`).
* **The fix is at the cause and complete: every caller and sibling checked.** No fix was needed. Both
  paths into `barsFrom` were exercised (position `length=false`, length `length=true`), the sibling
  sample and seconds suffixes were left alone, and the shared layer they all reach
  (`musicaltime::spanFrom`/`unitOf`) is the one that reads the word for every typed musical text -
  the item list (`src/gui/ItemListPanel.cpp:108`) and the take lanes
  (`src/gui/TakeLanesPanel.cpp:78`) call the same `positionFromText`. The reported
  branch is consistent with that layering, not a stub.
* **No collateral damage.** No product file is touched, so projects, saves, undo, control commands
  and the audio thread are exactly as before. The experiment above shows what the finding's change
  would have cost: `1.5 bars` lengths would stop parsing and a shipped regression would go red.
* **FALSE-POSITIVE evidence (code and contract).** `src/gui/SampleRangeFields.cpp:256-259` passes the
  text to `barsFrom`; `src/core/MusicalTime.cpp:185` strips `bars`/`bar` (`:162-167`, `:150-160`) and
  selects `Unit::Bars`; `:280-282` makes that a decimal bar count for a length. Contract:
  `include/SampleRangeFields.h:69-70` and the Units tooltip at `src/gui/SampleEditorDialog.cpp:196-198`.
  Observed: `logs/probe-3.log` exit 0, including the real dialog's "Range start" moving to 75600 for
  `2 bars`, and the existing pin at `tests/src/gui/SampleEditorDialogTest.cpp:369`.
* **Sibling commands.** The pre-submit check lists the command groups because the branch's diff
  against the fix base carries the train's earlier work. This commit adds only this report; no
  command file or registry is touched, so no sibling command can differ.

## Other findings

* The bar word list in `src/gui/SampleRangeFields.cpp:253` is hard-coded English, while
  `musicaltime::barWords()` (`src/core/MusicalTime.cpp:164`) also accepts the translated words. Under
  a translated UI the override still happens one layer down (the field's own unit decides only when
  no suffix is present), so this is a cosmetic inconsistency, not a defect. I did not change it: it
  is outside this finding and unobservable in behaviour.
* `clef_tier` was `new:needs_context`; the context needed was the layer below `barsFrom`, which is
  what this report documents.
