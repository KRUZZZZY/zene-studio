FIXED

Cluster `gui-1211-session-track-delay-samples-on-audio-and-3aa183147ae4` — "Channel Delay form is
destroyed when its submenu closes" (050/m0-train-63; scout on 050/m0-train-64, all claims verified
in this session before any edit).

## Verdict: REAL

The scout's reading held on this branch. `offsetEntry` parented the modeless form one menu level up:

- `src/gui/shell/ShellMenuEntries.cpp:192-195` — the triggered lambda called
  `runCommand(menu->parentWidget(), ... ask=true)`; for Channel Delay, `menu` is the Strip submenu
  (`ShellCommandMenus.cpp:471`), whose parent is the ephemeral "More" menu of the strip's context
  menu (`MixerChannelView.cpp:544`).
- `src/gui/CommandRun.cpp:144` — `runCommand` creates `new CommandForm(call, parent)` with
  `WA_DeleteOnClose` and `show()`, so the form is a QObject child of that parent;
  `MixerChannelView.cpp:545-546` (`exec()` then `delete contextMenu`) therefore destroyed it
  before a value could be typed — exactly the patrol's "no form remains to enter a value" (twice).
- `src/gui/CommandRun.cpp:51` — the correct `hostOf()` walk exists there but is anonymous-namespace
  and not exported; `offsetEntry` bypassed it with a single `parentWidget()`.
- `CaptionMenu` is a QMenu subclass (`include/CaptionMenu.h:38`), so the walk must use
  `qobject_cast<QMenu*>`.
- `tests/src/gui/MixerStripFeaturesTest.cpp:397-407` masked it: its menu is a child of a persistent
  host and is never deleted, so the mis-parented form still lived.
- Backend `pdc.set_offset` (`src/core/ControlCommandsTrackOffset.cpp:121-146`) is sound — bounds
  `-8192..8192`, one undo step (`addUndoStep` at :139), refuses the master (:85-90) — and was not
  touched.

## Fix (one pattern, one helper)

A shared exported walk in the `menuparts` namespace, `shell/ShellMenuParts.h:61` /
`shell/ShellMenuParts.cpp:41` (`hostWidget`): walk `parentWidget()` past every QMenu (null-guarded);
a parentless chain falls back to the main window so the dialog still outlives its menu. Applied at
every hand-written site that parents a persistent form/dialog to a menu, so the whole family is
consistent:

- `ShellMenuEntries.cpp` — `offsetEntry` (track *and* channel delay share it) now hosts on
  `hostWidget(menu)`; `crossfadeEditorEntries` (the WA_DeleteOnClose editor) likewise;
  `clipScoreEntries` hosts its file dialog and its `clip.export_musicxml` run likewise (its lambda
  stayed on `menu`, so it still dies with the menu if the menu dies first — only its *parenting*
  changed).
- `ShellCommandMenus.cpp` — "Adjust Channels Together" (`mixer.adjust`, ask=true) and the Send/Route
  Channels Here pair now host both `pickChannels` and `runCommand` on `hostWidget(menu)` (the picker
  is a modal stack dialog, so it could only mis-parent; the adjust *form* had the same defect as
  Channel Delay through the deleted More menu); the "Lane for Last Touched Control" notice host
  likewise.
- `ShellMenuParts.cpp` `list()`'s inline walk replaced by the shared helper (identical host when
  one exists; parentless chains now fall back to the main window instead of null).

The core `add()`/`addCommandAction`/`addCommandChoices` path (`CommandRun.cpp:51`) is unchanged.
The track case is preserved by construction: the header's gear menu is `new QMenu(this)` on the
persistent `TrackOperationsWidget` (`TrackOperationsWidget.cpp:104`), so the walk stops at the
header and `TrackHeaderOwnedDialogTest`'s `inside(form, header)` assertion still holds (run below).

## Test matrix

- Normal path: strip context menu built as `MixerChannelView` builds it (persistent host →
  top menu → "More" → `populateChannel` → Strip → "Channel Delay"), entry triggered, menu chain
  deleted, form alive, `offset_samples=220` accepted, `offsetFrames()==220`, menu re-reads
  "Channel Delay (220 samples)". This is the finding's own 220.
- Failure: without the fix the `QPointer<CommandForm>` goes null on menu deletion (RED below).
- Exhaustion/reconfiguration: the finder leaves an existing offset `-21` untouched and the master
  still has no entry (existing `theDelayEntriesShowAndSetTheOffset`, unchanged and passing);
  parentless-menu fallback is the `hostWidget` null-guard path (no slot drives it — the new test's
  host exists, per the scout's plan; the guard mirrors `ShellCommandMenusCustomise.cpp:63`).
- Audio-thread/undo: no realtime code touched; `pdc.set_offset` keeps its single
  `addUndoStep` (undo depth unchanged by construction — the slot only adds a form-parenting call).
- Platforms: offscreen QtTest, no sleeps, no `exec()` (deletion is driven directly). The test
  lives in its own binary because `MixerStripFeaturesTest.cpp` is at the file-length ratchet
  (the `InputChannelMetersTest` precedent, tests/CMakeLists.txt:1510-1513) and is registered LAST
  (the negative-control reader reads names out of `ctest -N`).

## Evidence (every command run this session; logs under
`~/.config/kads/zene/state/runs/gui-1211-session-track-delay-samples-on-audio-and-3aa183147ae4.r1/logs/`)

| Step | Command | Log | EXIT |
|---|---|---|---|
| Baseline build (existing target) | `cmake --build build --target MixerStripFeaturesTest -j4` | build-0.log | 0 |
| First slot in at-cap file, RED | `ctest -R '^MixerStripFeaturesTest$' --output-on-failure` (from build/tests) | test-red-1.log | 8 — `theChannelDelayFormOutlivesItsContextMenu` FAIL `!guard.isNull()`; all other slots passed |
| New target not yet generated | `cmake --build build --target ChannelDelayFormLifetimeTest -j4` | build-2.log, build-3.log, build-4.log | 2 — "No rule to make target" (lane configure frozen; parent-owned) |
| Frozen-configure probe | `cmake -S . -B build` | build-2b.log | 97 — bunny-guard refusal |
| Reconfigure on build | `touch tests/CMakeLists.txt src/gui/CMakeLists.txt; cmake --build build --target zene -j4` | build-5.log | 0 (reconfigured, `Built target zene`) |
| New binary builds | `cmake --build build --target ChannelDelayFormLifetimeTest -j4` | build-6.log | 0 |
| RED (own binary) | `ctest -R '^ChannelDelayFormLifetimeTest$' --output-on-failure` | test-red-2.log | 8 — form died with its menu chain |
| Screenshot evidence build | `cmake --build build --target ChannelDelayFormLifetimeTest -j4` (after saveFormShot; first attempt build-8.log EXIT=2 compile errors fixed) | build-9.log | 0 |
| Screenshot run | `CHANNEL_DELAY_SHOT=logs/channel-delay-form.png ctest -R '^ChannelDelayFormLifetimeTest$' --output-on-failure` | test-shot.log | 0 — image read back: form on screen after the menu chain was deleted, `Target Channel 2 (ch-4)`, standard Run/Cancel, `Command ID: pdc.set_offset` |
| GREEN (fix applied) | `cmake --build build --target ChannelDelayFormLifetimeTest MixerStripFeaturesTest TrackHeaderOwnedDialogTest CrossfadeEditorTest ChannelPickDialogTest zene -j4` then `ctest -R 'ChannelDelayFormLifetimeTest\|MixerStripFeaturesTest\|TrackHeaderOwnedDialogTest\|CrossfadeEditorTest\|ChannelPickDialogTest' --output-on-failure` | build-7.log, test-green-1.log | build 0, ctest 0 — 5/5 passed |
| 4b product diff | `git diff -- include/ShellMenuParts.h src/gui/shell/ShellCommandMenus.cpp src/gui/shell/ShellMenuEntries.cpp src/gui/shell/ShellMenuParts.cpp > logs/fix.patch` | fix.patch (143 lines) | DIFF_EXIT=0 |
| 4b reverse-apply | `git apply -R logs/fix.patch` | — | APPLY_REVERSE_EXIT=0 |
| 4b RED rebuild | `cmake --build build --target ChannelDelayFormLifetimeTest -j4` | build-4b-red.log | 0 |
| 4b RED run | `ctest -R '^ChannelDelayFormLifetimeTest$' --output-on-failure` | test-4b-red.log | 8 — `!guard.isNull()` FALSE (form died with menu) |
| 4b forward-apply | `git apply logs/fix.patch` | — | APPLY_FORWARD_EXIT=0 |
| 4b GREEN rebuild | `cmake --build build --target ChannelDelayFormLifetimeTest MixerStripFeaturesTest TrackHeaderOwnedDialogTest CrossfadeEditorTest ChannelPickDialogTest zene -j4` | build-4b-green.log | 0 |
| 4b GREEN run | `ctest -R 'ChannelDelayFormLifetimeTest\|MixerStripFeaturesTest\|TrackHeaderOwnedDialogTest\|CrossfadeEditorTest\|ChannelPickDialogTest' --output-on-failure` | test-4b-green.log | 0 — 5/5 passed |
| Gates 1 | `python3 feature_check.py <worktree>` | gates-1.log | 1 — fork-sources/all-sources-reproduce FAIL: new file untracked, recipe derives only tracked files |
| Stage test file | `git add tests/src/gui/ChannelDelayFormLifetimeTest.cpp` | — | 0 |
| Gates 2 | feature_check | gates-2.log | 1 — recipe derives the path at its sorted position (after ChainPresetMenuTest), not after InputChannelMetersTest (fork-sources.log diff) |
| Manifest placement fix | entry moved to recipe position in tests/all-sources.txt | — | 0 |
| Gates 3 | feature_check | gates-3.log | 0 — 8/8 PASS |
| Commit | `git add <8 paths>; git commit -m "gui-1211-session-track-delay-samples-on-audio-and-3aa183147ae4: parent menu-opened forms past every QMenu"` | commit.log | 0; commit f3fb442f9dc6b1d3ba4ca28f0eb032caac29ee97 ("8 files changed, 224 insertions(+), 12 deletions(-)") |
| Completion check | `python3 submit_check.py <worktree> gui-1211-session-track-delay-samples-on-audio-and-3aa183147ae4` | submit-1.log | see Self-check |

Registration in the commit: `include/ShellMenuParts.h` (+ `QWidget` fwd-decl, `hostWidget`
declaration), `src/gui/shell/ShellMenuParts.cpp`, `src/gui/shell/ShellMenuEntries.cpp`,
`src/gui/shell/ShellCommandMenus.cpp`, `tests/CMakeLists.txt` (own binary, registered LAST +
offscreen property), `tests/fork-sources.txt`, `tests/all-sources.txt` (recipe position).

## Notes / other findings

- The parentless-menu fallback (main window) is a behaviour change for `menuparts::list` and the
  hand-written sites only in the parentless case, where the old code passed a possibly-null parent
  (a form with no parent survives the menu anyway, so the new behaviour is strictly safer and the
  chrome is the main window's, which is the `dialogOwner` convention elsewhere in this file).
- Audit leftovers (same `menu->parentWidget()` shape, *not* touched — each was checked and is safe
  or out of scope): `SampleEditorDialog::addOpenAction`/`addSplitStereoAction`
  (`SampleEditorDialog.cpp:431,443`) parent to one level, but their arrangement caller
  (`ClipView.cpp:1191` stack `QMenu(this)`) and Inspector caller keep the host persistent and the
  editor is a singleton reused via `openFor`'s top-level scan; `DeviceActionMenu`,
  `EffectDeviceMenu`, `GrooveMenu`, `MenuBarExtras`, `CrashReportMenu` parent to one level on
  host-owned menus. Proposing a follow-up static rule (no `menu->parentWidget()` as a dialog/form
  parent) was considered and not added: it would need the same host-context analysis these files
  already did by hand, and a blanket rule would flag the legitimate one-level cases above. Named
  here so the train can scope it separately if wanted.

## Self-check

Pre-submit check (`submit-1.log`, EXIT=0): commits on the branch PASS, working tree clean PASS,
report present PASS, tests added PASS (`tests/src/gui/ChannelDelayFormLifetimeTest.cpp`), new test
registered PASS, gates PASS. Its ASKs, answered with evidence:

1. **Regression test FAILS reverted / PASSES applied?** Yes — the 4b sequence in the table above:
   `git apply -R logs/fix.patch` (APPLY_REVERSE_EXIT=0), rebuild EXIT=0 (`build-4b-red.log`),
   `ctest -R '^ChannelDelayFormLifetimeTest$'` EXIT=8 (`test-4b-red.log`: `!guard.isNull()` FALSE,
   "the Channel Delay form died with its context menu"); then `git apply logs/fix.patch`
   (APPLY_FORWARD_EXIT=0), rebuild EXIT=0 (`build-4b-green.log`), same ctest family EXIT=0
   (`test-4b-green.log`: 5/5 passed). The first RED (before any product change) is `test-red-2.log`
   EXIT=8 for the same slot.
2. **Deterministic?** Yes. No wall-clock, sleeps, `QTest::qWait`, timers or `exec()`: the slot
   triggers the real QAction, deletes the menu chain synchronously (the exact statement
   `MixerChannelView.cpp:546` performs), and reads a `QPointer<CommandForm>` — no races, offscreen
   platform. The only injected value is the finding's own 220 samples, set via
   `CommandForm::setField` and accepted, then read back from `offsetFrames()`.
3. **Fix at the cause and complete?** Yes. The cause is one-level `menu->parentWidget()` parenting
   of persistent forms; the fix is the shared `menuparts::hostWidget` walk
   (`ShellMenuParts.cpp:41`, declared `ShellMenuParts.h:61`) applied to every hand-written
   form/dialog site in the two files that had the shape: `offsetEntry` (both track and channel
   delay), `crossfadeEditorEntries`, `clipScoreEntries`, and in `populateChannel` the
   "Adjust Channels Together" form plus the Send/Route pair's picker+run and the last-touched
   notice; `menuparts::list` now uses the same helper. Checked and deliberately untouched (safe,
   one level on host-owned menus): `add()`/`addCommandAction`/`addCommandChoices` already walk via
   `CommandRun.cpp:51`; `SampleEditorDialog::addOpenAction`/`addSplitStereoAction` (host-owned
   arrangement/Inspector menus, singleton editor); `DeviceActionMenu`, `EffectDeviceMenu`,
   `GrooveMenu`, `MenuBarExtras`, `CrashReportMenu`. Master exclusion for Channel Delay unchanged
   (`ShellMenuEntries.cpp:216`-equivalent, still `index() != 0`, pinned by the existing slot).
4. **No collateral damage?** User-visible behaviour outside the bug is unchanged: the same entries,
   labels, commands, defaults and undo steps (`pdc.set_offset` untouched — bounds, master refusal
   and single `addUndoStep` at `ControlCommandsTrackOffset.cpp:85-146` are exactly as before, so
   saved projects load and offsets persist identically). No new limit or check was added — the only
   new branch is the parentless-menu fallback in `hostWidget`, which only *adds* a parent (the main
   window) where `menu->parentWidget()` previously yielded null/a menu; for every hosted menu the
   resolved host is the same non-menu widget `CommandRun::hostOf` already chose, so the track
   header form stays inside the header (`TrackHeaderOwnedDialogTest` PASS in `test-4b-green.log`).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence?** Not applicable — verdict is FIXED (REAL, proven by
   the RED runs above: before the fix the form is destroyed with its context menu, `test-red-2.log`
   / `test-4b-red.log` EXIT=8).
