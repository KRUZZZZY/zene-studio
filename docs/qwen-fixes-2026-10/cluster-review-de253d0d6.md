ALREADY-FIXED

# Cluster review-de253d0d6 — the mixer refresh reads the selected channel's id from the selected strip's index

Finding (Luna patrol, `src/gui/MixerView.cpp`, line 0): `refreshDisplay()` dereferenced the old
selected view's `mixerChannel()->id()` after the model had changed; that resolves the strip's
*index* at call time, so it selected the wrong identity after a remove/reorder, and dereferenced a
null `mixerChannel()` after the last selected row was removed. The finding asks for the selection
to be preserved by identity (or a retained stable id), for a deleted selection to be handled
safely, and for regressions on middle reorder/remove and last-selected-row removal.

## Verdict: ALREADY-FIXED on this branch (fixed by `2cf022bec4`, ancestor of `HEAD` `8e48d6bd35`)

The branch was cut from the train tip `8e48d6bd35`, and the fix for this finding is already in that
history — `git log -1 2cf022bec4` prints `fix(rework de253d0d6): the mixer selection was read
through the view's index after model changes`, `git merge-base --is-ancestor 2cf022bec4 HEAD`
exits 0 (prints `YES`), and `git log -S'm_selectedChannelId' -- src/gui/MixerView.cpp
include/MixerView.h` lists that commit and nothing else. The current code no longer reads the
selected strip at all:

| Evidence | Where |
|---|---|
| the cached id is read *before* any view is deleted: `const int selectedId = m_selectedChannelId;` (the old code was `m_currentMixerChannel->mixerChannel()->id()`) | `src/gui/MixerView.cpp:472` |
| after the rebuild the selection is the strip whose channel *id* equals it; `selected` starts at 0, i.e. Master, so an id that no longer exists falls back safely and never dereferences a dead view | `src/gui/MixerView.cpp:499-505` |
| the id is taken when the channel is selected, while the view's index is still current: `m_selectedChannelId = selected != nullptr ? selected->id() : -1;` | `src/gui/MixerView.cpp:716-723` (the write is line 722) |
| the member and its contract: "The view only knows an index, and a model change (a removal, a reorder) moves the index; this id is what the selection follows." | `include/MixerView.h:184-186` |
| `id()` is a *stable* identity, not the index: assigned once per channel from the project-scoped `ProjectIds` allocator, and it never changes while the channel lives | `include/Mixer.h:270` (`int id() const { return m_id; }`), `include/Mixer.h:359-366` (the comment), `src/core/Mixer.cpp:390-427` (`m_id( ProjectIds::allocate() )`, line 427) — the id is **not** reused from an index, so caching it is not the "same faulty identity approach" the finding worried about |
| every selection goes through the one write: `m_currentMixerChannel` is assigned only in `setCurrentMixerChannel()`; all other callers (keyboard arrows, the Return button, the strip's press handlers, the track views' channel LCD, the filter) call that function | `src/gui/MixerView.cpp:251, 299, 505, 821, 970, 981, 1010-1016`; callers in `src/gui/MixerChannelView.cpp:272, 279, 295, 358, 379, 578`, `src/gui/tracks/InstrumentTrackView.cpp:261`, `src/gui/tracks/SampleTrackView.cpp:269`, `src/gui/widgets/MixerChannelLcdSpinBox.cpp:54` |

About `c42062354` (named in the finding as "the same faulty identity approach"): that commit added
`channelOrderSignatureOf()` (`src/gui/MixerView.cpp:536-547`), which concatenates `mixerChannel(i)->id()`
for each *model* index — an identity comparison over the model, not a read through a stale view — and
made `syncWithMixer()` rebuild when that signature changes (`:563-567`). Its `deleteChannel` hunk only
records the new signature after the view has renumbered its own list (`:775-826`), which stays
consistent because that path moves the views itself. It is not the defect this finding describes;
the defect was in `refreshDisplay()`, and `2cf022bec4` removed it.

## The reported defect reproduced, then disproved, in this worktree (this session)

`logs/prefix-revert.patch` is `git diff 2cf022bec4^ 2cf022bec4 -- src/gui/MixerView.cpp
include/MixerView.h` (41 lines, product hunks only, no tests). Reversing it puts back exactly the
line the finding names, `const int selectedId = m_currentMixerChannel != nullptr ?
m_currentMixerChannel->mixerChannel()->id() : -1;` (`src/gui/MixerView.cpp:472` again), and
re-applying it puts the fix back. All commands below were run from this worktree; logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/review-de253d0d6.r1/logs/`.

Baseline with the fix in place (before touching anything):

```
cmake --build build --target zene MixerSelectionIdentityTest -j4   > logs/build-1.log   EXIT=0
cd build/tests && ctest -R '^MixerSelectionIdentityTest$' --output-on-failure > logs/test-1.log  EXIT=0   (100% tests passed out of 1)
```

RED — the fix reverted (`git apply -R logs/prefix-revert.patch`, **EXIT=0**):

```
cmake --build build --target zene MixerSelectionIdentityTest -j4  > logs/build-2.log  EXIT=0
cd build/tests && ctest -R '^MixerSelectionIdentityTest$' --output-on-failure > logs/test-2.log  EXIT=8
  FAIL!  : MixerSelectionIdentityTest::aRemovalBeforeTheSelectedChannelKeepsTheSelection()
           Actual (selectedName()): "Last"   Expected (QStringLiteral("Chosen")): "Chosen"
           Loc: [../../tests/src/gui/MixerSelectionIdentityTest.cpp(168)]
  then: Received signal 11 (SIGSEGV) ... at instruction address 0x…aa2, accessing address 0x…648c
        0x… <lmms::gui::MixerView::refreshDisplay()+66>:  mov 0x648c(%rax),%r15d
        removingTheSelectedLastChannelFallsBackToMaster function time: 17ms
  (1 of 1 test failed, SEGFAULT)
```

The three cases the finding asks for, each run alone against that same pre-fix binary:

```
./MixerSelectionIdentityTest aRemovalBeforeTheSelectedChannelKeepsTheSelection  > logs/test-2b.log  EXIT=1
  FAIL!  Actual "Last"  Expected "Chosen"  (MixerSelectionIdentityTest.cpp(168))
./MixerSelectionIdentityTest removingTheSelectedLastChannelFallsBackToMaster     > logs/test-2c.log  EXIT=139
  Received signal 11 (SIGSEGV) ... MixerView::refreshDisplay()+66: mov 0x648c(%rax),%r15d
./MixerSelectionIdentityTest aReorderKeepsTheSelectedChannelSelected              > logs/test-2d.log  EXIT=1
  FAIL!  Actual "Reorder A"  Expected "Reorder B"  (MixerSelectionIdentityTest.cpp(208))
```

GREEN — the fix re-applied (`git apply logs/prefix-revert.patch`, **EXIT=0**):

```
cmake --build build --target zene MixerSelectionIdentityTest -j4  > logs/build-3.log  EXIT=0
cd build/tests && ctest -R '^MixerSelectionIdentityTest$' --output-on-failure > logs/test-3.log  EXIT=0   (100% tests passed out of 1)
./MixerSelectionIdentityTest aRemovalBeforeTheSelectedChannelKeepsTheSelection  > logs/test-3b.log  EXIT=0
./MixerSelectionIdentityTest removingTheSelectedLastChannelFallsBackToMaster     > logs/test-3c.log  EXIT=0
./MixerSelectionIdentityTest aReorderKeepsTheSelectedChannelSelected              > logs/test-3d.log  EXIT=0
```

So the tests the finding asks for exist, and they prove the defect: without the fix the middle
remove selects the wrong strip (`"Last"` instead of `"Chosen"`), the reorder stays on the number
(`"Reorder A"` instead of `"Reorder B"`), and the last selected row is removed while
`refreshDisplay()` dereferences a null `mixerChannel()` — the exact crash the finding predicts
(`SIGSEGV`, `EXIT=139`). With the fix all three pass, and the selection falls back to Master
(`MixerSelectionIdentityTest.cpp:174-191`).

The tests are `tests/src/gui/MixerSelectionIdentityTest.cpp`, registered in `tests/CMakeLists.txt`
and `tests/fork-sources.txt` by the same commit:

| Case | Test | Line |
|---|---|---|
| middle remove (a channel before the selected one) | `aRemovalBeforeTheSelectedChannelKeepsTheSelection` | `tests/src/gui/MixerSelectionIdentityTest.cpp:153` |
| last selected row removed | `removingTheSelectedLastChannelFallsBackToMaster` | `tests/src/gui/MixerSelectionIdentityTest.cpp:174` |
| middle reorder (same count) | `aReorderKeepsTheSelectedChannelSelected` | `tests/src/gui/MixerSelectionIdentityTest.cpp:193` |

## Test matrix (as required before deciding)

- **Normal path.** Select strip *k*, change the model, let the view sync: the same channel stays
  selected by id. Covered (`:153`, `:193`) and green.
- **Failure path.** The selected channel is gone: `selected` stays 0 and `setCurrentMixerChannel(0)`
  selects Master; `setCurrentMixerChannel` is bounds-checked (`src/gui/MixerView.cpp:1010-1016`), so
  an empty or one-strip list cannot index past the end. Covered (`:174`) and green.
- **Exhaustion.** Deleting down to Master alone: `clear()` loops `deleteChannel(i)` for every strip
  (`src/gui/MixerView.cpp:1019-1027`), each call clamps `selLine` to `size()-1`
  (`:809-821`) and the final `refreshDisplay()` finds no id and selects Master. Exercised by the GUI
  tests' `cleanupTestCase`/`clear()` paths; no separate case was added because no behaviour changed.
- **Reconfiguration.** A project load calls `refreshDisplay()` from `Song::restoreState`
  (`src/core/Song.cpp:2215`) after `Mixer::restoreState` has cleared and refilled the channels; the
  cached id either matches a channel of the new project or matches nothing, and the latter falls
  back to Master — no view is dereferenced on that path.
- **Audio thread.** Nothing in this area runs on the audio thread: `MixerView` is GUI-only,
  `m_selectedChannelId` is a plain `int` written and read on the GUI thread, and the removal that
  triggers a rebuild (`Mixer::deleteChannel`, `src/core/Mixer.cpp:1439-1588`) happens on the control
  thread at a period boundary (`requestChangeInModel`/`doneChangeInModel`). No allocation, lock,
  wait, log or signal was added to a per-period path by the fix.
- **Platforms.** The fix and its test use no Qt-6-only API (no `QString::midRef`), no `windows.h`
  macro names and no `std::filesystem`; the test runs offscreen (`QT_QPA_PLATFORM=offscreen`) and
  does not set `LMMS_PLUGIN_DIR`.

## Self-check

Answers to the pre-submit check's ASK items, each with the evidence above.

- **The regression test FAILS with the product change reverted and PASSES with it.** Delivered
  regression: `tests/src/gui/MixerSelectionIdentityTest.cpp:153, :174, :193`. With
  `git apply -R logs/prefix-revert.patch` in place (EXIT=0), the rebuild was EXIT=0 (`logs/build-2.log`)
  and `ctest -R '^MixerSelectionIdentityTest$' --output-on-failure` gave **EXIT=8** (`logs/test-2.log`:
  `Actual "Last" / Expected "Chosen"`, then `SIGSEGV` in `MixerView::refreshDisplay()+66`); run alone
  the three cases gave **EXIT=1**, **EXIT=139** and **EXIT=1** (`logs/test-2b.log`, `test-2c.log`,
  `test-2d.log`). After `git apply logs/prefix-revert.patch` (EXIT=0), the rebuild was EXIT=0
  (`logs/build-3.log`) and the same ctest gave **EXIT=0** (`logs/test-3.log`), each case alone
  **EXIT=0** (`logs/test-3b.log`, `test-3c.log`, `test-3d.log`). The verdict is ALREADY-FIXED, so the
  product hunk reverted for this proof is commit `2cf022bec4`'s, not a hunk of mine: this branch
  changed no product file.
- **The test is deterministic.** It calls `syncWithMixer()` directly — the same seam the 500 ms
  timer uses (`src/gui/MixerView.cpp:328-331`) — and `Engine::mixer()->deleteChannel()` /
  `moveChannelLeft()` synchronously; `Mixer::deleteChannel` emits `channelDeleted`, which the view
  handles in `engineDeletedChannel()` (`src/gui/MixerView.cpp:557-561`). There is no sleep, no wall
  clock, no tolerance window and no second thread; the assertions compare the selected strip's
  *name* (`MixerSelectionIdentityTest.cpp:64-70`) and its `channelIndex()`.
- **The fix is at the cause and complete.** The cause was `refreshDisplay()` reading identity through
  the selected view's index; it now reads a retained stable id taken at selection time
  (`src/gui/MixerView.cpp:472`, `:716-723`). Every caller of `refreshDisplay()` goes through the same
  cached value: the 500 ms sync and the shell/mode-bar signals go through `syncWithMixer()`
  (`:563-567`), `engineDeletedChannel()` (`:557-561`), `MixerView::clear()` (`:1019-1027`) and
  `Song::restoreState` (`src/core/Song.cpp:2215`). Every write of the selection is the single
  function listed above; `m_selectedChannelId` has no other writer. The sibling mechanism
  (`m_channelOrderSignature`, `:536-547`) compares model ids, not stale views, and was left alone.
- **No collateral damage.** No serialisation, project-load, command, undo or model code was touched
  by this cluster (no product file changed at all): old projects load through `Mixer::loadSettings`,
  which sets each channel's `m_id` from the file (`include/Mixer.h:359-366`), exactly as before.
  The mixer GUI family still passes: `cmake --build build --target MixerModesTest
  MixerSendsOnFadersTest MixerPinnedStripsTest MixerZonesTest MixerStripFeaturesTest
  MixerLatencyTextTest MixerStripTest MixerToolsTest MixerPopOutFitTest MixerMeteringTest -j4`
  **EXIT=0** (`logs/build-4.log`) and `ctest -R
  '^(MixerSelectionIdentityTest|MixerModesTest|MixerSendsOnFadersTest|MixerPinnedStripsTest|MixerZonesTest|MixerStripFeaturesTest|MixerLatencyTextTest|MixerStripTest|MixerToolsTest|MixerPopOutFitTest|MixerMeteringTest)$'
  --output-on-failure` **EXIT=0**, `100% tests passed out of 11` (`logs/test-4-family.log`). No
  limit or check was added, so no other caller can be newly rejected.
- **ALREADY-FIXED evidence.** `src/gui/MixerView.cpp:472` (the retained id, not the view),
  `src/gui/MixerView.cpp:499-505` (identity scan, Master fallback), `src/gui/MixerView.cpp:716-723`
  (the id taken while the index is current), `include/MixerView.h:184-186` (the contract),
  `include/Mixer.h:270` and `src/core/Mixer.cpp:427` (the id is a per-channel stable id from
  `ProjectIds`, not an index) — plus the RED/GREEN runs above, which show the defect present without
  `2cf022bec4` and absent with it.
- **Undo / control commands.** No control command was added, changed or removed and no undo step was
  touched; `m_selectedChannelId` is view state that is not serialised or undone. The
  ControlCommandsSnapshot canary is unmoved (no command file in the diff).
- **Registration and gates.** No product file changed in this cluster; the files the earlier fix
  touched are already registered — `include/MixerView.h` and `src/gui/MixerView.cpp` in
  `tests/upstream-modifications.txt`, the test in `tests/fork-sources.txt` and
  `tests/CMakeLists.txt`. `feature_check.py` reports **PASS** 8/8 with **EXIT=0**
  (`logs/gates-1.log`, `base 8e48d6bd3, 0 changed files`).
- **GUI evidence.** No `src/gui` change by this cluster, so no screenshot or recording artifact: the
  product fix predates this branch, and the report changes no widget, entry point or label. The
  behaviour is proven by the GUI test binary that drives `MixerView` itself (the assertions run
  inside a real `MainWindow` created by `guitest::startGui`).
- **What is not verified here.** The wider ctest family (`MixerBusFreezeTest`,
  `MixerConcurrencyTest`, `MixerOrderByTracksTest`, the remaining core mixer suites and the
  `CiD3e29f18…` script gate) was not rebuilt in this session; the GUI half of the family was
  (11/11, EXIT=0). TSan does not run on this box, so the threading statements above are from the
  code's structure (GUI-thread int, control-thread removal at a period boundary), not measured.

## Other findings

- The commit message of `2cf022bec4` says the last-row case "passes on HEAD too (the stale read
  happens to land on Master)". That is not what this session measured: without the fix that case
  dereferences a null `mixerChannel()` and dies with `SIGSEGV` (EXIT=139, `logs/test-2c.log`). The
  message understates its own test; nothing to change in the code.
- `docs/bunny-fixes-2026-10-05/gui/batch-09.md:47-49` describes the older
  `setCurrentMixerChannel(0)`-on-every-rebuild behaviour; it is a dated record, left as written.
- `MixerView::addNewChannel()` assumes its own view list is in step with the model:
  `int newChannelIndex = mix->createChannel();` is followed by a `push_back()` of one view and then
  `m_mixerChannelViews[newChannelIndex]` (`src/gui/MixerView.cpp:451-455`). If a channel was created
  behind the view's back (a script or the control socket; the class comment at
  `include/MixerView.h:120-126` says such a channel is invisible until the next sync), the model index
  is ahead of the view count and those two lookups read past the end of the vector. Not fixed here:
  it is not selection identity and this cluster changes no product code.
