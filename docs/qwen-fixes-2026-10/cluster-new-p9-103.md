FALSE-POSITIVE

# Cluster new-p9-103: a reused device card cannot wear a stale `fx-<n>`

**Verdict:** FALSE-POSITIVE. The finding is right about one detail - `cardKey()`
(`src/gui/shell/DevicePanel.cpp:108`) does not contain `spec.plugin` - and wrong about the
consequence. `spec.plugin` is not an independent identity: it is `control::effectIdOf(effect)`,
i.e. `fx-<effect->id()>`, and that id is allocated once in the constructor and never changed while
the device lives (`include/Effect.h:132-139`, `src/core/Effect.cpp:60`,
`docs/specs/SPEC-stable-ids.md:20` R1). Unloading an earlier device erases exactly that one device
(`src/core/EffectChain.cpp:307-347`: `m_effects.erase(found)`, nothing assigns ids) and `fx-<n>`
commands resolve by that id, never by a position (`src/core/ControlDeviceSupport.cpp:279-290`).
So a card that is reused for a surviving effect is reused with a plug-in id that is still the
device's current one. The key already carries the device pointer (`DevicePanel.cpp:372`), and the
plug-in id is a pure function of that pointer.

The renumbering that *is* by design (AGENTS.md "Verified facts": "fx-id renumbering after
unload/undo"; `tests/control-devices.py:98`) happens on **undo**, which re-instantiates the removed
device as a **new object** with a **new id** - so its card is a new card, never the old widget
wearing a new id. The reproduction below observed exactly that: `fx-4` and `fx-5` loaded, `fx-4`
unloaded, the survivor still `fx-5` with the same card, and the undone device came back as `fx-6`.

**Product change:** none. This report is the only file in the commit. No test is committed either,
because a test that passes with and without a product change proves nothing; the reproduction that
was run (and reverted) is kept verbatim as `logs/repro-test.patch`, and its runs are quoted below.

## Evidence

| # | Claim | Source (file:line) | What it shows |
|---|---|---|---|
| E1 | The card key omits the plug-in id | `src/gui/shell/DevicePanel.cpp:108-112` (`cardKey`), called for a device at `:372`; `spec.plugin` is set at `:366` | The finding's reading of the key is correct: `kind:pointer\|target\|title\|names`, no `plugin` |
| E2 | The key carries the device itself, and the id is derived from it | `src/gui/shell/DevicePanel.cpp:372` `place(cardKey("fx", effect, target, ...), ...)`; `src/core/ControlVocabulary.cpp:188-191` `effectIdOf` = `fx-<effect->id()>` | For a given `Effect*`, `spec.plugin` is a pure function of the pointer already in the key, so two keys that match cannot disagree about the id |
| E3 | The id is stable for the object's whole life | `include/Effect.h:132-139` (`int id() const { return m_id; }` + the SPEC-stable-ids comment), `src/core/Effect.cpp:60` (`m_id( ProjectIds::allocate() )`), `docs/specs/SPEC-stable-ids.md:20` (R1), `:24` (R3, no rebirth) | `fx-<n>` is not a chain position; it is the device's own number |
| E4 | Removing a sibling does not renumber anything | `src/core/EffectChain.cpp:307` `removeEffect` → `:327` `m_effects.erase(found)`; no `setId` on a survivor | The only other writer of an effect id is `Effect::loadSettings` (`src/core/Effect.cpp:213`), reached from `EffectChain::loadSettings`, which calls `clear()` first (`src/core/EffectChain.cpp:202`); `clear()` emits `aboutToClear` (`:552`) before deleting (`:569`), and `DevicePanel::watchChain` (`src/gui/shell/DevicePanel.cpp:271-275`) retires every card of that chain on it - then the devices come back as new objects |
| E5 | `fx-<n>` commands resolve by the id, not by a position | `src/core/ControlDeviceSupport.cpp:279` (parse `fx-<n>`), `:288-290` (`if (effect->id() == id) { return effect; }`), also `:315`, `:321` for rack chains | A card's captured id addresses the same device as long as the device lives, which E3/E4 say is forever |
| E6 | The card's action menu re-derives the address anyway | `src/gui/shell/DeviceActionMenu.cpp:99-100` → `src/gui/EffectDeviceMenu.cpp:202-208` (`deviceAddress` inserts `control::effectIdOf(effect)`) | The menu entries the finding names (A/B, replace, remove, editor) read the live device when the menu opens; nothing there is captured |
| E7 | Only the header buttons use the captured ids, and they match the live device | `src/gui/shell/DeviceCard.cpp:244` (power/plugin.bypass), `:290` (delta), `:302` (remove), `:315` (fold), `:387` (editor), `:430` (pins) | Each is `m_spec.target` + `m_spec.plugin`; by E2-E5 these are the device's current address |
| E8 | The by-design renumbering is the undo, and it makes a new object | `tests/control-devices.py:98-99` ("The undo re-instantiates the device at its index under a NEW fx-<n>"); `src/core/ControlStructuralSupport.cpp:720-760` (`journalEffectRemoval` → `instantiateRecordedDevice`) | The restored device is a new `Effect`, so the card key's pointer differs and a new card is built; the old card is retired first (E4) |

## Reproduction: the finding's own "when", driven for real

A throw-away slot was added to `tests/src/gui/DevicePanelTest.cpp`
(`aReusedCardAfterASiblingUnloadKeepsTheCurrentId`) that drives the finding's scenario end to end:
two devices on a mixer channel, the panel drawn, the first device unloaded through the registered
`plugin.unload` command, then the surviving device's id, the surviving card's identity and its
`spec().plugin` compared, and its power button clicked. The patch is kept at
`logs/repro-test.patch`; the source file was reverted afterwards (`git status` clean).

```sh
export L=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-103.r1/logs
cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-103
cmake --build build --target DevicePanelTest -j4 > $L/build-1.log 2>&1; echo EXIT=$? >> $L/build-1.log
cd build/tests && ctest -R DevicePanelTest --output-on-failure > $L/test-1.log 2>&1; echo EXIT=$? >> $L/test-1.log
QT_QPA_PLATFORM=offscreen ./DevicePanelTest aReusedCardAfterASiblingUnloadKeepsTheCurrentId > $L/test-3.log 2>&1; echo EXIT=$? >> $L/test-3.log
git diff -- tests/src/gui/DevicePanelTest.cpp > $L/repro-test.patch
git checkout -- tests/src/gui/DevicePanelTest.cpp
```

`logs/test-3.log` (single slot, the corrected run), `EXIT=0`:

```
QINFO  : DevicePanelTest::aReusedCardAfterASiblingUnloadKeepsTheCurrentId() new-p9-103: first=fx-4 second=fx-5 restored=fx-6 after 2 undo step(s); survivor card names fx-5, device is fx-5
PASS   : DevicePanelTest::aReusedCardAfterASiblingUnloadKeepsTheCurrentId()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 1065ms
```

What each line means, assertion by assertion (all of them passed):

* `first=fx-4`, `second=fx-5`: two devices, two stable ids (positions 0 and 1).
* After `plugin.unload` of `fx-4`: `mixerChannel->m_fxChain.effects().front() == survivor` (same
  object), `control::effectIdOf(front) == second` - **no renumbering**.
* `survivorCard` is the *same widget* (`isVisibleTo(panel)` after the redraw, i.e. it was reused),
  and `survivorCard->spec().plugin == survivorId` (`fx-5`) - **not stale**.
* `cards(panel).first()["plugin"] == fx-5` - the state report names the right device.
* `power->click()` left `survivor->isEnabled() == false` - the kept card's command reached the
  surviving device, not a retired id.
* One undo (the bypass) and a second undo (the unload) later the device came back as `fx-6`, a new
  object with a new id; every card in `cards(panel)` named a device that was live at that moment,
  and the survivor's card was still the same widget still naming `fx-5`.

`logs/test-1.log` is the first, flawed version of that slot and `EXIT=8`. It is quoted because it
shows the decisive assertions passed before the failure:

```
FAIL!  : DevicePanelTest::aReusedCardAfterASiblingUnloadKeepsTheCurrentId() Compared values are not the same
   Actual   (mixerChannel->m_fxChain.effects().size()): 1
   Expected (2)                                       : 2
   Loc: [../../tests/src/gui/DevicePanelTest.cpp(1161)]
```

The failure was mine, not the product's: I assumed one `control.undo` would take back the
`plugin.unload`, but the power click is itself one undo step, so that undo took back the bypass and
the unload still stood (hence 1 effect). The corrected slot undoes until the chain has two devices
again (`logs/test-3.log` above). QtTest stops a slot at its first failure, so every assertion before
line 1161 - the survivor's id, the kept card, its `spec().plugin`, the state report and the power
click - had already passed in `test-1.log` too.

## Why this is not a fix-shaped gap

`spec.plugin` is written once, in `addChain` (`DevicePanel.cpp:366`), from the live effect, and
`place()` only re-inserts a widget whose key still matches (`DevicePanel.cpp:258-269`). The key
contains the effect pointer (E2), and the id behind that pointer never changes while it lives
(E3), because the only id writer that could reach a live device - `Effect::loadSettings` - is both
guarded by `ProjectIds::isDocumentElement` and preceded by a chain `clear()` that emits
`aboutToClear`, which retires the chain's cards first (E4). Adding `spec.plugin` to the key would
therefore change no behaviour at all; it would only make a redundant key component look like a
load-bearing one. The stale-`Spec` shape the finding describes would need a live device whose
`id()` changes - the defect class `docs/specs/SPEC-stable-ids.md` exists to forbid - and would then
be a core-ids defect, not a panel defect.

## Test matrix

| Case | Input / seam | Result | Evidence |
|---|---|---|---|
| Normal path (the finding's "when") | two effects on a fresh channel, `plugin.unload` of the first | Survivor keeps its id (`fx-5`), card reused with `spec().plugin == fx-5`, power click reaches it | `logs/test-3.log` |
| Failure path (a device leaving) | `plugin.unload` over the registry | The leaving card is retired before its device is deleted; the survivor's card is not | `logs/test-2.log`, `logs/test-4.log` (`DevicePanelTest` family green) |
| Exhaustion | n/a | There is no device-count limit in this code and no bound is added; a chain is an unbounded vector | `src/core/EffectChain.cpp:307-347` |
| Reconfiguration (undo/redo) | `control.undo` of the bypass, then of the unload | The device returns as a new object `fx-6` with a new card; every card names a live device; the survivor's card is unchanged and still names `fx-5` | `logs/test-3.log` |
| Audio thread | n/a | No product code changed; the panel and the card run on the GUI thread and nothing was added to any render path | `git diff` empty after the revert |
| Supported platforms | n/a | No product code changed; the reproduction used only existing test helpers and Qt-5-safe API | `logs/build-1.log`, `logs/build-3.log` |

## Gates

```sh
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-103 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-103.r1/logs/feature-check-1.log 2>&1; echo EXIT=$? >> /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-103.r1/logs/feature-check-1.log
```

Result, copied from `logs/feature-check-1.log` (which ends `RESULT: PASS` and `EXIT=0`):

```
feature-check kads-new-p9-103 (base 3436a808b, 1 changed files; logs in .../build/feature-check)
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

## Commands and EXIT codes

Run from `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-103`,
with `L=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-103.r1/logs`.

| Step | Command | Log | EXIT |
|---|---|---|---|
Every command below had its `echo EXIT=$? >> <log>` appended to its own log, so the code in the
table is the one written by the command, not by a pipe.

| Step | Command | Log | EXIT |
|---|---|---|---|
| Build the reproduction | `cmake --build build --target DevicePanelTest -j4 > $L/build-1.log 2>&1; echo EXIT=$? >> $L/build-1.log` | `build-1.log` | 0 |
| Run the family (flawed slot) | `cd build/tests && ctest -R DevicePanelTest --output-on-failure > $L/test-1.log 2>&1; echo EXIT=$? >> $L/test-1.log` | `test-1.log` | 8 (my slot's last phase, quoted above) |
| Build the corrected slot | `cmake --build build --target DevicePanelTest -j4 > $L/build-2.log 2>&1; echo EXIT=$? >> $L/build-2.log` | `build-2.log` | 0 |
| Run the family | `cd build/tests && ctest -R DevicePanelTest --output-on-failure > $L/test-2.log 2>&1; echo EXIT=$? >> $L/test-2.log` | `test-2.log` | 0 |
| Run the slot alone | `cd build/tests && QT_QPA_PLATFORM=offscreen ./DevicePanelTest aReusedCardAfterASiblingUnloadKeepsTheCurrentId > $L/test-3.log 2>&1; echo EXIT=$? >> $L/test-3.log` | `test-3.log` | 0 |
| Save the reproduction, revert it | `git diff -- tests/src/gui/DevicePanelTest.cpp > $L/repro-test.patch; git checkout -- tests/src/gui/DevicePanelTest.cpp; git status --porcelain` | `repro-test.patch` (83 lines), empty status | 0 / 0 |
| Rebuild after the revert | `cmake --build build --target zene DevicePanelTest -j4 > $L/build-3.log 2>&1; echo EXIT=$? >> $L/build-3.log` | `build-3.log` | 0 |
| Run the family on the reverted tree | `cd build/tests && ctest -R DevicePanelTest --output-on-failure > $L/test-4.log 2>&1; echo EXIT=$? >> $L/test-4.log` | `test-4.log` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/feature-check-1.log 2>&1; echo EXIT=$? >> $L/feature-check-1.log` | `feature-check-1.log` | 0 (`RESULT: PASS`) |
| Commit | `git add docs/qwen-fixes-2026-10/cluster-new-p9-103.md; echo GIT_ADD_EXIT=$? >> $L/git-record-1.log; git commit -m "docs(cluster new-p9-103): FALSE-POSITIVE - a reused card cannot keep a stale fx-id" …; echo GIT_COMMIT_EXIT=$? >> $L/git-record-1.log; git status --short >> …; echo GIT_STATUS_EXIT=$? >> …; git rev-parse HEAD >> …; echo GIT_REV_EXIT=$? >> …` | `git-record-1.log` | `GIT_ADD_EXIT=0`, `GIT_COMMIT_EXIT=0` (`1 file changed, 198 insertions(+)`), `GIT_STATUS_EXIT=0` (no output: clean), `GIT_REV_EXIT=0`, HEAD `9948b305b626243a8cbf69eb08788b658a390c1d` |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-103 > $L/submit-check-1.log 2>&1; echo EXIT=$? >> $L/submit-check-1.log` | `submit-check-1.log` | 0 (`RESULT: PASS - submit`; 5 PASS rows, 0 FAIL; its five ASK items are answered in the Self-check below) |

The commit row above is the report-only commit; the branch head the manifest
(`logs/proof.json`) names is the later docs-correction commit that carries this table, so no
product file is touched after the commit the manifest points at (there are no product files at
all).

## Self-check

**1. "The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
There is no product change, so there is nothing to revert: the verdict is FALSE-POSITIVE and this
report is the only file in the commit. The reproduction that drives the finding's exact scenario
(`logs/repro-test.patch`) PASSES on the unmodified tree (`logs/test-3.log`, `EXIT=0`). It has teeth:
it asserts `control::effectIdOf(chain.effects().front()) == second` after the sibling unload, that
the reused card's `spec().plugin` equals that id, and that the card's power click disables the
surviving device - if the finding's premise (a renumbering survivor) held, the first of those would
fail with the old id, and a stale `m_spec.plugin` would fail the second and the click.

**2. "The test is deterministic: no wall-clock timing, sleeps or races."** The slot uses only
synchronous registry commands (`plugin.unload`, `control.undo`), `QCoreApplication::processEvents()`
and `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` as the hook that runs the
panel's queued `0 ms` rebuild and the deferred deletes, and it reads ids from the engine instead of
hard-coding them. No timer interval is waited on and no elapsed time is asserted.

**3. "The fix is at the cause and complete: every caller and sibling checked."** No fix. Every
consumer of the captured spec was checked and agrees with the device: the header buttons
(`DeviceCard.cpp:244,290,302,315,387,430`), the action menu, which re-derives the address live
(`DeviceActionMenu.cpp:99-100` → `EffectDeviceMenu.cpp:202-208`), `DevicePanel::describe()`
(`DevicePanel.cpp:501`) and `DevicePanel::openGenericEditor()` (`:452`). The siblings of the
key concept are `cardKey`'s two call sites (`DevicePanel.cpp:331` instrument, `:372` effect) and the
other keyed widgets (`section:`, `meter:`, `macros:`, `chainadd:`, `mod:`) which carry no device id;
`devicePanelKey`/`cardKey` exist nowhere else in the tree.

**4. "No collateral damage: old projects and saved data still load as before."** No product code
changed, so save/load is byte-for-byte the same: `Effect::loadSettings`'s id restore
(`src/core/Effect.cpp:213`) and `EffectChain::loadSettings` are untouched, and the commit adds one
documentation file.

**5. "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it."** `src/core/Effect.cpp:60` allocates the id once; `include/Effect.h:139`
returns it unchanged; `docs/specs/SPEC-stable-ids.md:20` (R1) makes that the contract;
`src/core/EffectChain.cpp:307-347` removes a device without touching its siblings;
`src/core/ControlDeviceSupport.cpp:288-290` resolves `fx-<n>` by that id; and the observed run
(`logs/test-3.log`) shows `fx-4`/`fx-5` staying `fx-5` while the reused card names `fx-5`.

## Other findings (not fixed here)

1. **The Lua wrapper reports a positional `fx-<n>`, not the device's id.** `LuaEffect::id()`
   (`src/core/ScriptDawEffects.cpp:149-153`) returns `control::effectId(at)` where `at` is the
   device's *position* found at `:134-146`; the wrapper is constructed with the device's id
   (`src/core/ScriptDawBindings.cpp:294`) and the header documents `id()` as `"fx-<n>" inside its
   chain - the id plugin.* uses` (`include/ScriptDawBindings.h:160-161`). After an earlier device
   is unloaded, a script's `effect:id()` therefore names a different (or no) device than the
   `plugin.*` commands it is meant to match - the exact defect class
   `docs/specs/SPEC-stable-ids.md` exists to remove, in a different surface. Out of scope here.
2. **`tests/control-devices.py:94-102` depends on the undo renumbering.** It is consistent with the
   by-design behaviour recorded in AGENTS.md, but it is the only place that states it, and it does
   so in a comment; no action taken.
