FIXED

# Cluster new-p9-137: the export format selector must use the item's data, not its position

## What the finding said, and what the code did

`src/gui/modals/ExportProjectDialog.cpp` fills the file-format picker with the encoders this
build can actually encode with, and each item carries its own `ExportFileFormat` in its item
data (`addItem(tr(device.m_description), static_cast<int>(device.m_fileFormat))`, the
constructor at lines 106-110, with `if (!device.isAvailable()) { continue; }`). The encoder
table has two optional entries, OGG (`#ifdef LMMS_HAVE_OGGVORBIS`) and MP3
(`#ifdef LMMS_HAVE_MP3LAME`), in `src/core/ProjectRenderer.cpp:111-145`.

Before this change `onFileFormatChanged(int index)` treated the combo-box **position** as the
format in both places it needed one:

- `src/gui/modals/ExportProjectDialog.cpp:287` - the output extension came from
  `getFileExtensionFromFormat(static_cast<ExportFileFormat>(index))`;
- `src/gui/modals/ExportProjectDialog.cpp:299` - the settings page came from
  `switch (static_cast<ExportFileFormat>(index))`.

Both are wrong as soon as an optional encoder is missing: the formats behind it sit one item
lower, so their position names another format. `exportFormat()` (line 351) already read the
right value (`m_fileFormatComboBox->currentData()`), which is why the dialog's *settings*
(`exportSettings()`) and its *page* could disagree.

Verdict: **REAL**. The bug is reachable on any build without OGG: the picker then holds
`WAV(0), FLAC(1), MP3(2)` where MP3's data is 3, so choosing MP3 showed OGG's page (sampling
rate + bit rate) and derived the `.ogg` extension.

## The fix

`src/gui/modals/ExportProjectDialog.cpp:281-302`: the slot now reads one value,
`const auto format = exportFormat();`, and uses it for both the extension and the page. The
`index` parameter is unused (the signal still supplies it), so the definition names it
`/*index*/`; the header declaration is unchanged.

## Regression test

`tests/src/gui/ExportQualityControlsTest.cpp`, slot
`theFormatPageFollowsTheItemDataNotItsPosition`, helper `verifyEveryFormatPage`, plus the
helpers `formatSettingsLayout`, `pageRows` and `expectedPageRows` in the file's anonymous
namespace.

It drives the real widget: it opens the dialog, finds the file-format form layout and its
combo, and selects **every item in turn**. For each selection it asserts that

1. `dialog.exportFormat()` equals the item's data;
2. the page below the format row is exactly that format's rows, in order
   (`pageRows` reads the label of every row from the layout);
3. the row count is exactly `1 + expected` - so a row left standing by the previous
   selection fails as well.

It then removes one item from the picker - the widget state the constructor produces when a
device is unavailable - preferring an optional encoder that is not last, and selects every
item again. That is the failure path.

**Test matrix**

| Path | What is driven | Where |
| --- | --- | --- |
| normal | every available encoder selected in turn, index == data | `verifyEveryFormatPage` (first call) |
| failure (unavailable optional encoder) | item removed exactly as the constructor skips a device; every remaining item selected | second `verifyEveryFormatPage` call |
| exhaustion | a build with only the two unconditional encoders: the loops cover the items that exist; the comment states that no format behind a droppable one exists there, so the mismatch cannot arise | `theFormatPageFollowsTheItemDataNotItsPosition` |
| reconfiguration | every selection is followed by a different one (the helper starts at `(currentIndex()+1) % count`), so each step re-creates the page and no page can be inherited | `verifyEveryFormatPage` |
| audio thread | not touched: the slot is a GUI signal handler; the diff adds no allocation, lock, wait, log or command | diff of `ExportProjectDialog.cpp` |
| platform | `QComboBox::currentData()` (Qt >= 5.2), `QFormLayout::takeRow`/`itemAt` already used by this file; no Qt-6-only API, no POSIX path assumption in the test | test file |

Determinism: no timing, no sleeps, no threads, no render. The only seam is the widget state
itself - the combo's item data and the current index, through the real
`currentIndexChanged` signal.

**Logs** (folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-137.r1/logs`):

- RED, before any product change: `test-1.log` - `FAIL! ... item 2 carries format 3 but the
  page shows [Sampling rate:, Bit rate:], not [Stereo mode:, Bit rate:]`.
- GREEN with the fix: `test-2.log`.
- Proof cycle 1 (reverse patch): `build-3.log`, `test-3.log`, `build-4.log`, `test-4.log`.
- Final proof cycle with the finished test: `build-6.log`, `test-7.log` (RED),
  `build-7.log`, `test-8.log` (GREEN, `ExportQualityControlsTest` and
  `ExportProjectDialogPresetTest`, 2/2). After a comment-only edit to the test,
  `build-8.log` and `test-9.log` repeat the GREEN run, and `test-10.log` (`ctest -V`)
  prints `PASS : ExportQualityControlsTest::theFormatPageFollowsTheItemDataNotItsPosition()`
  with 8 passed, 0 failed.
- Final exact pair, from the test source as committed: the product patch reversed
  (`REVERT_EXIT=0`), `build-11.log` `BUILD_EXIT=0`, `test-11.log` `TEST_EXIT=8` with the
  slot failing (7 passed, 1 failed); the patch reapplied (`APPLY_EXIT=0`),
  `build-12.log` `BUILD_EXIT=0`, `test-12.log` `TEST_EXIT=0` with the slot passing
  (8 passed, 0 failed) and the sibling dialog test passing (5 passed, 0 failed).

## Commands and exit codes

Builds ran from the worktree root, ctest from `build/tests`. `-j4` everywhere.

| Stage | Command | Exit |
| --- | --- | ---: |
| Test build (no product change) | `cmake --build build --target ExportQualityControlsTest -j4 > .../build-1.log 2>&1; echo EXIT=$?` | 0 |
| RED before the fix | `ctest -R '^ExportQualityControlsTest$' --output-on-failure > .../test-1.log 2>&1; echo EXIT=$?` | 8 |
| Build with the fix | `cmake --build build --target zene ExportQualityControlsTest -j4 > .../build-2.log 2>&1; echo EXIT=$?` | 0 |
| GREEN with the fix | `ctest -R '^ExportQualityControlsTest$' --output-on-failure > .../test-2.log 2>&1; echo EXIT=$?` | 0 |
| Save + reverse the product patch | `git diff -- src/gui/modals/ExportProjectDialog.cpp > .../fix.patch && git apply -R .../fix.patch; echo EXIT=$?` | 0 |
| Build without the fix | `cmake --build build --target zene ExportQualityControlsTest -j4 > .../build-3.log 2>&1; echo EXIT=$?` | 0 |
| RED with the fix reverted | `ctest -R '^ExportQualityControlsTest$' --output-on-failure > .../test-3.log 2>&1; echo EXIT=$?` | 8 |
| Reapply the fix | `git apply .../fix.patch; echo EXIT=$?` | 0 |
| Build with the fix restored | `cmake --build build --target zene ExportQualityControlsTest -j4 > .../build-4.log 2>&1; echo EXIT=$?` | 0 |
| GREEN with the fix restored | `ctest -R '^ExportQualityControlsTest$' --output-on-failure > .../test-4.log 2>&1; echo EXIT=$?` | 0 |
| Build the sibling dialog test | `cmake --build build --target ExportProjectDialogPresetTest -j4 > .../build-5.log 2>&1; echo EXIT=$?` | 0 |
| Regression + sibling dialog test | `ctest -R '^(ExportQualityControlsTest\|ExportProjectDialogPresetTest)$' --output-on-failure > .../test-6.log 2>&1; echo EXIT=$?` | 0 (2/2) |
| Final: rebuild with the finished test (patch still reversed) | `cmake --build build --target zene ExportQualityControlsTest -j4 > .../build-6.log 2>&1; echo BUILD_EXIT=$?` | 0 |
| Final RED | `ctest -R '^ExportQualityControlsTest$' --output-on-failure > .../test-7.log 2>&1; echo TEST_EXIT=$?` | 8 |
| Final: reapply the patch and rebuild | `git apply .../fix.patch; echo EXIT=$?` then `cmake --build build --target zene ExportQualityControlsTest ExportProjectDialogPresetTest -j4 > .../build-7.log 2>&1` | 0, 0 |
| Final GREEN | `ctest -R '^(ExportQualityControlsTest\|ExportProjectDialogPresetTest)$' --output-on-failure > .../test-8.log 2>&1; echo TEST_EXIT=$?` | 0 (2/2) |
| Comment-only test edit: rebuild both dialog tests | `cmake --build build --target zene ExportQualityControlsTest ExportProjectDialogPresetTest -j4 > .../build-8.log 2>&1; echo BUILD_EXIT=$?` | 0 |
| Final GREEN after that edit | `ctest -R '^(ExportQualityControlsTest\|ExportProjectDialogPresetTest)$' --output-on-failure > .../test-9.log 2>&1; echo TEST_EXIT=$?` | 0 (2/2) |
| Final GREEN, verbose (shows the slot itself) | `ctest -R '^ExportQualityControlsTest$' -V > .../test-10.log 2>&1; echo EXIT=$?` | 0 (`PASS : ExportQualityControlsTest::theFormatPageFollowsTheItemDataNotItsPosition()`, 8 passed, 0 failed) |
| Exact pair, patch reversed from the committed fix | `git apply -R .../fix.patch; echo REVERT_EXIT=$?` | 0 |
| Build without the fix | `cmake --build build --target zene ExportQualityControlsTest -j4 > .../build-11.log 2>&1; echo BUILD_EXIT=$?` | 0 |
| RED from the committed test source | `ctest -R '^ExportQualityControlsTest$' -V > .../test-11.log 2>&1; echo TEST_EXIT=$?` | 8 (7 passed, 1 failed) |
| Reapply the fix | `git apply .../fix.patch; echo APPLY_EXIT=$?` | 0 |
| Build with the fix | `cmake --build build --target zene ExportQualityControlsTest ExportProjectDialogPresetTest -j4 > .../build-12.log 2>&1; echo BUILD_EXIT=$?` | 0 |
| GREEN from the committed test source | `ctest -R '^(ExportQualityControlsTest\|ExportProjectDialogPresetTest)$' -V > .../test-12.log 2>&1; echo TEST_EXIT=$?` | 0 (8 passed + 5 passed, 0 failed) |
| GUI harness screenshot | `python3 gui-screenshot.py <build>/zene .../logs/gui-main-window.png > .../gui-screenshot.log 2>&1; echo EXIT=$?` | 0 |

`test-7.log` (with the patch reversed) and `test-8.log` (with it applied) are the pair the
proof manifest cites: the same test binary, one product file different.

## Registration

`tests/upstream-modifications.txt` gains one line for
`src/gui/modals/ExportProjectDialog.cpp` with the change and the test that holds it (the file
already had entries; the gate reads the ledger per path). The test file is under `tests/`,
which the gate allows without an entry; it is an existing file, not a new one. The report is
an `.md`, also allowed. No header changed, so no extra rebuild set was needed; `zene` and both
dialog test targets were rebuilt anyway.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` cannot
run in this lane: its base-listing step checks out the shared baseline worktree, and the
session guard refuses it. Exact output (`gate-1.log`, `EXIT=1`):

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12). Stage explicit paths and commit on your own branch only.
...
File "/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py", line 60, in base_listings
    subprocess.run(["git", "-C", str(tree), "checkout", "-q", "--detach", base], check=True)
subprocess.CalledProcessError: ... returned non-zero exit status 97.
EXIT=1
```

So each gate was run directly on this tree, as the sibling cluster new-p9-136 did. The
complexity gate's tool (`lizard`) is not installed on this box; its message says
`run: pip install lizard`, and the system Python is externally managed. `lizard` 1.26.1 was
installed with `uv` into this run's log folder (`.../logs/pylibs`) and reached through
`PYTHONPATH`; nothing in the repository or the system Python changed.

Final run, `logs/gates-summary-final.txt` (each gate's own log is `gate-final-*.log`):

```
fork-sources                 EXIT=0
all-sources-reproduce        EXIT=0
no-upstream-regression       EXIT=0
check-namespace              EXIT=0
no-tautology                 EXIT=0
doc-figures                  EXIT=0
complexity                   EXIT=0
file-length                  EXIT=0
```

`complexity`: `PASS (check mode: no regressions; baseline not written)`, 28576 functions,
60 already over CCN 10 and all in the baseline; no REGRESSION line names a file of this
change. `file-length`: same verdict. `no-upstream-regression`: "every change to
upstream-inherited code since 01148947ea4d... is declared". Baseline and limits were not
touched.

## GUI evidence

`window.screenshot` through the control socket, on the binary built from this change
(`build-7`): `gui-main-window.png`, 1600x1000, 130297 bytes,
sha256 `e7150a1c4a9cbd49256beeae4234e66ec6edfa43c916a0d3c0281fd106c9485d`. Both the main
window and the active-window capture answered `ok: true` (`gui-screenshot.log`). The dialog
itself has no command that opens it, so the harness captures the window it can reach; the
page behaviour is proven by the test above, not by the image.

## Self-check

1. **The regression test fails with the product change reverted and passes with it.** With
   `fix.patch` reversed and rebuilt: `build-6.log` `BUILD_EXIT=0`, then `test-7.log`
   `TEST_EXIT=8`, the failure being `theFormatPageFollowsTheItemDataNotItsPosition` at
   `ExportQualityControlsTest.cpp(318)` ("item 2 carries format 3 but the page shows
   [Sampling rate:, Bit rate:], not [Stereo mode:, Bit rate:]"). With the patch applied and
   rebuilt: `build-7.log` `BUILD_EXIT=0`, `test-8.log` `TEST_EXIT=0`, 2/2 cases; after the
   comment-only edit, `build-8.log` `BUILD_EXIT=0`, `test-9.log` `TEST_EXIT=0`, and
   `test-10.log` names the slot as `PASS` with 8 passed, 0 failed.
   Finally, from the test source exactly as committed: `test-11.log` `TEST_EXIT=8`
   (slot fails), `test-12.log` `TEST_EXIT=0` (slot passes). The earlier
   cycle (`test-1.log` 8, `test-2.log` 0, `test-3.log` 8, `test-4.log` 0) shows the same.
2. **The test is deterministic.** No clock, sleeps, threads or render. It drives the real
   combo through `setCurrentIndex` and reads the real `QFormLayout`; the unavailable-encoder
   seam is the picker's own state - one item removed from the list the constructor builds.
   The helper starts at the item after the current one, so every selection changes the index
   and emits `currentIndexChanged` exactly once.
3. **The fix is at the cause and complete.** The cause was one value read from the wrong
   place; both uses (extension and page) now read `exportFormat()`, i.e.
   `currentData()`. Callers and siblings checked: `onFileFormatChanged` has one connection
   (`ExportProjectDialog.cpp:250`); `exportFormat()` (lines 352-355) and `exportSettings()` already
   used the item data; `showPresetSettings` selects the format with `findData`
   (line 423) and `currentFormatName()` passes `exportFormat()` to
   `getFileExtensionFromFormat` (line 383). Every other caller of
   `getFileExtensionFromFormat` passes a real enum value (`RenderManager.cpp:279,328`,
   `main.cpp:1574`). The pattern `static_cast<ExportFileFormat>(...)` now appears only on
   `currentData()` and in the test on `itemData()`; the two index casts are gone.
4. **No collateral damage.** No save/load, preset or command code touched; no limit or check
   added; the dialog's settings, presets, channel-mode row and render path are unchanged -
   with every encoder available the item data equals the position, so the page and extension
   are what they were. Both dialog tests pass (`test-8.log`). The dialog's only other value
   source, the destination extension, still selects the format via `findData`.
5. **ALREADY-FIXED / FALSE-POSITIVE: not claimed** - the parenthesised casts were present at
   `ExportProjectDialog.cpp:287,299` on this branch, and the RED runs above show the defect.
6. **The completion check's one FAIL is the gate runner, not a gate.** `submit_check.py`
   reports `FAIL gates (feature_check.py)`; `submit-check-1.log` shows every other row PASS
   and the five asks above answered here. `feature_check.py` aborts in `base_listings` when
   the guard refuses the `git checkout` it uses to build its baseline cache (`gate-1.log`,
   `EXIT=1`, quoted under "Gates"). Its eight underlying gates were therefore run directly on
   this tree; all eight return `EXIT=0` (`gates-summary-final.txt`, `gate-final-*.log`), and no
   gate limit, baseline or cache value was written or edited by this session.

Not asserted by the test, stated rather than hidden: the destination path's *extension* is
private to the dialog (`m_path`, no accessor), so the test proves the page and the selected
format, and the extension follows from the same `format` value by construction. Asserting it
would need either a new accessor (a header change whose reversal cannot compile, which would
weaken the revert proof) or a full render. `RenderManager` consumes `m_path` unchanged.

## Other findings

- `feature_check.py` cannot run in a Bunny lane on this host: its baseline cache step runs
  `git checkout` in a worktree outside the lane and the guard refuses it (exit 97). Recorded
  above; the gates were run individually instead.
- The complexity gate needs `lizard`, which the box does not have; it is installed here only
  into the run's log folder through `PYTHONPATH`.
- `ExportProjectDialog.cpp:241` sets the format picker to `-1` before the signal is
  connected, so no empty selection reaches the slot today; the old code would have indexed
  `fileEncodeDevices[-1]` if one ever did. With this change an empty picker reads as WAV
  (format 0) instead. Not reachable, and unchanged in behaviour for every reachable state -
  noted, not fixed here.
