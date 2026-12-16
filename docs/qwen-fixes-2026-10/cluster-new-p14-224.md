FALSE-POSITIVE

# Cluster new-p14-224: editor header callbacks can dereference a destroyed device

The finding (Luna patrol, historical line `src/gui/PluginNativeEditor.cpp:85`): the host header's
buttons copy `PluginNativeEditor::Owner` by value, its `effect` / `instrument` fields are raw
pointers, and `ownerAddress()` dereferences them when a button is clicked. The stated trigger is
"if a top-level editor window remains open after its owning effect or instrument is removed".

Both halves of that description are literally true today - the capture is a copy, the fields are
raw (`src/gui/PluginNativeEditor.cpp:102-106` for the connection, `:63-76` for `ownerAddress`) - but
the trigger cannot happen: the header window is deleted with the device, so no header button
survives its owner. It could not happen when the window was introduced either (`c18ed0a241`), and
no product code was changed by this run.

## 1. The window dies with the editor, and the header dies with the window

- The window is the editor's own member: `include/PluginNativeEditor.h:79`
  (`QPointer<QWidget> m_window`), and the class contract states it - "Closing the window detaches
  the editor; closing the editor deletes the window" (`include/PluginNativeEditor.h:58-59`).
- `~PluginNativeEditor()` closes the editor (`src/gui/PluginNativeEditor.cpp:212-215`) and
  `close()` deletes the window: `src/gui/PluginNativeEditor.cpp:270`
  `if (!m_window.isNull()) { delete m_window.data(); }`.
- Every header widget is a child of that window: `open()` builds the header with
  `hostHeader(window, owner)` (`:247`), which parents it to the window (`:141`) and parents each
  button to the header (`:156-176`; the `Presets...` list button at `:175` captures `owner` too).
  Deleting the window deletes those buttons and the lambdas that hold the `Owner` copy.

A click needs the button, the button needs the window, the window needs the editor. So the
`Owner` copy is alive only while the editor is.

## 2. The editor is a member of the device the header names

`Owner{this, ...}` at each of the eight `open()` sites names the same object that holds the
`PluginNativeEditor m_editor` member, so "the device is destroyed" and "the editor is destroyed"
are the same instant (the editor member is destroyed inside that device's destructor, before any
base class or sibling it depends on). These eight are the only `Owner{...}` constructions in the
tree (`Owner{this, nullptr}` / `Owner{nullptr, this}` searches):

| device | editor member | `Owner` passed at open |
|---|---|---|
| VST3 effect | `plugins/Vst3Effect/Vst3Effect.h:127` | `plugins/Vst3Effect/Vst3Effect.cpp:151` `Owner{this, nullptr}` |
| VST3 instrument | `plugins/Vst3Instrument/Vst3Instrument.h:179` | `plugins/Vst3Instrument/Vst3Instrument.cpp:173` `Owner{nullptr, this}` |
| CLAP effect | `plugins/ClapEffect/ClapEffect.h:95` | `plugins/ClapEffect/ClapEffect.cpp:125` `Owner{this, nullptr}` |
| CLAP instrument | `plugins/ClapInstrument/ClapInstrument.h:158` | `plugins/ClapInstrument/ClapInstrument.cpp:189` `Owner{nullptr, this}` |
| AU effect | `plugins/AuEffect/AuEffect.h:80` | `plugins/AuEffect/AuEffect.cpp:122` `Owner{this, nullptr}` |
| AU instrument | `plugins/AuInstrument/AuInstrument.h:90` | `plugins/AuInstrument/AuInstrument.cpp:135` `Owner{nullptr, this}` |
| Carla VST2 instrument | `plugins/CarlaVst2/CarlaVst2Instrument.h:137` | `plugins/CarlaVst2/CarlaVst2.cpp:360` `Owner{nullptr, this}` |
| Carla VST2 effect | `plugins/CarlaVst2Effect/CarlaVst2Effect.h:142` | `plugins/CarlaVst2Effect/CarlaVst2Effect.cpp:213` `Owner{this, nullptr}` |

Nothing else in the tree creates a `PluginNativeEditor` with an owner: the two GUI helpers that
also build one (`makeNativeEditorButton`, `src/gui/PluginNativeEditor.cpp:321-338`) do not open a
window at all.

## 3. Every removal path closes the editor before the device can go

- Effect removed from a chain: `EffectChain::removeEffect` closes the device's own editor before
  it leaves the chain - `src/core/EffectChain.cpp:311-320` (`_effect->closeNativeEditor()`), with
  the Q050-367 comment naming exactly this hazard.
- Chain cleared (track or channel going, a preset replacing what the chain carries, the project
  closing): every editor is closed before any device is deleted (`src/core/EffectChain.cpp:545-552`),
  then the devices are deleted (`:567-572`).
- Any other deletion of an effect still destroys its `PluginNativeEditor` member first (point 2),
  so the window goes regardless of which path deleted it.
- Instrument: the only deletion in product code is `InstrumentTrack::destroyInstrument()`
  (`src/tracks/InstrumentTrack.cpp:252-258`, `delete m_instrument`), i.e. the instrument goes with
  its track, and its editor window with it (`plugins/*/*Instrument.h` members above).

So the state the finding postulates - a header still shown after its device is gone - is not
reachable, and `ownerAddress()` cannot read freed memory through `Owner`.

## What I ran (all logs in the run's log folder)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-224.r1/logs/`

| Step | Command (cwd = worktree unless noted) | EXIT | Log |
|---|---|---|---|
| build the area's test target | `CCACHE_TEMPDIR=${TMPDIR:-/var/tmp}/ccache-tmp-p14-224 cmake --build build --target PluginNativeEditorTest -j4` | 0 | build-1.log |
| run it (cwd = `build/tests`) | `ctest -R '^PluginNativeEditorTest$' -V` | 0 | test-1.log: `Totals: 9 passed, 0 failed, 3 skipped`; `closingTheWindowDetachesOnceAndAllowsAFreshOpen` PASSED |
| all gates (before the commit, 0 changed files) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gates-1.log (8 PASS, `RESULT: PASS`) |
| all gates (after the commit, 1 changed file: this report) | same command | 0 | gates-2.log (8 PASS, `RESULT: PASS`, `EXIT=0`) |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-224` | 0 | submit-1.log: every row PASS, `RESULT: PASS - submit`, `EXIT=0` |

The three skipped cases are the amplifier-based header tests: the `Amplifier` plug-in is not built
in this tree (`build/plugins/Amplifier/` holds no library), so they skip themselves with "this host
loads no effect module". That is pre-existing and not part of this verdict. The test that matters
here ran: `closingTheWindowDetachesOnceAndAllowsAFreshOpen` (`tests/src/gui/PluginNativeEditorTest.cpp:230-251`)
is the executed form of point 1 - it deletes the editor (`delete temporary`, line 246) and then
requires the window to be gone (`:249` `editorWindow(QStringLiteral("Temporary")) == nullptr`), i.e.
the window has no life of its own after the editor.

`feature_check.py` table, after the commit (gates-2.log, `EXIT=0`, "1 changed files" = this report):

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

## Self-check

Each ASK item from `submit_check.py new-p14-224` (submit-1.log, EXIT 0):

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   No product change was made, so there is nothing to revert: this is a claim-only closure
   (`submit_check.py` reports it as such, with no `src/`, `include/` or `plugins/` file in the diff).
   I did not add a guard for an unreachable state, because any such test would have to construct a
   `PluginNativeEditor` that is not owned by its device - a state no caller in this tree can reach -
   and it would pass with and without the guard, i.e. prove nothing. The executed evidence I do have
   is `closingTheWindowDetachesOnceAndAllowsAFreshOpen` (test-1.log, EXIT 0), which pins the
   window-to-editor tie the verdict rests on, plus the code references in points 1-3 above.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The test cited injects
   nothing: `delete temporary` (line 246), one `QCoreApplication::processEvents()`, then a null
   check (line 249). No timer, no sleep, no thread.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked
   and stays consistent."** No fix. For completeness of the decision I walked every `Owner`
   construction site (the eight in point 2 - that is all of them), both places a header widget is
   built (`hostHeader`'s buttons, including the `Presets...` list at `:175`), and both removal paths
   (point 3). All eight carry the device-owned editor; none keeps a header alive without its device.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check
   you added does not hit other callers that legitimately exceed it."** No file changed, so projects,
   saves, limits and behaviour are untouched. The header's null-chain case was checked while reading:
   an effect that is off its chain yields an empty address rather than a dereference, because
   `chainAddress`/`targetIdOfChain` (`src/gui/EffectDeviceMenu.cpp:175-190`,
   `src/gui/PluginNativeEditor.cpp:304-319`) only compare the pointer against live chains.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."** `include/PluginNativeEditor.h:58-59` (contract) + `:79` (window is the
   editor's member), `src/gui/PluginNativeEditor.cpp:212-215` and `:270` (the editor's destructor
   deletes the window), `:247`/`:141`/`:156-176` (the header is the window's child), the eight
   `Owner` sites in the table, and `src/core/EffectChain.cpp:311-320` + `:545-552` (removal closes
   the editor first).

Also: no control command, undo step or audio-thread path was touched (no code changed at all), and
the completion check has no FAIL left (submit-1.log, `RESULT: PASS - submit`, `EXIT=0`).

## Other findings

- `editorButton` (`src/gui/PluginNativeEditor.cpp:279-299`) has the same shape - a `QToolButton`
  click lambda (line 293) that names a device through a raw `Effect*` / `Instrument*`. Its lifetime
  question is a different one (the control dialog that holds the button, not the editor window) and
  I did not investigate it here; it is outside this finding.
- The `Amplifier` plug-in is not built in this tree, so three of the header tests skip themselves
  (pre-existing; `new-p17-126` recorded the same).
- The finding's `line: 85` is the pre-`363145d5a6` `headerButton` connection; after that commit the
  same lambda is at `src/gui/PluginNativeEditor.cpp:102-106`.

## Round 2: the round-1 proof manifest's hash did not match its file

The send-back was mechanical, not about the verdict: the round-1 `proof.json` carried a
hand-transcribed digest for `src/core/EffectChain.cpp` that was 63 hex digits instead of 64
(`...f842f3b6d` where the file's digest ends `...f842f3b6bd`), so that code-reference artifact did
not fit the file it named. Nothing in the product or the test tree was at fault: both round-1
commits touch only this report (`git show --stat --oneline HEAD HEAD~1` gives `1 file changed` each,
this file).

What changed in this round, and only this: the manifest is generated by a script that computes each
digest itself (`hashlib.sha256` over the artifact's path) and then re-reads the written JSON and
compares every artifact's digest against its file again, printing `OK <path>` per artifact and
exiting non-zero on any mismatch (`logs/verify-proof.py`, its output `logs/proof-verify.log`). No
digest is typed by hand any more.

Re-verification on this branch's commits (HEAD `e55b160c5b`, working tree clean at the time; the
product code and the test file are unchanged from round 1, so this is the same evidence, re-run):

| Step | Command (cwd = worktree unless noted) | EXIT | Log (in `.../new-p14-224.r2/logs/`) |
|---|---|---|---|
| build the area's test target | `CCACHE_TEMPDIR=${TMPDIR:-/var/tmp}/ccache-tmp-p14-224-r2 cmake --build build --target PluginNativeEditorTest -j4` | 0 | build-1.log (`Built target PluginNativeEditorTest`) |
| run it (cwd = `build/tests`) | `ctest -R '^PluginNativeEditorTest$' -V` | 0 | test-1.log: `Totals: 9 passed, 0 failed, 3 skipped` |
| all gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gates-1.log: 8 PASS, `RESULT: PASS` |
| completion check, before this round's report edit | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-224` | 0 | submit-pre.log: every row PASS, `RESULT: PASS - submit` |
| the same completion check on this commit (run after the commit) | same command | see `submit-1.log` | `.../new-p14-224.r2/logs/submit-1.log` |
| manifest verification | `python3 /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-224.r2/logs/verify-proof.py` | 0 | proof-verify.log: `OK` for every artifact |

The three skips are the same as round 1 and are environmental: the `Amplifier` plug-in library is
not built in this tree, so the three header cases backed by it skip themselves with "this host
loads no effect module". The case the verdict rests on - `closingTheWindowDetachesOnceAndAllowsAFreshOpen`
- ran and passed in both rounds (test-1.log here, and `test-1.log` in the round-1 `new-p14-224.r1/logs`).
