FIXED

# cluster new-p21-79 - storeEntries dereferenced Engine::getSong() with no song

## Decision: REAL

The code was exactly as the finding described. `storeEntries` ended with an unguarded
`Engine::getSong()->setModified();` (`src/gui/ControlCommandsViewMemory.cpp:177` before this
commit; `:180` after the fix is the guarded form). It was the only `Engine::getSong()` read in
that file (scoped search for `getSong`), and both of its callers reach it:

| caller | line after the fix | when it calls storeEntries |
| --- | --- | --- |
| `saveEntry` (`location.save` / `selection.save`) | `src/gui/ControlCommandsViewMemory.cpp:215` | when the list really changed |
| `removeEntry` (`location.remove` / `selection.remove`) | `src/gui/ControlCommandsViewMemory.cpp:242` | on every removal |

The no-song state is reachable for these commands, not just theoretical:

- They are GUI commands: `guiCommand()` sets `requiresEngine = false` (`src/gui/ControlGuiSupport.cpp:34-43`), and the
  local `add()` helper (`src/gui/ControlCommandsViewMemory.cpp:378-387`) keeps that flag. So the
  registry's engine gate does not cover them: `ControlRegistry::dispatch` refuses only
  `cmd->requiresEngine` when `engineAddressable()` is false (`src/core/ControlRegistry.cpp:275-289`,
  `isEngineReady()` at `:175-178`).
- The control socket is opened before the song exists: `src/core/main.cpp:1453-1471` creates and
  listens on the socket, `Engine::init()` runs at `:1479` (and `:1628` in the script path). The
  comment at `:1453-1456` says commands that need the model answer the typed `busy`; these four are
  not among them, so a client that connects during startup can send `location.save` and reach
  `storeEntries` with `Engine::getSong() == nullptr`.
- `Engine::getSong()` is a bare pointer read (`include/Engine.h:71-74`); `Engine::destroy()` nulls it
  with `deleteHelper(&s_song)` (`src/core/Engine.cpp:113-124`).
- The rest of the path already tolerates no song, which is why the null check was the only missing
  piece: `ViewMemory::setEntries` is a member assignment (`src/core/ViewMemory.cpp:74-77`) and
  `addUndoStep` returns when there is no journal (`src/core/ControlReversibility.cpp:147-152`).

I did not run a live control client against a startup instance. The crash was observed with the
headless seam the existing no-song test uses (`Engine::destroy()`), which produces the same null
`s_song` the startup window has (before `Engine::init()` the audio engine is null too - `Engine.cpp:71`
creates it one line before the song at `:72` - and these commands never consult it, because
`requiresEngine` is false); the stack trace below is from that run, not from reasoning:

```
Received signal 11 (SIGSEGV), code SEGV_MAPERR ... accessing address 0x000000000000c74a
   0x... <_ZN4lmms4Song11setModifiedEb>: cmpb $0x0,0xc74a(%rdi)
#5  lmms::Song::setModified(bool)
#6  lmms::(anonymous namespace)::storeEntries(lmms::ViewMemory::Kind, QJsonArray const&)
#7  lmms::(anonymous namespace)::saveEntry(lmms::ViewMemory::Kind, QJsonObject const&, bool)
#8  lmms::(anonymous namespace)::saveLocation(QJsonObject const&)
#10 lmms::ControlRegistry::runHandler(...)
```

## The fix

```cpp
	// The list is a project section and needs no song, but these are GUI commands
	// (requiresEngine false) and the control socket takes them before Engine::init() -
	// with no song, the dirty flag has nothing to mark (BUG 8).
	if (Song* song = Engine::getSong()) { song->setModified(); }
```

`src/gui/ControlCommandsViewMemory.cpp:176-180`. `Song.h` was already included, so no header and no
other translation unit changed. The live path still marks the project dirty; only the null dereference
is removed. This is the same guard shape the family already uses for the same purpose
(`control::markProjectEdited`, `src/core/ControlNoteShared.cpp:80-86`, declared at `include/ControlNoteShared.h:130`, added by
`docs/qwen-fixes-2026-10/cluster-new-p17-14.md`).

## Test matrix

| path | how it is covered | result |
| --- | --- | --- |
| Normal path, live song | `liveSongSaveAndRemoveStillMarkTheProjectModified`: clears the flag with `Song::noteProjectSaved`, saves a location, asserts `isModified()`, removes it, asserts `isModified()` again | passes before and after the fix (proves the guard does not silence a real edit) |
| Failure path, no song, save | `saveWithNoSongStoresTheLocationWithoutCrashing`: `Engine::destroy()`, `location.save` with an explicit `tick`, asserts success, `changed`, and a one-entry list | SEGFAULT before, PASS after |
| Failure path, no song, remove, both kinds | `removeWithNoSongForgetsTheEntryWithoutCrashing`: seeds `ViewMemory` directly (as a project load would), then `location.remove` and `selection.remove`; asserts both lists empty | SEGFAULT before, PASS after |
| Exhaustion | the 99-entry cap is in `saveEntry` (`src/gui/ControlCommandsViewMemory.cpp:207-210`) and was not touched; `CustomAccessTest` asserts the advertised `max_entries` 99 and the family passes | unchanged |
| Reconfiguration / teardown | `dropEngine()` destroys the engine only when `Engine::getSong() != nullptr`; `cleanupTestCase` calls it again, so a second `Engine::destroy()` is never issued | passes |
| Audio thread | no product change on any audio path: this is command-handler code on the UI/control thread, and the guard adds no allocation, lock, wait or log | reasoned from the call path (`ControlRegistry::dispatch -> runOnUiThread -> runHandler -> storeEntries`); no audio-path file changed |
| Supported platforms | `QTEST_GUILESS_MAIN`, offscreen; the guard is plain C++ and uses no Qt-6-only API | built and run on this Linux/Qt 6.12 lane; no platform-specific code added |

There is no clock, sleep, thread or injected wall time in the test: the seam is `Engine::destroy()`
and the values (name, tick, seeded entries) are literal.

## Commands and EXIT codes (all run from the worktree unless noted; logs in the LOG FOLDER)

LOG FOLDER = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-79.r1/logs`

| step | command | log | EXIT |
| --- | --- | --- | --- |
| baseline build | `cmake --build build --target ControlTrackRouteNoSongTest CustomAccessTest -j4` | `build-1-baseline.log` | 0 |
| baseline tests | `cd build/tests && ctest -R '^(ControlTrackRouteNoSongTest\|CustomAccessTest)$' --output-on-failure` | `test-1-baseline.log` | 0 (2/2) |
| RED build (unfixed product) | `cmake --build build --target ControlViewMemoryNoSongTest -j4` | `build-2-red.log` | 0 |
| RED run | `cd build/tests && ctest -R '^ControlViewMemoryNoSongTest$' --output-on-failure` | `test-2-red.log` | 8 (SEGFAULT in `Song::setModified` <- `storeEntries`) |
| GREEN build | `cmake --build build --target ControlViewMemoryNoSongTest -j4` | `build-3-green.log` | 0 |
| GREEN run | `cd build/tests && ctest -R '^ControlViewMemoryNoSongTest$' --output-on-failure` | `test-3-green.log` | 0 (1/1) |
| family (rebuilt) | `cmake --build build --target ControlEditCommandsTest ArrangerKeysNavigatorTest WorkspaceAccessTest -j4` | `build-3b-family.log` | 0 |
| family tests | `cd build/tests && ctest -R '^(ControlViewMemoryNoSongTest\|CustomAccessTest\|ControlEditCommandsTest\|ArrangerKeysNavigatorTest\|WorkspaceAccessTest)$' --output-on-failure` | `test-3c-family.log` | 0 (5/5) |
| product binary for the GUI proof | `cmake --build build --target zene -j4` | `build-3d-zene.log` | 0 |
| 4b: capture the fix | `git diff -- src/gui/ControlCommandsViewMemory.cpp > $LOG/fix.patch` | `step4b-commands.log` | 0 |
| 4b: revert it | `git apply -R $LOG/fix.patch` | `step4b-commands.log` | 0 |
| 4b: rebuild unfixed | `cmake --build build --target ControlViewMemoryNoSongTest -j4` | `build-4b-revert.log` | 0 |
| 4b: run unfixed | `cd build/tests && ctest -R '^ControlViewMemoryNoSongTest$' --output-on-failure` | `test-4b-revert.log` | 8 (SEGFAULT, same stack) |
| 4b: restore the fix | `git apply $LOG/fix.patch` | `step4b-commands.log` | 0 |
| 4b: rebuild fixed | `cmake --build build --target ControlViewMemoryNoSongTest -j4` | `build-4b-fix.log` | 0 |
| 4b: run fixed | `cd build/tests && ctest -R '^ControlViewMemoryNoSongTest$' --output-on-failure` | `test-4b-fix.log` | 0 (1/1) |
| GUI proof | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene $LOG/shots` | `gui-shell.log` | 0 (`PASS: shell control-surface driver`) |

The GUI screenshot is `$LOG/shots/shell-arrange.png`, sha256
`a67d15648608d49a683c771215ca96e472cbb36838a2b20b39012bdd10b3657b` (rendered by the real
`zene` built from this commit through the control socket's `window.screenshot`).

## Gates

| command | log | EXIT |
| --- | --- | --- |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 1 - the script's own `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9a...` is refused by the bunny git shim ("not allowed in a Bunny lane"); no gate row ran |
| `bash tests/fork-sources-gate.sh` | `gate-fork-sources.log` | 0 |
| `bash tests/all-sources-reproduce.sh` | `gate-all-sources.log` | 0 |
| `bash tests/no-upstream-regression-gate.sh` | `gate-no-upstream.log` | 0 |
| `tests/scripted/check-namespace` | `gate-check-namespace.log` | 0 |
| `bash tests/no-tautology-gate.sh` | `gate-no-tautology.log` | 0 |
| `python3 tests/doc-figures-gate.py` | `gate-doc-figures.log` | 0 |
| `bash tests/file-length-gate.sh --check` | `gate-file-length.log` | 0 |
| `bash tests/complexity-gate.sh --check` | `gate-complexity.log` | 2 - "lizard is not installed" |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-79` | `submit-1.log`, `submit-2.log` | 1 - every check PASS except the `gates (feature_check.py)` row above; the single FAIL is the lane's blocked baseline checkout, not a gate result |
| `python3 -m pip install --user lizard` | `pip-lizard.log` | 1 - PEP 668 externally-managed environment; not forced with `--break-system-packages` |

`feature_check.py` could not run in this lane (its unconditional baseline checkout is blocked even
though `gate-baselines/tree` is already at the base commit `23cd3568d9a36b46186ada831ed4f536e29749f2`),
and the complexity gate has no `lizard` to run with. The pre-submit check therefore reports exactly one
FAIL, that same gate row; its other five checks PASS (commits, clean tree, report, tests, registration). Every gate that can run is green. The new
function bodies are three QtTest slots and two helpers, all under CCN 10; the new test file is 151
lines, under the 500-line limit (file-length gate green).

## Files

| file | change |
| --- | --- |
| `src/gui/ControlCommandsViewMemory.cpp` | null-guard the `setModified()` call in `storeEntries` (`:176-180`) |
| `tests/src/core/ControlViewMemoryNoSongTest.cpp` | new regression test, three slots |
| `tests/CMakeLists.txt` | registers the new test |
| `tests/fork-sources.txt` | registers the new test source |
| `tests/all-sources.txt` | registers the new test source |

No new control command, no undo step, no audio-path code, no save/load format change: the fix is one
conditional around an existing flag write.

## Other findings

- `feature_check.py` cannot run in this lane: its `base_listings()` runs a `git checkout` in the
  cached baseline tree, which the lane's git shim refuses (see the gate table). The baseline tree is
  already at the base commit, so the checkout is redundant, but the script is outside this worktree
  and was not edited.
- `tests/complexity-gate.sh` needs `lizard`, which is not installed here, and `pip install --user`
  is refused by PEP 668. Not worked around.
- A scoped scan for `Engine::getSong()` in `src/gui` finds many other reads in UI code that assumes a
  live window and song. They are outside this finding and were not changed.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Yes: unfixed `ctest -R '^ControlViewMemoryNoSongTest$'` EXIT=8, SEGFAULT in
  `Song::setModified(bool)` from `storeEntries` (`test-2-red.log`, repeated as
  `test-4b-revert.log`); fixed, same command EXIT=0, 1/1 passed (`test-3-green.log`, repeated as
  `test-4b-fix.log`). The patch used for 4b is `fix.patch` and its apply/revert commands and codes
  are in `step4b-commands.log`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** Correct: it uses the
  `Engine::destroy()` seam (the same one as `ControlTrackRouteNoSongTest`), literal names and ticks,
  and entries seeded with `ViewMemory::setEntries`; there is no sleep, timer, thread or clock read.
- **The fix is at the cause and complete: every caller and sibling checked.** `storeEntries` has two
  callers, `saveEntry:215` and `removeEntry:242`, both exercised (save and remove, location and
  selection). `Engine::getSong()` appeared nowhere else in this file (scoped search). The other
  members of the command family are consistent: `location.recall`/`selection.apply` reach
  `transport.seek`/`range.set`/`clip.select`, all engine-gated commands that answer the typed `busy`
  before any song read; `location.list`/`selection.list` read only `ViewMemory`. The family is
  `location.save`, `location.recall`, `location.list`, `location.remove`, `selection.save`,
  `selection.apply`, `selection.list`, `selection.remove` - only save and remove mutate the list, and
  both go through the one fixed function.
- **No collateral damage: old projects and saved data load as before; no new limit.** The fix does
  not touch `ViewMemory` save/load (`src/core/ViewMemory.cpp`) or the `<view-memory>` format, adds no
  bound or validation, and the live-path test proves a real save and remove still set the project
  dirty. The 99-entry cap and every refusal are unchanged.
- **If the verdict were ALREADY-FIXED or FALSE-POSITIVE, the code or contract showing it.** Not
  applicable: the verdict is REAL, and the unguarded line is shown above.
- **Sibling commands in the changed command file.** `location.save`, `location.recall`,
  `location.list`, `location.remove`, `selection.save`, `selection.apply`, `selection.list`,
  `selection.remove`: only the two mutating paths reach the fixed function, and both are tested.
- **Sibling commands the pre-submit detector listed (`arrangement.*`).** The detector matched the
  group from the one full command id this file references: `location.recall` restores a memory's zoom
  by invoking `arrangement.zoom` (`src/gui/ControlCommandsViewMemory.cpp:301`). No `arrangement.*`
  handler lives in this file and none was changed; the edit only guards the dirty-flag write in
  `storeEntries`. With no song, `recallLocation` returns the typed failure of `transport.seek` (an
  engine-gated command) before it reaches the zoom call. The other listed verbs (`fit_tracks`,
  `get_state`, `modes`, `modifier_tools`, `navigator`, `next_transient`, `nudge`, `ruler_lanes`,
  `scroll`, `select_clip`, `set_tool`, `zoom`, `zoom_back`, `zoom_forward`, `zoom_toggle`) are
  registered and handled outside this file and are not affected.
- **Gates.** Every runnable gate is green (table above). `feature_check.py` and the complexity gate
  are blocked by the lane environment, not by this change: the exact refusals and EXIT codes are in
  `gate-1.log`, `gate-complexity.log` and `pip-lizard.log`. The two ratchet gates' actual concerns
  are checkable by inspection: the new test file is 151 lines and every new function is a flat
  QtTest slot or a one-expression helper.
