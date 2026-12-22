FALSE-POSITIVE

## Cluster new-p9-126 — Adding an effect may instantiate it without adding it to the chain

**Verdict: FALSE-POSITIVE.** `controlInstantiateDevice()` is not an instantiate-only helper. Its
last act, after the instance is known to be non-null, is `chain->appendEffect(effect)`. The rack's
"Add effect" path passes its own `fxChain()` to that helper, so the device lands in `m_effects` —
the list the rack draws and the chain the mixer processes. No product file was changed.

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-126`,
branch `bugs/qwen-new-p9-126`, base `8e48d6bd35`. The only files in this commit are this report and
its registration; `git diff --stat <base>..HEAD` shows no `src/`, `include/` or `plugins/` file.

### The code the finding points at

| step | file:line | what it does |
| --- | --- | --- |
| the button | `src/gui/EffectRackView.cpp:71`, connected at `:76` | `tr("Add effect")`, `clicked()` → `addEffect()` |
| the slot | `src/gui/EffectRackView.cpp:252-271` | picker at `:257`, instantiate at `:263-264` |
| the helper | `src/core/ControlDeviceHosted.cpp:189-221` | `Effect::instantiate` at `:209`, **`chain->appendEffect(effect)` at `:220`**, `return effect` at `:221` |
| the append | `src/core/EffectChain.cpp:279-296` | `m_effects.push_back(_effect)` at `:286`, `rebuildRoutingGraph()` at `:290`, `refreshLatency()` at `:295` |
| the tile | `src/gui/EffectRackView.cpp:160-180` | `update()` walks `fxChain()->m_effects` (`:166`) and builds an `EffectView` for each effect without one (`:180`); `addEffect()` calls `update()` at `:271` |

The chain pointer is a parameter of `controlInstantiateDevice()` (`ControlDeviceHosted.cpp:189`) and
is used twice: to build the effect against that chain (`:209`) and to append it (`:220`). Its only
other use is the `!entry.loadable` refusal, which returns before anything is built.

So both halves of the report fail: the device *is* in `m_effects` (`EffectChain.cpp:286`), it is in
the routing graph the audio thread walks (`:290`), and the rack draws a tile for it
(`EffectRackView.cpp:166-180`).

### Not ALREADY-FIXED — the append was never missing

`git blame -L 186,222 src/core/ControlDeviceHosted.cpp` puts line 220 in `c366d1bbd0`
(2026-09-12), the commit that introduced the helper: it has appended from its first version.

The GUI call site used to append itself. Commit `ff65ab7558` (2026-10-07, "the effect rack's
'Add effect' uses the device picker") replaced

```cpp
Effect * fx = esd.instantiateSelectedPlugin( fxChain() );
fxChain()->appendEffect( fx );
```

with the single `controlInstantiateDevice(entry, fxChain(), &error)` call, moving the append into
the helper. The path appended before that commit and appends after it; no commit removed it. That
is why this is a false positive rather than an already-fixed defect.

### Callers and siblings checked

Every caller relies on the helper's append and none appends the same effect twice:

- `src/core/ControlCommandsPlugin.cpp:165` (`plugin.load`) — helper appends at the end, then
  `placeEffect(chain, effect, position)` moves it to the requested index (`:168`).
- `src/core/ControlCommandsTrackPresets.cpp:131` — helper appends, then
  `placeEffect(chain, fresh, slot)` (`:133`).
- `src/core/ControlCommandsW3Engine.cpp:142` — helper appends, then `placeEffect(...)` (`:148`).
- `src/core/ControlStructuralSupport.cpp:784` — project-load restore: helper appends, nothing is
  appended after it. `:531` does append directly, but to an effect built by
  `instantiateRecordedDevice()`, not by this helper.
- `src/core/ControlChainPresetSupport.cpp:480` — stages into a scratch chain (helper appends
  there); the move into the live chain at `:522` happens only after
  `stagedChain.removeEffect(effect)` at `:520`.
- `src/core/ControlCommandsDeviceTools.cpp:264` (scratch console), `src/core/ScriptDawEdit.cpp:230`
  — same helper, same contract.

### What I ran (commands and exit codes, copied from the logs in `logs/`)

Run with `WT=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-126`
and `LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-126.r1/logs`:

```
cmake --build $WT/build --target EffectRackAddTest -j4 > $LOGS/build-1-effectrackaddtest.log 2>&1; echo EXIT=$?
EXIT=0            # "[100%] Built target EffectRackAddTest"

cd $WT/build/tests && ctest -R '^EffectRackAddTest$' --timeout 180 --output-on-failure > $LOGS/test-3-effectrackaddtest-ctest.log 2>&1; echo EXIT=$?
EXIT=8           # "501 - EffectRackAddTest (Timeout)", Test time 180.15 sec;
                 # log line: "PASS   : EffectRackAddTest::addEffectClickReachesThePicker()"

python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > $LOGS/gates-1.log 2>&1; echo EXIT=$?
EXIT=0           # RESULT: PASS (all eight rows); again as gates-2-after-report.log with the report staged: EXIT=0

cd $WT && git show ff65ab7558 -- src/gui/EffectRackView.cpp > $LOGS/history-addEffect.diff 2>&1; echo EXIT=$?
EXIT=0

cd $WT && git blame -L 186,222 --date=short -- src/core/ControlDeviceHosted.cpp > $LOGS/evidence-blame-controlInstantiateDevice.log 2>&1; echo EXIT=$?
EXIT=0

python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $WT new-p9-126 > $LOGS/submit-check-1.log 2>&1; echo EXIT=$?
EXIT=0           # RESULT: PASS - submit (no FAIL row)
```

`addEffectClickReachesThePicker` is the real click: one `QTest::mouseClick` on the rack's
"Add effect" `QPushButton`, answered through the picker's `DevicePicker::setChooser` seam (no modal,
no timer), asserting the picker was reached with the effect catalogue and that cancelling leaves the
chain empty. It passes on this tree (log line above).

### What I could not observe here, and why

The sibling slot `addEffectPicksFromTheDevicePicker`, which is the one that asserts
`chain->effects().size() == 1` after choosing a device, hangs on this machine, so I do not claim its
assertion as a result. This build tree builds no plug-in module at all:

```
ls /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-126/build/plugins/*/*.so
zsh: no matches found ...        # zero module libraries (87 plugin directories, no .so)
```

The picker's chosen built-in device therefore cannot instantiate, `addEffect()` takes the
`fx == nullptr` branch and raises `QMessageBox::warning` (`EffectRackView.cpp:268`), and an
unattended offscreen run blocks in it. That is a pre-existing property of the tree and of that
test's modal-answering timer; I neither changed nor weakened it. It is listed under
`## Other findings`.

LV2 is hosted from system paths (the run logs "Lv2 plugin SUMMARY: 36 of 36 loaded"), so a
plug-in-level observation of the append would still be possible here; the GUI-level observation is
what the missing modules block.

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
   Not applicable and not claimed: the verdict is FALSE-POSITIVE and no product file changed, so
   there is no change to revert. `git diff --stat 8e48d6bd35..HEAD` lists this report and its
   registration only. The evidence is the code reference in section "The code the finding points
   at" — `src/core/ControlDeviceHosted.cpp:220`, ten lines below the check that guards it, inside
   the function the GUI calls with its own chain.
2. **The test is deterministic: no wall-clock timing, sleeps or races.**
   No test was added. The one result I cite as observed, `addEffectClickReachesThePicker`, answers
   the picker through `DevicePicker::setChooser` (a function seam, asserted by `calls == 1`), with no
   modal, timer or wait, and passed inside the ctest run above. The slot that does use a 10 ms
   timer-retry to answer a real modal is the one that times out here; I report it as unobserved
   rather than claiming it.
3. **The fix is at the cause and complete: every caller and sibling checked.** There is no fix; the
   caller/sibling audit above shows all seven callers of `controlInstantiateDevice()` depend on its
   append and that none double-appends, so the helper's contract is the single place the append can
   live.
4. **No collateral damage.** No product code, no save format, no check and no limit was touched;
   `git status` is clean and the only added file is this report.
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it.** `src/core/ControlDeviceHosted.cpp:220` (`chain->appendEffect(effect);`,
   reached on every successful instantiation) with `src/core/EffectChain.cpp:286`, `:290`, `:295`
   (the effect enters `m_effects`, the routing graph and the latency figure) and
   `src/gui/EffectRackView.cpp:166-180` (the rack draws exactly `m_effects`). Additionally
   `git blame` shows the append has been there since the helper was introduced (`c366d1bbd0`).
6. **Sibling commands in changed command files.** No command file changed (no `ControlCommands*`
   or `ControlReversibilityTable` file is in the diff), so there is no sibling command set.

## Other findings

- `tests/src/gui/EffectRackAddTest.cpp::addEffectPicksFromTheDevicePicker` cannot complete in a
  tree that builds no plug-in module: the device it picks cannot instantiate, so
  `EffectRackView::addEffect()` raises a blocking `QMessageBox::warning`
  (`EffectRackView.cpp:268`) that the slot's 10 ms modal timer never answers once the picker has
  already been dismissed. Observed as `ctest ... (Timeout)` after 180 s, `EXIT=8`. Not fixed here
  (this unit changes no test, and a test must not be weakened). A narrow follow-up: have that slot
  choose a device the tree can load (or answer the warning through a seam) so an unattended run
  fails fast instead of blocking.
