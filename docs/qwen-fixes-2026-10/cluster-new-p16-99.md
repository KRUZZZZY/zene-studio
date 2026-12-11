FIXED

# Cluster new-p16-99: an LCD float's update() cast values it cannot show

`update()` converted the model's float value to `int` for the fractional display, and
`LcdWidget::setValue(float)` converted it again, without checking finiteness or range: NaN, an
infinity or a value past 2^31 reached an undefined conversion and the field painted its result
(`-2147483648` on x86-64). Both now check first and paint the no-number text the rest of the
interface uses; every value an `int` can hold - `INT_MIN` (-2^31) included - renders exactly as
before, and a malformed project drives the fallback in the real window (round 2, below).

## Verdict: REAL

- **The cast is unchecked.** `LcdFloatSpinBox::update()` computed the fractional display with
  `static_cast<int>(value)` and converted the rounded product to `int` without looking at the value
  (`src/gui/widgets/LcdFloatSpinBox.cpp:138-167`, pre-fix line 142 for the cast). The same value then
  went to `m_wholeDisplay.setValue(value)`, whose float overload cast it a second time
  (`src/gui/widgets/LcdWidget.cpp:119`, pre-fix `:92`).
- **A model can hold such a value.** `FloatModel` stores what `AutomatableModel::fittedValue()` returns,
  and that clamps with `std::clamp(value, m_minValue, m_maxValue)` (`src/core/AutomatableModel.cpp:637-650`).
  `std::clamp` passes NaN through (both comparisons with NaN are false), which the suite already records
  as a fact: "fittedValue() does not clamp NaN, so a malformed project or a NaN controller output can
  leave the numerator model holding NaN" (`tests/src/core/TapTempoTest.cpp:94-95`).
- **It is reached in the product path, not just in theory.** With the product fix reverted and only the
  test in place, the field painted `-2147483648` for a NaN model - the result of x86-64's `cvttss2si`
  on NaN, i.e. exactly the undefined conversion (`r1 test-2-red.log`, `r2 test-5-whole-fix-reverted.log`).
  Round 2 drives the same path in the shipped binary: a project whose first keymap carries
  `base_freq="nan"` reaches the Microtuner window's BASE NOTE FREQ field as NaN and it paints `---`
  (`gui/microtuner-no-number-base-note-freq.png`).
- **The safe fallback already exists in this UI.** The unset value of an LCD number is the text `---`
  (`src/gui/instrument/InstrumentMidiIOView.cpp:66,111`,
  `src/gui/modals/ControllerConnectionDialog.cpp:149,155`); the fix uses the same text.

## Fix (at the cause)

- `src/gui/widgets/LcdWidget.cpp:103-110` **`canShowAsInteger()`** is the one definition of "an int cast
  of this float is defined": finite, `INT_MIN <= value < 2^31` (`:109`). The low end is **inclusive**
  because `-2^31` is exactly `INT_MIN`; the high end is not, because `2^31` is not an `int`
  (round 2 fixed the earlier strict `>` that wrongly hid `-2147483648.0f`). Declared at
  `include/LcdWidget.h:56`.
- `src/gui/widgets/LcdWidget.cpp:112-117` **`setValueUnavailable()`** paints the no-number text
  (`:50`); declared at `include/LcdWidget.h:59`.
- `src/gui/widgets/LcdWidget.cpp:119-143` **`setValue(float)`** asks `canShowAsInteger()` before its cast
  and paints `---` when the answer is no. The int entry point (`:83-101`) and the `(-1, 0)` "-0" branch
  are untouched, so every showable value renders exactly as before.
- `src/gui/widgets/LcdFloatSpinBox.cpp:138-167` **`update()`** validates the model's value and the
  fraction's digit count before its own casts; on failure both halves call `setValueUnavailable()` and
  the function returns. The scale is `static_cast<int>(fastPow10f(digits))` for a checked `digits`, so the
  `10^digits` float-to-int conversion that `fastPow10f()` returns into an `int` cannot run past 9 digits
  either.
- `include/LcdWidget.h:61-67`: `displayTextForTest()` is the `LMMS_TESTING`-only seam the regression
  reads (committed first, `ff7284a3bc`, so a revert of the fix keeps it); it is compiled out of a build
  without tests and changes no behaviour.

## Round 2: what the send-back named and what changed

The round-2 commit is `484aad55fb` (on top of round 1's `ff7284a3bc`, `6229d9cb09`,
`d5ffff05c0` and `742e59a489`); the round-1 report's fix is unchanged by it.

| Send-back | Change | Proof |
| --- | --- | --- |
| `canShowAsInteger()` excluded `-2147483648.0f`, which is representable | `value >= -limit` (`src/gui/widgets/LcdWidget.cpp:109`); the header comment states the inclusive low end (`include/LcdWidget.h:52-55`) | `lcdFloatShowsTheLowestRepresentableInteger` (`tests/src/gui/KnobKeyboardTest.cpp:720`): `-2^31` -> "-2147483648" whole / "000" fraction; the next float below and `2^31` -> "---"; both entry points |
| The GUI screenshot showed the ordinary 440.000 value, not the fallback | the harness now saves a project, sets the first keymap's `base_freq` to `nan`, opens it in the binary and screenshots the Microtuner | `gui/microtuner-no-number-base-note-freq.png`: BASE NOTE FREQ paints `---.---`; the same window on the unmodified project paints `440.000` (`gui/microtuner-base-note-freq.png`) |
| The untracked `Testing/` directory was left in the worktree | nothing to remove now: `git status --porcelain` prints nothing and `Testing/` does not exist in the worktree (round 2, first command) | `git status --porcelain` empty; `ls -d Testing` -> no such file |
| The proof log directory was read-only during review | round 2's log folder and files are made writable for everyone (`chmod 777` the folder, `chmod -R a+rwX` it; files end `-rw-rw-rw-`). If the review sandbox mounts the folder read-only regardless, that is outside this worktree's control - the commands are all in the table below, so nothing depends on writing there | `ls -ld` shows `drwxrwxrwx`; `stat -c '%A'` on the logs and PNGs shows `-rw-rw-rw-` |

The GUI path the fallback is driven through is the finding's own "when": a malformed project.
`Keymap::loadSettings` reads `base_freq` with `QString::toDouble` and never checks it
(`src/core/Keymap.cpp:155`), `MicrotunerConfig::updateKeymapForm()` pushes it into `m_baseFreqModel`
(`src/gui/MicrotunerConfig.cpp:321`), `fittedValue()`'s `std::clamp` passes NaN through
(`src/core/AutomatableModel.cpp:639`), and `update()` draws it. The ordinary capture is taken the same
way from the unmodified project, so the pair isolates the value.

## Test matrix

| Path | Test | Result |
| --- | --- | --- |
| Normal path: whole + fraction | `lcdFloatShowsWholeAndFractionalParts` (12.375 -> "12"/"375"; -0.5 -> "-0"/"500") | pass before and after (the contract is unchanged) |
| **Boundary: the lowest representable int** | `lcdFloatShowsTheLowestRepresentableInteger` (-2^31 -> "-2147483648"/"000"; `nextafter(-2^31,-inf)` -> "---"; 2^31 -> "---"; back to -2^31; the `LcdWidget` float entry point agrees) | RED `EXIT=8` -> GREEN `EXIT=0` (`test-1-red.log`, `test-2-green.log`, `test-6-boundary-reverted.log`) |
| Failure: non-finite | `lcdFloatShowsNoNumberInsteadOfCastingUnrepresentableValues` (NaN, +/-inf) | RED `EXIT=8` -> GREEN `EXIT=0` |
| Failure: past the int range | same test (1e10, -1e10, 2^31) | RED `EXIT=8` -> GREEN `EXIT=0` |
| Failure at the field's own float entry point | `lcdFieldRefusesToCastAFloatItCannotShow` (NaN, +/-inf, +/-1e12; 2.5 -> "2", -3.5 -> "-3", int 42 -> "42") | RED `EXIT=8` -> GREEN `EXIT=0` |
| Reconfiguration: model replaced after NaN | `lcdFloatFollowsAModelThatChanges` (NaN model -> "---", then a 3.75 model -> "3"/"750", model not written back) | RED `EXIT=8` -> GREEN `EXIT=0` |
| Exhaustion / other LCD users | `LcdSpinBox` (int), `MixerChannelView`'s channel number, `MicrotunerScaleFileTest`, `AccessibilityWalkTest`, `MixerModesTest`, `SfzPlayerTest`, `MainWindowTest` | 6/6 pass (`test-3-family.log`) |
| Audio thread | no audio-path file touched; `update()` is a GUI slot reached from model signals | not applicable |
| Platform/build | Qt 6 offscreen, `zene` + the GUI test targets rebuilt from the changed header | `EXIT=0` (`build-2-green.log`, `build-5-restored.log`) |
| Real GUI entry point, fallback | `project.open` of a `.mmp` whose first keymap is `base_freq="nan"`, then `window.toggle {editor: microtuner}` and `window.screenshot` | `EXIT=0`; `gui/microtuner-no-number-base-note-freq.png` shows `---.---` |
| Real GUI entry point, ordinary value | the same window on the saved, unmodified project | `EXIT=0`; `gui/microtuner-base-note-freq.png` shows `440.000` |

## Commands and EXIT codes

Round 1 logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-99.r1/logs`.
Round 2 logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-99.r2/logs` (all names below are
from that folder unless they say `r1`).

### Round 1 (the fix and its first proof)

| # | Command (from the worktree unless noted) | EXIT | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target KnobKeyboardTest -j4` (baseline) | 0 | `r1 build-1-baseline.log` |
| 2 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` (baseline) | 0 | `r1 test-1-baseline.log` |
| 3 | `cmake --build build --target KnobKeyboardTest -j4` (tests, no fix) | 0 | `r1 build-2-red.log` |
| 4 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` (**RED**) | **8** | `r1 test-2-red.log`: `the whole field shows '-2147483648' for nan Hz`, 3 failed |
| 5 | `git diff -- src/gui/widgets/LcdFloatSpinBox.cpp src/gui/widgets/LcdWidget.cpp include/LcdWidget.h > .../logs/fix.patch` | 0 | `r1 fix.patch` |
| 6 | `git apply -R .../logs/fix.patch` then rebuild and rerun (**RED**) | 0, 0, **8** | `r1 build-4-mutant.log`, `r1 test-6-mutant-red.log` |
| 7 | `git apply .../logs/fix.patch` then rebuild and rerun (**GREEN**) | 0, 0, 0 | `r1 build-5-restored.log`, `r1 test-7-restored-green.log` |
| 8 | `cmake --build build --target zene KnobKeyboardTest MicrotunerScaleFileTest AccessibilityWalkTest MixerModesTest SfzPlayerTest MainWindowTest -j4` | 0 | `r1 build-3-green.log` |
| 9 | `cd build/tests && ctest -R '^(KnobKeyboardTest\|MicrotunerScaleFileTest\|AccessibilityWalkTest\|MixerModesTest\|SfzPlayerTest\|MainWindowTest)$' --output-on-failure` | 0 (6/6) | `r1 test-4-family.log` |
| 10 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `r1 gate-1.log`, `r1 gate-2-after-commit.log`, `r1 gate-3-final.log` |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-99` | 0 | `r1 submit-4-final.log` |

### Round 2 (the boundary fix, its control, and the GUI fallback proof)

| # | Command (from the worktree unless noted) | EXIT | log |
| --- | --- | --- | --- |
| 12 | `git status --porcelain` (first command of the round: no `Testing/`, clean tree) | 0 | tool output: empty |
| 13 | `cmake --build build --target KnobKeyboardTest -j4` (test added, boundary still strict) | 0 | `build-1-red.log` |
| 14 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` (**RED**) | **8** | `test-1-red.log`: `Actual "---"`, `Expected "-2147483648"` at `KnobKeyboardTest.cpp(733)`, `Totals: 43 passed, 1 failed` |
| 15 | `cmake --build build --target zene KnobKeyboardTest -j4` (boundary fixed) | 0 | `build-2-green.log` |
| 16 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` (**GREEN**) | 0 | `test-2-green.log` |
| 17 | `cd build/tests && ctest -R '^(KnobKeyboardTest\|MicrotunerScaleFileTest\|AccessibilityWalkTest\|MixerModesTest\|SfzPlayerTest\|MainWindowTest)$' --output-on-failure` | 0 (6/6) | `test-3-family.log` |
| 18 | `cd build/tests && ./KnobKeyboardTest lcdFloatShowsTheLowestRepresentableInteger lcdFloatShowsNoNumberInsteadOfCastingUnrepresentableValues lcdFieldRefusesToCastAFloatItCannotShow` | 0 | `test-4-green-named.log` (5 passed, 0 failed) |
| 19 | `git diff 6229d9cb09~1 6229d9cb09 -- include/LcdWidget.h src/gui/widgets/LcdWidget.cpp src/gui/widgets/LcdFloatSpinBox.cpp > .../fix-r1.patch`; `git diff -- include/LcdWidget.h src/gui/widgets/LcdWidget.cpp > .../fix-r2-boundary.patch` | 0; 0 | `fix-r1.patch` (107 lines), `fix-r2-boundary.patch` (35 lines) |
| 20 | `git apply -R .../fix-r2-boundary.patch` and `git apply -R .../fix-r1.patch` (whole fix reverted, test kept) | 0; 0 | tool output |
| 21 | `cmake --build build --target zene KnobKeyboardTest -j4` then ctest (**RED**) | 0, **8** | `build-3-whole-fix-reverted.log`, `test-5-whole-fix-reverted.log`: 4 failed |
| 22 | `git apply .../fix-r1.patch` (fix back, boundary delta still reverted) | 0 | tool output |
| 23 | `cmake --build build --target zene KnobKeyboardTest -j4` then ctest (**RED: only the boundary case**) | 0, **8** | `build-4-boundary-reverted.log`, `test-6-boundary-reverted.log`: `Totals: 43 passed, 1 failed` |
| 24 | `git apply .../fix-r2-boundary.patch` (restored) | 0 | tool output |
| 25 | `cmake --build build --target zene KnobKeyboardTest -j4` then ctest (**GREEN**) | 0, 0 | `build-5-restored.log`, `test-7-restored-green.log`; `./KnobKeyboardTest lcdFloatShowsTheLowestRepresentableInteger` exit 0 |
| 26 | `QT_QPA_PLATFORM=offscreen python3 <logs>/lcd-gui-evidence.py <worktree> build/zene <logs>/gui` (saves a project, sets `base_freq="nan"`, `project.open`, `window.toggle {editor: microtuner}`, `window.screenshot {window: active}`, twice) | 0 | `gui-1-harness.log`: 9/9 checks; PNGs in `gui/` |
| 27 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before the commit) | 0 | `gate-1.log` (all 8 rows PASS) |
| 28 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-99` | 0 | `submit-1.log` (every row PASS) |
| 29 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (after the commit, `484aad55fb`) | 0 | `gate-2-after-commit.log` (all 8 rows PASS) |

## The GUI captures

| Image | sha256 | Shows |
| --- | --- | --- |
| `gui/microtuner-no-number-base-note-freq.png` | `dcd3fb3d163dbadf6a07bfa65f627163df50e72aa10eab10e061a3b992e0f28c` | the real Microtuner window after `project.open` of the malformed project: BASE NOTE FREQ paints `---.---`, BASE N. still 69 |
| `gui/microtuner-base-note-freq.png` | `6a64a1216cb1d96464dbc1b8e95363b377a7a4a3cd6e523b93a7c18f8b9e9b38` | the same window on the saved, unmodified project: BASE NOTE FREQ paints `440.000` |

## Gates (row by row, from `gate-1.log`)

`fork-sources` 0, `all-sources-reproduce` 0, `no-upstream-regression` 0, `check-namespace` 0,
`no-tautology` 0, `doc-figures` 0, `complexity` no new item in my files, `file-length` no new item in my
files, `RESULT: PASS`, unpiped `EXIT=0`.

## Registration

- `tests/upstream-modifications.txt`: three lines from round 1 for `include/LcdWidget.h`,
  `src/gui/widgets/LcdWidget.cpp` and `src/gui/widgets/LcdFloatSpinBox.cpp`, plus two round-2 lines for
  the INT_MIN-inclusive range with the same reasons. The file ends with a newline.
- No new product file, so `tests/fork-sources.txt` is unchanged. `tests/src/gui/KnobKeyboardTest.cpp` is
  an existing test file and `tests/**` is allowed by gate 6.
- The header changed, so every target that includes it was rebuilt: `zene` plus the GUI test binaries
  (rows 15, 17, 25).

## Files committed

- `include/LcdWidget.h`
- `src/gui/widgets/LcdWidget.cpp`
- `src/gui/widgets/LcdFloatSpinBox.cpp`
- `tests/src/gui/KnobKeyboardTest.cpp`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p16-99.md` (this report)

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Two controls, both run in round 2. (a) The whole fix reverted (`git apply -R` of `fix-r2-boundary.patch`
  and `fix-r1.patch`, both `EXIT=0`), rebuilt (`EXIT=0`) and the focused ctest exited **8** with all four
  cases failing, three of them on `'-2147483648'` (`test-5-whole-fix-reverted.log`). (b) Only the round-2
  boundary delta reverted, rebuilt (`EXIT=0`), and exactly one case failed -
  `lcdFloatShowsTheLowestRepresentableInteger`, `Actual "---"` vs `Expected "-2147483648"`
  (`test-6-boundary-reverted.log`) - so the new assertion, not another test, is what holds the boundary.
  Restored (`git apply`, `EXIT=0`), rebuilt (`build-5-restored.log`, `EXIT=0`) and the same ctest exited
  **0** (`test-7-restored-green.log`); the named case alone exits 0 too. Before the boundary fix existed
  the same suite was already RED for it (`test-1-red.log`, `EXIT=8`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is the model itself:
  each case calls `FloatModel::setValue()` with an exact float (NaN, +/-inf, 1e10, 2^31, `-2^31`,
  `std::nextafter(-2^31,-inf)`, 12.375, -0.5) and reads the painted text through `displayTextForTest()`.
  No timer, no `QTest::qWait`, no event-loop wait, no file or network input; the fields are found by
  their digit counts, not by child order. The GUI captures use the control socket's bounded requests and
  inject the value through the project file, not through timing.
- **The fix is at the cause and complete.** The cast happened twice: in `update()`
  (`LcdFloatSpinBox.cpp:142` pre-fix) and in `LcdWidget::setValue(float)` (`:92` pre-fix); both are
  guarded by the same predicate, so no undefined cast survives on either path, and the predicate's domain
  is exactly the int range now (`src/gui/widgets/LcdWidget.cpp:109`): `INT_MIN` included, `2^31` and the
  float below `INT_MIN` excluded. Callers and siblings checked: `setValue(float)`'s only product caller is
  `LcdFloatSpinBox::update()` (`:163`); the other `LcdWidget` users pass ints (`LcdSpinBox`,
  `MixerChannelView.cpp:117`), and `LcdWidget::setValue(int)` is untouched. `LcdFloatSpinBox`'s only
  product host is `MicrotunerConfig.cpp:178`. The accessible value text (`AccessibleWidgets.cpp:305-309`)
  reads the model, not the painted text.
- **No collateral damage.** The diff is display-only: no serialization, model, undo, command or
  audio-path change, so old projects load and render exactly as before. Every value an int can hold
  renders the same text as before - the "-0" whole part for a negative fraction and the `INT_MIN` whole
  part are asserted explicitly (`lcdFloatShowsWholeAndFractionalParts`,
  `lcdFloatShowsTheLowestRepresentableInteger`), and the whole `KnobKeyboardTest` binary (44 cases) plus
  the five neighbouring GUI binaries pass (`test-3-family.log`). The only newly rejected input is a value
  whose cast was undefined (NaN, +/-inf, |value| >= 2^31) and a field built with more than 9 fraction
  digits, whose scale `fastPow10f()` could not return into an int at all.
- **ALREADY-FIXED / FALSE-POSITIVE?** No: the verdict is FIXED, and the defect reproduces on the
  unmodified product code (`-2147483648` painted for NaN, rows 4, 21 and 23).

## Other findings

- `lcdText()` (`src/gui/AccessibleWidgets.cpp:305-309`) reports the model's value as
  `QString::number(value, 'f', digits)`, so a NaN model still reads "nan" to a screen reader while the
  field now paints `---`. Not changed here: it is a different display path from the int cast this
  finding names, and changing it would alter what assistive technology hears beyond the bug.
- `MicrotunerConfig::loadKeymapFromFile` sets `m_baseFreqModel` from the .kbm line with
  `line.toDouble()` and no finiteness check (`src/gui/MicrotunerConfig.cpp:599`); `Keymap::loadSettings`
  does the same from the project (`src/core/Keymap.cpp:155`). The widget now shows `---` for such a
  value instead of garbage, but the model itself still holds it - out of scope for this finding.
