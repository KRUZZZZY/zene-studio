FIXED

# Cluster new-p15-80: Track-view destruction dereferences a model that may already be gone

new-p15-80: FIXED

## Verdict and evidence (REAL, residual after the earlier null guard)

The reported crash was already guarded on this branch: `src/gui/tracks/InstrumentTrackView.cpp`
(pre-fix) checked `model()` for null before `delete track->m_midiPort.m_readablePortsMenu`
(commit `b9b2013e98`, Q050-317.1), and `ModelView` holds the model in a `QPointer`
(`include/ModelView.h:82`), so a destroyed track reads as null, not stale. That guard stopped the
SIGSEGV but left the second half of the finding open, and the guard's own claim ("when the track is
gone its menus are gone with it") is false:

- `QMenu::addMenu(QMenu*)` does not take ownership of the submenu (Qt 6.12 docs, qmenu.html
  `addMenu`), i.e. the two `MidiPortMenu`s created at `InstrumentTrackView.cpp:105-108` (pre-fix)
  stay parentless. Verified empirically this session with a standalone Qt6 program: after
  `parent->addMenu(sub)`, `sub->parent()` is still null, and deleting the parent leaves the submenu
  alive.
- `MidiPort::~MidiPort()` (`src/core/midi/MidiPort.cpp:132-144`) unsubscribes and unregisters the
  port; it does not delete either menu. The view destructor was the only deleter.
- So on the track-first order (a closed view's deferred `WA_DeleteOnClose` deletion runs after its
  track died - document replacement, undo/checkpoint restore, track removal) the guarded destructor
  returned early and leaked both menus on every non-raw-MIDI system. On the view-first order it
  deleted the menus but left the surviving track's `m_midiPort.m_*PortsMenu` fields dangling
  (`InstrumentMidiIOView` reads them at `src/gui/instrument/InstrumentMidiIOView.cpp:183-187`).

RED run on the unmodified product code (logs/test-1.log): the new track-first case failed with
`'readable.isNull()' returned FALSE. (the readable MIDI port menu was leaked when its view
outlived its track)` and the view-first case failed with
`'track->midiPort()->m_readablePortsMenu == nullptr' returned FALSE`. No crash: the earlier guard
holds, which is exactly the residual defect.

## Fix

The finding's suggested shape: keep safe menu pointers independent of the model.

- `include/InstrumentTrackView.h:124-125`: the view now holds
  `QPointer<MidiPortMenu> m_readablePortsMenu / m_writablePortsMenu` (complete type included via
  `MidiPortMenu.h`), with a comment recording why (parentless menus, `~MidiPort` does not delete
  them, the view is their only deleter).
- `src/gui/tracks/InstrumentTrackView.cpp:107-116`: the constructor creates a port menu only if the
  port does not already carry one (adopt instead of overwrite-and-leak).
- `src/gui/tracks/InstrumentTrackView.cpp:142-143`: both branches' end captures the port's menu
  pointers into the view's own members.
- `src/gui/tracks/InstrumentTrackView.cpp:191-220`: the destructor deletes the menus through its
  own members in both orders, with no early return; if the model is still alive it first clears the
  track's fields when they still name these menus, so a surviving track never dangles. `m_window`
  is still deleted first, so the instrument window (and its MIDI-IO buttons referencing the menus)
  is gone before the menus are.

Siblings checked: `~SampleTrackView` (`src/gui/tracks/SampleTrackView.cpp:145-153`) does not read
its model; `~PatternTrackView` (`src/gui/tracks/PatternTrackView.cpp:58-65`) already keeps its own
member and a `value()` registry read - the same pattern this fix follows. `~TrackView` is defaulted
(`include/TrackView.h:72`). `InstrumentMidiIOView::modelChanged()` dereferences `castModel<MidiPort>()`
without a null check, but no caller calls `setModel(nullptr)`/`unsetModel()` on it (searched); noted
under Other findings, not changed here. No audio-thread code is touched (GUI destructor only), no
command was added, no undo behaviour changes, and saved projects are unaffected (the menus are
runtime-only objects, never serialized).

## Regression test

`tests/src/gui/TrackViewDeferredLifetimeTest.cpp` (existing file for this area), three new slots,
no sleeps or wall-clock waits - deferred deletion is driven by `sendPostedEvents` via the file's
existing `runEvents()` helper:

- `midiPortMenusAreDeletedWhenTheViewOutlivesItsTrack` (line 262): installs the two menus on an
  instrument track before its queued view is built (via the public `InstrumentTrack::midiPort()`
  accessor, `include/InstrumentTrack.h:286`), deletes the track, runs the deferred view deletion,
  and asserts both `QPointer` observers are null. Round 2 replaces the round-1 single resulting
  screenshot (a fresh substituted track, which the reviewer rightly rejected) with the staged
  sequence below; the machine-checked assertions are unchanged.
- `midiPortMenusAreDeletedWhenTheViewDiesFirst` (line 289): removes and deletes the view while the
  track lives; asserts the menus are gone and the track's own pointers are null.
- `anInstrumentTrackWithoutPortMenusCanDieBeforeItsView`: the null-menu (raw client) path.

Test matrix: normal path = view-first case; failure path = track-first case; exhaustion/null path =
no-menus case; reconfiguration (document replacement) = track-first order, the same order
`project.new_document` and checkpoint restore produce; audio thread = untouched (no process/render
code changed); platforms = `QPointer<MidiPortMenu>` with the complete type included, no Qt-6-only API.

GUI proof (round 2 sequence, logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-80.r2/logs/proof-final/`): with
`ZENE_GUI_PROOF_DIR` set, the track-first case names its track `MenuLifetimeTrack` and captures the
main window through the product's own `window.screenshot` command at each stage of the actual
sequence it drives - stage 1 `trackview-menus-1-before-deletion.png` (sha256
`dd3ca0f87fdee1eb921a217bdd3026dbd9a76770a0a7f52d6adeb72006184c95`): the
`MenuLifetimeTrack` row present in the arranger with both menus alive; stage 2
`trackview-menus-2-track-deleted-view-pending.png` (sha256
`a889e159455e14f4580c066fce2b618c678157860b5516668c1950dfd7a966c5`): the track deleted, its row
closed, deferred view deletion not yet run; stage 3
`trackview-menus-3-after-deferred-deletion.png` (sha256
`ab24f0ae8232449ac5070bfa02615012b7d2d19c6d492c766b49f1384a2c85e4`): after the deferred
`~InstrumentTrackView` ran (menus destroyed - asserted by the `QPointer` observers between stages
2 and 3; menu destruction itself has no pixels), the row is gone and the arranger is responsive,
with no fresh track substituted. All three images were opened and inspected this session. A popup-
menu stage was tried in round 2 and dropped: the offscreen window grab does not composite the
popup top-level, so it showed nothing. Driver commands are recorded in proof.json's screenshot
`note` fields. Round-1 single-screenshot evidence (`logs/proof-shots-green/...` in the r1 log
folder) is superseded by this sequence.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-80.r1/logs)

| step | command | EXIT |
|---|---|---|
| RED build (first attempt, compile error: `m_midiPort` is private, fixed by using `midiPort()`) | `cmake --build build --target TrackViewDeferredLifetimeTest -j4 > logs/build-1.log 2>&1` | 2 |
| RED build | `cmake --build build --target TrackViewDeferredLifetimeTest -j4 > logs/build-2.log 2>&1` | 0 |
| RED test | `ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-1.log 2>&1` (from build/tests) | 8 (2 FAIL lines quoted above; 9 passed, 2 failed) |
| GREEN build | `cmake --build build --target TrackViewDeferredLifetimeTest zene -j4 > logs/build-3.log 2>&1` | 0 |
| GREEN test (with ZENE_GUI_PROOF_DIR) | `ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-2.log 2>&1` | 0 (Passed) |
| 4b revert | `git diff -- include/InstrumentTrackView.h src/gui/tracks/InstrumentTrackView.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b red build | `cmake --build build --target TrackViewDeferredLifetimeTest -j4 > logs/build-4-reverted.log 2>&1` | 0 |
| 4b red test | `ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-3-reverted.log 2>&1` | 8 |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b green build | `cmake --build build --target TrackViewDeferredLifetimeTest zene -j4 > logs/build-5-restored.log 2>&1` | 0 |
| 4b green test (with ZENE_GUI_PROOF_DIR=logs/proof-shots-green) | `ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-4-restored.log 2>&1` | 0 (Passed, screenshot regenerated) |
| related header users build | `cmake --build build --target HybridTrackRoleGuiTest MixerMeteringTest -j4 > logs/build-6-related.log 2>&1` | 0 |
| related header users test | `ctest -R "HybridTrackRoleGuiTest\|MixerMeteringTest" --output-on-failure > logs/test-5-related.log 2>&1` | 0 (2 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1` | 0 (all 8 gates PASS) |

Round-2 commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-80.r2/logs`;
product code unchanged from round 1, test proof restaged - the fix.patch below is regenerated
against base `8e48d6bd35` because the product change is already committed):

| step | command | EXIT |
|---|---|---|
| staged-sequence build | `cmake --build build --target TrackViewDeferredLifetimeTest -j4 > logs/build-1.log 2>&1` | 0 |
| staged-sequence GREEN run (ZENE_GUI_PROOF_DIR=logs/proof-sequence, popup stage tried) | `ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-1.log 2>&1` | 0 |
| final-sequence build (popup stage removed) | `cmake --build build --target TrackViewDeferredLifetimeTest -j4 > logs/build-2.log 2>&1` | 0 |
| final-sequence GREEN run (ZENE_GUI_PROOF_DIR=logs/proof-final) | `ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-2.log 2>&1` | 0 |
| 4b revert | `git diff 8e48d6bd35 -- include/InstrumentTrackView.h src/gui/tracks/InstrumentTrackView.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b red build | `cmake --build build --target TrackViewDeferredLifetimeTest -j4 > logs/build-3-reverted.log 2>&1` | 0 |
| 4b red test | `ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-3-reverted.log 2>&1` (from build/tests) | 8 (same 2 FAIL lines; 9 passed, 2 failed) |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b green build | `cmake --build build --target TrackViewDeferredLifetimeTest zene -j4 > logs/build-4-restored.log 2>&1` | 0 |
| 4b green test (screenshots regenerated into logs/proof-final) | `ZENE_GUI_PROOF_DIR=.../proof-final ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-4-restored.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1` | 0 (all 8 gates PASS) |

Round-2 reviewer point 2 (untracked `Testing/`): no `Testing/` exists at the worktree root and
`git status` is clean (verified this session); the stray `build/Testing/` from a root-level ctest
invocation was removed (`rm -rf build/Testing`, exit 0) and ctest is run only from `build/tests`
thereafter, as the log commands above show.

Registration: appended cluster lines for `src/gui/tracks/InstrumentTrackView.cpp` and
`include/InstrumentTrackView.h` to `tests/upstream-modifications.txt` (ends with a newline,
verified). No new product file, so no `tests/fork-sources.txt` change.

## Self-check

Answers to submit_check's ASK items, with evidence:

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Yes. Reverted (`git apply -R logs/fix.patch`, product files only): build exit 0
   (logs/build-4-reverted.log), `ctest -R TrackViewDeferredLifetimeTest` exit **8**
   (logs/test-3-reverted.log; FAIL lines: readable menu leaked, track menu pointer not null).
   Restored (`git apply logs/fix.patch`): build exit 0 (logs/build-5-restored.log), same ctest
   exit **0** (logs/test-4-restored.log, "Passed"). The initial RED on the unmodified tree was
   also exit 8 (logs/test-1.log). Round 2 repeated the identical proof with the restaged test:
   reverted exit **8** (r2 logs/test-3-reverted.log), restored exit **0**
   (r2 logs/test-4-restored.log); the `QPointer` menu-lifetime assertions are unchanged.
2. **The test is deterministic: no wall-clock timing, sleeps or races (name the seam).**
   Yes. No sleeps, timers or waits are added. The seam is the file's existing `runEvents()`
   helper (`QCoreApplication::sendPostedEvents` + deferred-delete posted events +
   `processEvents()`), which drives the queued view build and the deferred
   `WA_DeleteOnClose` deletion synchronously in the test thread. Menu lifetime is observed
   through `QPointer<MidiPortMenu>` guards, not timing. Menus are installed before the queued
   view build through the public `InstrumentTrack::midiPort()` accessor
   (`include/InstrumentTrack.h:286`), so the case does not depend on the host MIDI client.
3. **The fix is at the cause and complete: every caller and sibling checked.**
   Yes. The cause is ownership: the menus are parentless (`QMenu::addMenu(QMenu*)` takes no
   ownership - verified empirically and in the Qt 6.12 qmenu.html docs) and `~MidiPort()` does
   not delete them (`src/core/midi/MidiPort.cpp:132-144`), yet the only deleter reached them
   through a maybe-dead model. Fix keeps the pointers in the view
   (`include/InstrumentTrackView.h:124-125`, captured at
   `src/gui/tracks/InstrumentTrackView.cpp:142-143`, deleted at `:191-220`). Siblings checked:
   `~SampleTrackView` reads no model (`src/gui/tracks/SampleTrackView.cpp:145-153`);
   `~PatternTrackView` already uses its own member + `value()` lookup
   (`src/gui/tracks/PatternTrackView.cpp:58-65`); `~TrackView` is defaulted
   (`include/TrackView.h:72`); the other consumer of the menus,
   `InstrumentMidiIOView` (`src/gui/instrument/InstrumentMidiIOView.cpp:183-187`), only reads
   the track pointers at model-set time, and the destructor still deletes `m_window` first, so
   its buttons are destroyed before the menus. Related header-user tests
   (HybridTrackRoleGuiTest, MixerMeteringTest) pass, exit 0 (logs/test-5-related.log).
4. **No collateral damage: old projects/saved data, limits.**
   Yes. No serialized format, save/load path or project schema is touched; the menus are
   runtime-only `QMenu` objects created at view construction exactly as before (only adoption
   of an already-present menu was added). No limit or check was added, so no legitimate caller
   can be newly refused. No command was added (`ControlCommandsSnapshot` canary untouched), no
   undo behaviour changes, and nothing on the audio thread changed (constructor/destructor are
   GUI-thread only; no allocation/lock/log added to any process/render path). The full
   existing TrackViewDeferredLifetimeTest family passes with the fix (exit 0), and
   feature_check reports all 8 gates PASS (exit 0, logs/feature-check-1.log).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - verdict is FIXED (residual
   REAL defect after the earlier null guard; see Verdict section for the file:line evidence:
   `include/ModelView.h:82`, `src/core/midi/MidiPort.cpp:132-144`, Qt qmenu.html `addMenu`).

- No skipped/weakened tests added: no QSKIP/QEXPECT_FAIL anywhere in the new cases.
- CCN: feature_check complexity gate passes ("no new item in your files"); each new test slot and
  helper is a short straight-line sequence.
- submit_check run 1 (before these explicit answers): RESULT PASS - submit, with the five ASK
  items above (logs/submit-check-1.log, exit 0).

## Other findings

- `src/gui/instrument/InstrumentMidiIOView.cpp:165-189` `modelChanged()` dereferences
  `castModel<MidiPort>()` unchecked. No current caller detaches its model, so this is latent, not
  the reported defect; left alone in this unit.
- The pre-fix destructor comment claimed "when the track is gone its menus are gone with it";
  `~MidiPort()` never deleted them. Corrected as part of this fix's comment at
  `InstrumentTrackView.cpp:191-205`.
