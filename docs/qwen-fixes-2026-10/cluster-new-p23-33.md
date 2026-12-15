FALSE-POSITIVE

new-p23-33: FALSE-POSITIVE

# Cluster new-p23-33: "track.set_icon cannot remove an icon"

## Verdict

The finding says an empty `icon` is run through `knowsIcon("")`, "which is false", so removal is
refused. In this tree `knowsIcon("")` is **true by construction**: it short-circuits on an empty
name before it ever consults the interface's icon check. An empty icon therefore reaches
`TrackLooks::setIcon`, which removes the entry. Removal is not refused, and it was not refused in
any earlier commit either: the handler that introduced the command (W3 L13, `cb056c3d59`) had no
icon-name check at all, so an empty name went straight to the remover. The refusal the finding
describes has never existed in this history. No product code was changed.

## Evidence (file:line, read this session)

- The premise: `include/TrackLooks.h:58` —
  `bool knowsIcon(const QString& name) const { return name.isEmpty() || !m_iconCheck || m_iconCheck(name); }`.
  The empty-name short-circuit is an inline in the **header**; the `if` in the .cpp only reads as a
  refusal if the header line is not read. That is the finding's error.
- The handler: `src/core/ControlCommandsTrackLooks.cpp:165-184`. It trims the argument (`:170`),
  refuses a name over `MaxIconLength` (`:171-174`), asks `knowsIcon` (`:175-178`), and applies
  `TrackLooks::instance().setIcon(id, after)` (`:181`) with one undo pair (`:182`). An empty `after`
  passes `:175` and is applied.
- The remover: `src/core/TrackLooks.cpp:58-62` — `if (icon.isEmpty()) { m_icons.remove(trackId); }`.
  The removal is the documented meaning of an empty icon: `include/TrackLooks.h:51` ("empty
  removes it").
- The contract, in the command's own published description:
  `src/core/ControlCommandsTrackLooks.cpp:280-284` — "empty removes it. Saved with the project; one
  undo step."
- The interface's icon check cannot override it: `src/gui/WorkspaceMenus.cpp:246` installs
  `shellicons::svg(name)` non-empty, and `knowsIcon` returns before calling it for an empty name.
- Undo: `src/core/ControlReversibilityTableW3Custom.cpp:58-59` records `track.set_icon` as
  `RC::TrueInverse` with the previous icon as the checkpoint.
- History: `git show cb056c3d59:src/core/ControlCommandsTrackLooks.cpp` (the commit that added the
  command) has the same body **without** any `knowsIcon` call, and
  `git show b34f580c14 -- include/TrackLooks.h` shows `knowsIcon` introduced later with the
  `name.isEmpty() ||` short-circuit already in it. `git log -S knowsIcon --
  src/core/ControlCommandsTrackLooks.cpp` lists that one commit only, so the check was never added
  without the empty-name case, and there is no commit in which the reported refusal exists.

## The pinning test (added, so the contract cannot quietly regress)

`tests/src/core/CustomAccessTest.cpp` declares and `tests/src/core/CustomAccessTestParts1.h`
defines `CustomAccessTest::anEmptyIconRemovesTheChosenOne`: it sets `drums` through
`track.set_icon`, clears it with `icon: ""`, checks the reply and `TrackLooks`/`track.overview`,
then walks one `control.undo` (icon back) and one `control.redo` (gone again).

| # | Command (run from the worktree or `build/tests`) | Log | Exit |
| --- | --- | --- | --- |
| 1 | `cmake --build <worktree>/build --target CustomAccessTest -j4` | `logs/build-1.log` | EXIT=0 |
| 2 | `ctest -R CustomAccessTest --output-on-failure` | `logs/test-1.log` | EXIT=0 (1/1 passed) |
| 3 | `./CustomAccessTest anEmptyIconRemovesTheChosenOne` | `logs/test-2.log` | EXIT=0 (`PASS : CustomAccessTest::anEmptyIconRemovesTheChosenOne()`) |
| 4 | `git diff -- src/core/ControlCommandsTrackLooks.cpp > logs/mutation-defect.patch` | - | DIFF_EXIT=0 |
| 5 | mutation: the handler refuses an empty icon (`if (after.isEmpty() || !knowsIcon(after))`) | `logs/mutation-defect.patch` | applied by hand, rebuilt in step 6 |
| 6 | `cmake --build <worktree>/build --target CustomAccessTest -j4` | `logs/build-2.log` | EXIT=0 |
| 7 | `./CustomAccessTest anEmptyIconRemovesTheChosenOne` | `logs/test-3-mutated.log` | **EXIT=1** — `FAIL! : CustomAccessTest::anEmptyIconRemovesTheChosenOne() 'cleared.ok' returned FALSE. (there is no icon called '')` |
| 8 | `git apply -R logs/mutation-defect.patch` | - | REVERT_EXIT=0 (`git diff --stat` then shows only the two test files) |
| 9 | `cmake --build <worktree>/build --target CustomAccessTest -j4` | `logs/build-3.log` | EXIT=0 |
| 10 | `./CustomAccessTest anEmptyIconRemovesTheChosenOne` | `logs/test-4-restored.log` | EXIT=0 (`PASS`) |
| 11 | `ctest -R CustomAccessTest --output-on-failure` | `logs/test-5.log` | EXIT=0 (1/1 passed) |
| 12 | `cmake --build <worktree>/build --target TrackIconsLevelBarTest -j4` | `logs/build-4.log` | EXIT=0 |
| 13 | `ctest -R TrackIconsLevelBarTest --output-on-failure` | `logs/test-6.log` | EXIT=0 (1/1 passed, the header-repaint path that clears an icon) |

Step 4b's `fix.patch` reversal does not apply: there is no product change to reverse. Steps 4-10
are its equivalent in the other direction - the reported defect was put into the product code, the
test failed with the finding's own message (`there is no icon called ''`), and after the product
code was put back exactly as HEAD has it, the test passed.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` →
`logs/feature-check-2.log` (all three changed files in the tree: the two test files and this report),
unfiltered. An earlier run with only the two test files, `logs/feature-check-1.log`, passed the same
eight rows.

```
feature-check kads-new-p23-33 (base 8e48d6bd3, 3 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes):**
  not applicable as stated - the verdict is FALSE-POSITIVE and no product file changed
  (`git diff --stat` lists only `tests/src/core/CustomAccessTest.cpp` and
  `tests/src/core/CustomAccessTestParts1.h`). The equivalent was run instead: with the reported
  defect written into the handler the test fails, EXIT=1, `logs/test-3-mutated.log`; with the
  handler byte-identical to HEAD it passes, EXIT=0, `logs/test-2.log` and `logs/test-4-restored.log`.
- **The test is deterministic (no wall-clock timing, sleeps or races):** it uses no timer and no
  sleep. It drives the real command through `ControlRegistry::instance()->invoke` with
  `ControlRegistry::setReady(true)` done by `initTestCase` (`tests/src/core/CustomAccessTestParts1.h:27-36`),
  sets its own starting icon (`drums`) so it does not depend on what the previous case left, and
  checks undo/redo by reading `TrackLooks::instance().icon()`. Every value is asserted, not timed.
- **The fix is at the cause and complete (every caller and sibling checked):** there is no fix.
  `knowsIcon` is called from one place only (`src/core/ControlCommandsTrackLooks.cpp:175`).
  `TrackLooks::setIcon` has exactly one product caller, that handler (`:181-182`); the interface only
  reads the icon (`src/gui/tracks/TrackLabelButton.cpp:226` through `applyTrackIcon`) and repaints
  the headers when it changes (`src/gui/WorkspaceMenus.cpp:245`); tests call it directly. The sibling
  `track.set_color` clears the same way (`src/core/ControlCommandsTrackLooks.cpp:127-147`, an empty
  colour becomes `std::nullopt` at `:139`), and `track.set_visible` has no removal case. `track.set_icon`'s
  registration text, the header comment and the reversibility row all say "empty removes it", so the
  family is consistent and nothing needs changing.
- **No collateral damage:** no product, schema or data file changed; project save/load
  (`src/core/TrackLooks.cpp:83-110`) is untouched, so old projects and saved data load exactly as
  before. The existing cases that guard this area still pass: `CustomAccessTest` as a whole
  (`logs/test-5.log`, EXIT=0) and `TrackIconsLevelBarTest` (`logs/test-6.log`, EXIT=0), the latter
  including "a chosen icon ... clearing puts it back".
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** `include/TrackLooks.h:58` accepts an empty name,
  `src/core/TrackLooks.cpp:60` removes on an empty name, and
  `src/core/ControlCommandsTrackLooks.cpp:175-181` hands the empty name through. The contract is
  `src/core/ControlCommandsTrackLooks.cpp:280-284` and `include/TrackLooks.h:51`.
- **Sibling commands in the command files you changed:** I changed no command file, so the check
  lists no sibling set. For completeness the other commands registered in
  `ControlCommandsTrackLooks.cpp` are `track.overview`, `track.set_color`, `track.set_visible` and
  `mixer.cpu_load` (`:265-299`); none of them shares the icon path, and `track.set_color` already
  treats an empty value as "clear".
- **Realtime:** no product code changed, so nothing new runs on the audio thread. The new test is
  not audio-path code.

## Other findings

- `track.set_icon` records an undo step and calls `Engine::getSong()->setModified()` even when the
  icon it sets is the one the track already has (`src/core/ControlCommandsTrackLooks.cpp:180-183`);
  clearing an icon that is already absent does the same. That is a separate behaviour from this
  finding (it is about a no-op edit, not about removal being refused) and is not fixed here.
