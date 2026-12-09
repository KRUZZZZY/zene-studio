FALSE-POSITIVE

# Cluster new-p21-32: phase scope result can dereference an invalid window channel index

Finding: `src/gui/ControlCommandsMixerView.cpp:199` (historical line) -
`Engine::mixer()->mixerChannel(window->channel())` is used without bounds
validation, and `showPhaseScope` returns a window whose channel index is stale.

Verdict: FALSE-POSITIVE. `window->channel()` cannot be stale in the way the
finding needs. The window follows its channel by stable id and re-resolves the
index on every call; a deleted channel falls back to index 0, and index 0 (the
master) always exists while `Engine::mixer()` is non-null. No product code is
changed, so there is no regression test and no RED/GREEN run. This is a
claim-only closure: an independent QA should verify the cited code and contract.

## Evidence

**1. The dereference and its input.** The handler is `phaseScope()` at
`src/gui/ControlCommandsMixerView.cpp:293-314`. It resolves the requested
channel through `resolveMixerChannel()` (`:304-306`, typed `not_found` /
`invalid_args` on failure, `src/core/ControlMixerSupport.cpp:50-89`), refuses
when there is no main window (`:308`), then calls
`gui::showPhaseScope(index)` (`:309`) and reads
`Engine::mixer()->mixerChannel(window->channel())` (`:310`). There is no event
processing between the resolution, the show, and the read: the handler runs
synchronously on the UI thread (`ControlRegistry::runOnUiThread`,
`src/core/ControlRegistry.cpp:219-230`, dispatch at `:274`), so no channel can
be deleted in between.

**2. `channel()` re-resolves by stable id; a deleted channel falls back to 0.**
`PhaseScopeWindow` stores a channel *id*, not an index
(`m_channelId`, `include/PhaseScopeView.h:95`).
`PhaseScopeWindow::setChannel(int)` stores the id of the resolved channel
(`src/gui/PhaseScopeView.cpp:168-179`), and `PhaseScopeWindow::channel()`
returns `std::max(0, indexOfId(m_channelId))` (`:181-184`), where `indexOfId`
scans the live mixer by id and returns -1 when the id is gone (`:55-63`). So
the returned value is always either a live index (`0 <= i < numChannels()`) or
0. The same file documents the intent at `:189`: "followed by its id: a deleted
channel falls back to the master". This is the same id-based design already
accepted for `mixerViewState` in cluster new-p23-9 and for
`sendsOnFaders()` (`src/gui/MixerOverlays.cpp:121-129`, which likewise returns
-1 or a loop-proven in-range index).

**3. Index 0 always exists while the mixer exists.** `Mixer::Mixer()` creates
the master channel in its constructor (`src/core/Mixer.cpp:1106-1114`,
"create master channel"). `Mixer::clear()` deletes only while
`size() > 1`, always deleting index 1 (`:2668-2686`). The only other erasure
of `m_mixerChannels` is `Mixer::deleteChannel()` itself (`:1550`) and the
destructor's `pop_back` loop (`:1135-1140`), which runs only when the `Mixer`
object is being destroyed - after which `Engine::mixer()` is null and the
handler already returned `Busy` at `:295-298`. `Engine::destroy()` deletes the
mixer near the end of teardown (`src/core/Engine.cpp:118-121`), after the song
is cleared (`:114`), so no live command can observe an empty mixer.

**4. Every product caller of `Mixer::deleteChannel` keeps index 0.** Audited
this session (all `src/` callers):

| Caller | Guard |
| --- | --- |
| `mixer.remove_channel` (`src/core/ControlCommandsMixer.cpp:349-354`) | refuses index 0 ("the master channel ch-0 cannot be removed") |
| `bus.remove` (`src/core/ControlCommandsBus.cpp:152-174`) | refuses any channel without the bus flag; the master is never a bus (point 5) |
| `MixerView::deleteChannel` (`src/gui/MixerView.cpp:779`) | `index == 0` returns |
| `TrackFolder::~TrackFolder` / `releaseRouting` (`src/tracks/TrackFolder.cpp:168-172`, `:495-499`) | `> 0` and `< numChannels()` |
| Plugin-bus delete by id (`src/core/ControlCommandsPluginBuses.cpp:260-263`) | loop from `numChannels()-1` down to `i > 0` |
| Track-routing delete by id (`src/core/ControlTrackRouting.cpp:129-137`) | loop `i > 0` |
| Mixer-tools return removal (`src/core/ControlCommandsMixerTools.cpp:186-191`) | loop from `i = 1` |
| Transplant delete (`src/core/ControlProjectTransplantChannels.cpp:141-160`) | `indexOfChannelId` starts at 1; `index > 0` |
| Drum-rack unbuild (`src/core/ControlCommandsDrumRack.cpp:182-188`) | deletes only channels built by `addChannel()` (`:115-129`), which calls `createChannel()` first, so index >= 1 |
| DAW-project import trim (`src/core/DawProjectSession.cpp:325-331`, called at `:617` with `qMax(1, ...)`) | keeps at least one channel; "Never below one: the master is index 0" (`:324`) |
| DAW-project undo restore (`src/core/ControlCommandsDawProject.cpp:244-248`) | snapshot captured from index 0 (`:202`), loop stops at its size |
| Undo-of-create lambdas (`ControlCommandsBus.cpp:112-119`, `ControlCommandsMixer.cpp:295-302`, `ScriptDawEdit.cpp:201-210`) | delete only when `numChannels() > before`, i.e. the just-created last channel, index >= 1 |
| `Mixer::clear()` (`src/core/Mixer.cpp:2676-2679`) | deletes index 1 while `size() > 1` |

A loaded `trackfolder` with `mixch="0"` was the one historical path that could
delete the master; it is guarded now (`TrackFolder.cpp:168-172`, `:495-499`)
with regression `TrackFolderTest::aMalformedFolderChannelCannotDeleteTheMaster`
(`tests/src/core/TrackFolderTest.cpp:587-612`, cluster new-p23-8). With an
empty mixer impossible, `setChannel(0)` in the `PhaseScopeWindow` constructor
(`PhaseScopeView.cpp:150`) and the clamp at `:170` always name a real channel.

**5. The master can never become a deletable bus.** `bus.remove` deletes only
`isBus()` channels. The flag is set only on freshly created channels:
`Mixer::createBusChannel()` (`src/core/Mixer.cpp:1783-1807`, flag set on the
index `createChannel()` just returned), `buildReturn`
(`ControlCommandsMixerTools.cpp:155-167`, same shape), the transplant path
(`ControlProjectTransplantChannels.cpp:124-139`, existing-channel lookup starts
at 1 at `:127`, new channels come from `createChannel()`), and the project
loader, which skips `num <= 0` ("Zero is the master, which cannot be a bus",
`src/core/Mixer.cpp:2986-2990`). `MixerChannel::isBus()` defaults false
(`include/Mixer.h:255`, member `m_isBus` at `:413` in the constructor init
list) and `clearChannel()` resets it (`src/core/Mixer.cpp:2716`). The one
remaining theoretical hole is a hostile project file that assigns the master's
stable id (`ch-0`) to a second channel via `loadSettings` (`:3041-3046`):
`setId()` raises the counter past the loaded id (`src/core/Mixer.cpp:464-474`)
but does not check for collision with the master's existing id, so two channels
could share an id and `indexOfId` would return the first match. Even then the
result is a valid in-range index (the master), never an out-of-bounds read.
That adjacent hardening question is out of scope for this finding and is noted
under "Other findings" below.

**6. Null window.** `showPhaseScope()` can return nullptr only when
`getGUI()` or its main window is null (`src/gui/PhaseScopeView.cpp:224`). The
handler checks `controlMainWindow()` (`getGUI()->mainWindow()`,
`src/gui/ControlGuiSupport.cpp:51-55`) immediately before, on the same UI
thread, with no event processing in between - the same conclusion as cluster
new-p23-8. The result `channelIdOf(shown)` would also survive a null pointer
(`src/core/ControlVocabulary.cpp:173-176` returns an empty string), but `shown->m_name`
at `:312` would not; the guard makes that unreachable.

**7. Siblings.** The other window handlers in the same file follow the same
pattern and were checked: `window.input_meters` (`:352-358`) guards
`controlMainWindow()` before `showInputMeters()`, which always returns `s_open`
(never null, `src/gui/InputChannelMeters.cpp:147-157`). `window.mixer_view`'s
`mixerViewState()` already bounds its folded-channel read (`:221`) and uses the
id-resolving `sendsOnFaders()` (`:223-226`). The Mixer View menu path
(`src/gui/MixerWindows.cpp:273-275`) invokes the same `window.phase_scope`
handler, so there is no second path into `showPhaseScope()` (verified: the
only `src/` caller is this handler).

## What I did not do

No product code was changed, so no regression test was added and no RED/GREEN
cycle was run. Per the procedure, a not-real verdict skips the regression test.
Instead, the existing normal path was rebuilt and run to confirm the surface
the finding names works on this branch: `MixerMeteringTest` (which includes
`thePhaseScopeListensToTheChosenChannel` and `theMixerMenuOffersThePhaseScope`)
passed. A test that forced an empty mixer would have to break the
master-always-exists invariant first (e.g. calling `deleteChannel(0)`
directly), which proves nothing about production reachability.

## Commands run

All logs are in the LOG FOLDER
(`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-32.r1/logs/`).

| Step | Command | EXIT | Log |
|---|---|---:|---|
| Baseline build | `cmake --build build --target MixerMeteringTest -j4` | 0 | `build-1-baseline.log` |
| Baseline test | `ctest -R '^MixerMeteringTest$' --output-on-failure` (from `build/tests`) | 0 | `test-1-baseline.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-32` | 0 | `gates-1-feature-check.log` (8 PASS rows, 0 changed files) |

No other build or test was run. The gate run above was on the untouched tree
before this report was written; it is re-run after the commit and its result
recorded in the log folder (`gates-2-feature-check.log`).

## Files committed

- `docs/qwen-fixes-2026-10/cluster-new-p21-32.md` (this report; no product or test file changed)

## Other findings

- `Mixer::loadSettings` (`src/core/Mixer.cpp:3041-3046`) accepts a saved channel
  `id` without checking it against the master's id, so a crafted project could
  give two channels the same stable id. The consequence is ambiguity (the
  first match wins), not an invalid index, and it is outside this finding.
  Not fixed here.
- `Mixer::deleteChannel(int)` (`src/core/Mixer.cpp:1439`) still has no internal
  index-0 / in-range guard; it is safe only because every caller keeps index 0
  (table above). A future unguarded caller passing 0 on a one-channel mixer
  would empty the mixer. This is the same latent hardening question recorded
  in cluster new-p21-128 point 6. Not changed here: adding a guard inside
  `deleteChannel` is a behaviour change to a load-bearing core function and
  belongs in its own unit with a dedicated test.

## Self-check

- **Regression test FAILS without the fix and PASSES with it:** not applicable.
  The verdict is FALSE-POSITIVE and no product code changed, so there is no
  fix to revert. Procedure step 2 skips the regression test for a not-real
  verdict. The existing normal-path test `MixerMeteringTest` was rebuilt and
  run instead (EXIT 0, `test-1-baseline.log`).
- **Deterministic:** not applicable. No test was added or changed; the baseline
  run uses the existing registered test target as-is.
- **Fix at the cause and complete:** not applicable. No fix was made. Every
  caller and sibling was checked instead: all `Mixer::deleteChannel` product
  callers (table in point 4), all `setIsBus(true)` sites (point 5),
  `showPhaseScope`/`showInputMeters` null paths and the Mixer View menu entry
  (points 6-7), and the `window.mixer_view` state reads in the same file.
- **No collateral damage:** no product code changed, so no behaviour changed.
  Old projects and saved data load exactly as before.
- **Evidence for FALSE-POSITIVE:** `PhaseScopeWindow::channel()` re-resolves by
  stable id and falls back to 0 (`src/gui/PhaseScopeView.cpp:55-63, 181-184`);
  the master always exists (`src/core/Mixer.cpp:1106-1114`, `:2668-2686`);
  every deleter keeps index 0 (table, point 4); the handler's null-window guard
  (`src/gui/ControlCommandsMixerView.cpp:308`) precedes the show on the UI
  thread. Same pattern accepted in clusters new-p21-128 and new-p23-9.
- **Audio thread / undo / commands:** no code changed. No control command was
  added (the snapshot canary is untouched), no undo behaviour changed, and
  nothing new runs on the audio thread.
- **Portability:** no code changed.
- **Gates:** `feature_check.py` EXIT 0 (8 PASS rows) on the untouched tree;
  re-run after the commit, see `gates-2-feature-check.log`.
- **GUI screenshot:** not required - no file under `src/gui` was changed.
- **Completion check (`submit_check.py`):** run after the commit; output in
  the LOG FOLDER (`submit-check-1.log`). Any FAIL it reports is answered here
  with evidence; see that log.
