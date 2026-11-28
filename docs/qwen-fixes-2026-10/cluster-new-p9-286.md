ALREADY-FIXED

# Cluster new-p9-286 — the mixer-channel LCD context menu and a null track view

Verdict: **ALREADY-FIXED** on `bugs/qwen-new-p9-286`. The reported null dereference is guarded at the cause
and covered by a regression test that I showed RED and GREEN in this session. No product code changed, so this
commit adds only this report.

## Evidence

The finding says the constructor permits `tv == nullptr` (`include/MixerChannelLcdSpinBox.h:41-43`, default
argument `TrackView * tv = nullptr`) while `contextMenuEvent()` dereferences it.

At HEAD the dereference is guarded (`src/gui/widgets/MixerChannelLcdSpinBox.cpp:70-79`):

```cpp
	if (m_tv)
	{
		if (QMenu *mixerMenu = m_tv->createMixerMenu(
			tr("Assign to:"), tr("New Mixer Channel")))
		{
			contextMenu->addMenu(mixerMenu);

			contextMenu->addSeparator();
		}
	}
	addDefaultActions(contextMenu);
	contextMenu->exec(QCursor::pos());
```

- The guard came in `ade51b0c80` (2026-10-11, "Fix null TrackView in mixer LCD menu (cluster new-p10-254)").
  `git blame -L 70,78 -- src/gui/widgets/MixerChannelLcdSpinBox.cpp` attributes those lines to it.
- It is on this branch: `git merge-base --is-ancestor ade51b0c80 HEAD` -> **EXIT 0**.
- No later commit touched the file: `git log --oneline ade51b0c80..HEAD -- src/gui/widgets/MixerChannelLcdSpinBox.cpp`
  printed nothing.
- The same defect was already accepted as FIXED under cluster `new-p10-254`
  (`docs/qwen-fixes-2026-10/cluster-new-p10-254.md`, same SIGSEGV proof). This finding is a re-report of it
  (`reported_times: 2`).
- The defect was real before the guard, not a false alarm: `TrackView::createMixerMenu` is virtual
  (`include/TrackView.h:125`), so a null `m_tv` call dispatches through a vptr read from address 0. My RED run
  below shows exactly that: `Received signal 11 (SIGSEGV), code SEGV_MAPERR ... accessing address
  0x0000000000000000` inside `MixerChannelLcdSpinBox::contextMenuEvent+205` (`mov 0x0(%r13),%rax`).
- The null state is also reachable in use, not only through the default argument: `SampleTrackView::~SampleTrackView()`
  calls `m_window->setSampleTrackView(nullptr)` (`src/gui/tracks/SampleTrackView.cpp:145-149`) and
  `InstrumentTrackWindow::setInstrumentTrackView` forwards the view into the spin box
  (`src/gui/instrument/InstrumentTrackWindow.cpp:334-335`).

## Test matrix

| Path | Behaviour at HEAD | Cover |
|---|---|---|
| normal, live `TrackView` | `m_tv` non-null, `createMixerMenu` runs exactly as before; the guard is a pure wrapper and the inner block is the pre-fix code byte for byte (`git show ade51b0c80` re-indents only) | all four real construction sites pass a view: `InstrumentTrackView.cpp:87`, `SampleTrackView.cpp:76`, `InstrumentTrackWindow.cpp:207`, `SampleTrackWindow.cpp:139` |
| failure, null view | context menu opens with the default actions only; no dispatch through a null pointer | `MixerModesTest::aMixerChannelContextMenuWorksWithoutTrackView` (`tests/src/gui/MixerModesTest.cpp:173-190`), RED/GREEN below |
| exhaustion | not applicable: no queue, pool, limit or allocation on this path | — |
| reconfiguration | `setTrackView(nullptr)` after a live view lands on the same guarded branch; `setTrackView` has one caller (`InstrumentTrackWindow.cpp:335`) | `src/gui/widgets/MixerChannelLcdSpinBox.cpp:40-43` |
| audio thread | GUI widget only; nothing here runs on the audio thread; the guard adds no call, allocation, lock, wait or log — it removes one call | `contextMenuEvent` is only reached from `QContextMenuEvent` |
| platforms | `QContextMenuEvent`, `QMenu`, `QTimer` exist in Qt 5.15 and Qt 6; no POSIX-only code; the test already runs offscreen (`tests/CMakeLists.txt:4214`) | ctest row 503 |

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-286.r1/logs`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| build at HEAD | `cmake --build build --target zene MixerModesTest -j4` | 0 (`BUILD_EXIT=0`) | `01-build-head.log` |
| test at HEAD | `cd build/tests && ctest -R '^MixerModesTest$' --output-on-failure` | 0 (`CTEST_EXIT=0`, `1/1 Passed`) | `02-test-head.log` |
| save the product fix as a patch | `git show ade51b0c80 -- src/gui/widgets/MixerChannelLcdSpinBox.cpp > $LOGS/fix.patch` (1060 bytes; `git apply -R --check` EXIT 0) | 0 | `03-reverse-guard.log` |
| revert the fix (RED state) | `git apply -R $LOGS/fix.patch` | 0 (`APPLY_REVERSE_EXIT=0`; the source then held the unguarded `m_tv->createMixerMenu(...)`) | `03-reverse-guard.log` |
| rebuild | `cmake --build build --target zene MixerModesTest -j4` | 0 (`BUILD_RED_EXIT=0`) | `04-build-red.log` |
| run without the fix | `cd build/tests && ctest -R '^MixerModesTest$' --output-on-failure` | **8** (`CTEST_RED_EXIT=8`; `1/1 Test #503 ... ***Exception: SegFault`; `Received signal 11 (SIGSEGV) ... accessing address 0x0000000000000000` in `MixerChannelLcdSpinBox::contextMenuEvent+205`, during `aMixerChannelContextMenuWorksWithoutTrackView`) | `05-test-red.log` |
| restore the fix | `git apply $LOGS/fix.patch` (`git diff --stat` and `git status --porcelain` both empty afterwards) | 0 (`APPLY_FORWARD_EXIT=0`) | `06-restore-guard.log` |
| rebuild | `cmake --build build --target zene MixerModesTest -j4` | 0 (`BUILD_GREEN_EXIT=0`) | `07-build-green.log` |
| run with the fix | `cd build/tests && ctest -R '^MixerModesTest$' --output-on-failure` | 0 (`CTEST_GREEN_EXIT=0`, `1/1 Passed`) | `08-test-green.log` |

`fix.patch` is the accepted product hunk from `ade51b0c80` rather than a `git diff` of my own work, because my
work has no product change: HEAD already contains the fix, and the patch is exactly what I reverted and
re-applied.

## Gates (step 5)

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> **EXIT 1** before any
row ran (`09-feature-check.log`), for a reason outside this change: the script computes the base ratchet
listings with `git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...`, the lane git guard
refuses `checkout --detach` (`bunny-guard: ... is not allowed in a Bunny lane`, exit 97), and the cache it
would read (`gate-baselines/23cd3568d9....json`) does not exist and cannot be created:
`~/.local/share/zene-bunny-fix` is mounted read-only (`findmnt`: `btrfs ro,...`; `touch` there returns
`Read-only file system`). No systemd in this container, so `kads-feature-baselines.timer` cannot warm it.

Each row was therefore run directly, exactly as the gate runs it:

| Row | Command | EXIT | Log |
|---|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `12-gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `13-gate-all-sources.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `14-gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `15-gate-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `16-gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `17-gate-doc-figures.log` |
| file-length | `bash tests/file-length-gate.sh --check` | 0 (`PASS ... no regressions`) | `11-file-length-base.log` |
| complexity | `bash tests/complexity-gate.sh --check` | **2** (`lizard is not installed`) | `10-complexity-base.log` |

The full table also comes from an **unmodified copy** of the same script, relocated next to a private baseline
cache seeded from the base commit with the gate's own `key`/`REG` functions (`18-private-baseline.log`,
`BASELINE_EXIT=0`; base `23cd3568d9a36b46186ada831ed4f536e29749f2`, and both ratchet listings are empty on
that base: complexity because `lizard` is absent, file-length because it reports no regression):

```
$ python3 $LOGS/gate-local/feature_check.py <worktree>; echo EXIT=$?
feature-check kads-new-p9-286 (base 23cd3568d, 1 changed files; ...)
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

(pre-commit run in `19-feature-check-local.log` says `0 changed files`; the re-run after this report was
committed says `1 changed files` and the same rows, `20-feature-check-local-after-commit.log`). The shared
baseline cache was not fabricated: two of the eight rows are ratchets, and a wrong baseline would hide a real
regression for every lane at this base.

## Proof manifest

`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-286.r1/logs/proof.json` — unit `new-p9-286`, the worktree
above, the branch tip that holds this report (the product code it names is unchanged from the state I tested).

One artifact, a `regression-test`, because the checker's own rule is "code-reference-or-test":

- file `tests/src/gui/MixerModesTest.cpp`, test `aMixerChannelContextMenuWorksWithoutTrackView`;
- `red_command` = revert `fix.patch`, rebuild, `ctest -R '^MixerModesTest$'`; `red_exit` **8** (SIGSEGV);
- `green_command` = re-apply `fix.patch`, rebuild, the same ctest; `green_exit` **0**.

The code line the verdict rests on is `src/gui/widgets/MixerChannelLcdSpinBox.cpp:70-79` (Evidence above).
`schemas/proof.json` and its checker are not reachable from this sandbox (`~/.config/kads/zene` holds only
`state/`; `~/.local/share/zene-bunny-fix` has no `schemas/`), so no `code-reference` artifact was added with
guessed field names; the regression test above pins the same line and is the artifact kind the checker message
accepts.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes, both
  ways in this session: `git apply -R fix.patch` + rebuild -> `CTEST_RED_EXIT=8` with
  `***Exception: SegFault` at `MixerChannelLcdSpinBox::contextMenuEvent+205` (`05-test-red.log`); re-apply +
  rebuild -> `CTEST_GREEN_EXIT=0`, `1/1 Passed` (`08-test-green.log`). At the untouched HEAD the same test also
  passed (`02-test-head.log`, `CTEST_EXIT=0`).
- **The test is deterministic.** No sleeps and no wall-clock: the test builds a `MixerChannelLcdSpinBox` with the
  default null view, arms `QTimer::singleShot(0, ...)`, then sends a `QContextMenuEvent` with
  `QApplication::sendEvent`. `contextMenuEvent` calls `contextMenu->exec()`, and the zero-timer fires on the first
  iteration of that nested event loop, closes the menu, and the oracle checks that a `QMenu` child existed. The
  only injected value is the event itself; offscreen is set by ctest (`tests/CMakeLists.txt:4214`).
- **The fix is at the cause and complete: every caller and sibling checked.** The guard sits at the single
  dereference (`MixerChannelLcdSpinBox.cpp:70`); the only other member that touches `m_tv` is `setTrackView`
  (`:40-43`), whose one caller is `InstrumentTrackWindow.cpp:335`; `mouseDoubleClickEvent` and `enterValue` never
  read `m_tv`. All four construction sites pass a real view (`InstrumentTrackView.cpp:87`, `SampleTrackView.cpp:76`,
  `InstrumentTrackWindow.cpp:207`, `SampleTrackWindow.cpp:139`); the default null is what the regression test
  covers. The non-null path is textually unchanged, so it cannot regress.
- **No collateral damage.** I changed no product file in this session, so old projects and saved data load
  exactly as before; the class has no persistence. No limit or check was added, so no caller that legitimately
  exceeds one is rejected. Behaviour outside the bug is unchanged.
- **ALREADY-FIXED proof.** `src/gui/widgets/MixerChannelLcdSpinBox.cpp:70-79` holds the null guard; it arrived in
  `ade51b0c80`, an ancestor of this branch; the regression test is
  `tests/src/gui/MixerModesTest.cpp:173-190`, shown RED without the guard and GREEN with it.
- **Not applicable (non-feature, no product change):** no GUI file, command id, reversibility class or
  `ControlCommandsSnapshot` canary changed, so no GUI harness, screenshot or recording is due; no `src/core/Song*`,
  `*Record*`, `*Undo*`, `*Transport*`, `Take*` or `AudioEngine*` file changed, so no state-sequence artifact is due.
  Nothing was added to an audio path; undo is untouched.
- **`submit_check.py`'s one FAIL, answered: `gates (feature_check.py)`.** The run is `23-submit-check-final.log`,
  `SUBMIT_CHECK_EXIT=1`, and reads:

  ```
  PRE-SUBMIT CHECK for new-p9-286
    PASS  commits on the branch
    PASS  working tree clean
    PASS  report docs/qwen-fixes-2026-10/cluster-new-p9-286.md
    PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
    FAIL  gates (feature_check.py)
  RESULT: FAIL - 1 item(s) to fix before submitting
  ```

  It runs the same script in this same lane and hits the same read-only cache plus the git guard (evidence above):
  `feature_check.py:58-60` needs `gate-baselines/<base>.json`, and the only writer, `warm_feature_baselines.py`
  (`kads-feature-baselines.timer`), cannot run here (no systemd) or write there (`btrfs ro`). I did not re-anchor,
  weaken or fabricate the gate: its code was not edited, the shared cache was not written, and its own eight rows
  were executed individually and pass, except complexity, which this container cannot measure (`lizard` absent,
  EXIT 2) and which has nothing new to judge on a docs-only diff. Outside the lane jail the same script has a
  writable cache directory and warms the base itself.

## Other findings

- **`SampleTrackWindow` does not forward a detached view to its LCD spin box.**
  `src/gui/SampleTrackWindow.cpp:174-182` updates only `m_stv`, while
  `src/gui/instrument/InstrumentTrackWindow.cpp:334-335` also calls `m_mixerChannelNumber->setTrackView(m_itv)`.
  After `SampleTrackView::~SampleTrackView()` (`src/gui/tracks/SampleTrackView.cpp:145-149`) the sample window's
  spin box can still hold the destroyed view, which the null guard does not catch. The window is hidden at the same
  moment, so I could not show a user-reachable path, and I did not exercise it. Not fixed here: it is a pointer
  lifetime defect distinct from the reported null dereference.
- **Environment, not the product:** `feature_check.py` cannot warm its ratchet baseline inside a lane (read-only
  `~/.local/share/zene-bunny-fix`, git guard refusing `checkout --detach`, no systemd timer), and `lizard` is not
  installed, so the complexity row is unmeasurable in this container.
