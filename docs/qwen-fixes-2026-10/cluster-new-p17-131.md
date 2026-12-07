FIXED

# cluster new-p17-131: removing a mixer channel can silently change the saved preview destination

new-p17-131: FIXED

## Decision: REAL

- `src/core/PreviewOutput.cpp:46-50` (`channel()`, `storedChannel()`) stores the browser preview destination as a
  bare mixer channel index in the config (`mixer/previewchannel`). It only checks `0 < index < numChannels`.
- `src/core/Mixer.cpp:1497-1508` (`Mixer::deleteChannel`) erases the channel and renumbers every later channel
  (`setIndex(i)`). Before the fix, the function adjusted tracks, folders, VCA groups, solo and listen flags for the
  shift, but not the preview preference. `src/core/Mixer.cpp:1603-1604` (`Mixer::moveChannelLeft`, also reached
  through `moveChannelRight`) swaps two channels, and the preference did not follow either.
- RED evidence (log `test-1.log`, before any product change): with the preference on channel 3 of 0..4,
  `deleteChannel(1)` left `previewoutput::channel()` at 3 (expected 2, the same channel), and `deleteChannel(3)`
  left it at 3 (expected 0/master). After deleting a channel, previews played into whichever channel shifted into
  the saved slot, exactly as the finding says. Moves failed the same way.
- These are the only two places that renumber channels. fff search for `setIndex(`, `m_mixerChannels.erase` and
  `m_mixerChannels.insert` under `src/` finds only `Mixer.cpp:1497`, `:1508` and `:1603-1604`.

## Fix (at the cause)

- `src/core/PreviewOutput.cpp:57-64` adds `previewoutput::channelDeleted(index)`. When the preference names a channel
  of this project (`0 < stored < numChannels`), deleting that channel sends it to the master (0), and deleting a
  lower channel moves it down by one. A higher deletion leaves it alone. This is the same bookkeeping
  `deleteChannel` already gives the tracks' mixer indices (`Mixer.cpp:1422-1454`).
- `src/core/PreviewOutput.cpp:66-71` adds `previewoutput::channelsSwapped(a, b)`, which follows a swap.
- `include/PreviewOutput.h:43-48` declares both, with their contract.
- `src/core/Mixer.cpp:1391-1392` calls `channelDeleted(index)` before the erase, and only when `!m_clearing`.
  `src/core/Mixer.cpp:1638` calls `channelsSwapped(a, b)` beside the listen-flag swap.

Design notes:
- Why the index is kept rather than storing a channel id: `MixerChannel::id()` is allocated per session
  (`ProjectIds::allocate()`, `Mixer.cpp:416`), while the preference is an app-wide config value that outlives
  projects. An id stored in the config would mean nothing after a restart or a project load. The stored format
  stays the same, so existing config files read exactly as before.
- `Mixer::clear()` (project load or new) deletes every channel with `m_clearing = true` (`Mixer.cpp:2615-2620`), so
  the hook is skipped there. A project load keeps the preference as saved, which is the pre-fix behaviour
  (test `clearingTheMixerKeepsTheStoredPreference`).
- A saved index this project has no channel for (written with a bigger project) is not rewritten (test
  `anIndexBeyondTheProjectIsLeftUntouched`).
- Thread and realtime: `deleteChannel` and `moveChannelLeft` run on the main (GUI or control) thread inside
  `requestChangeInModel()`/`doneChangeInModel()`. The new calls are a config read and write on that thread. Nothing
  new runs on the audio thread, and `route()`, the only reader at preview time, is unchanged. No control command
  was added and no undo step was changed. Local TSan cannot run on this box, so this rests on the design reasoning
  above.

## Regression test

`tests/src/core/PreviewOutputTest.cpp` (new; registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`,
`tests/all-sources.txt`). Test matrix:
- `deletingALowerChannelFollowsThePreview`: normal path. Index shifts down and the channel id is the same.
- `deletingThePreviewChannelFallsBackToMaster`: the deleted channel was the target, so it falls back to master.
- `deletingAHigherChannelKeepsThePreview`: no change.
- `movingThePreviewChannelFollowsIt`: `moveChannelLeft`, then `moveChannelRight` back (reconfiguration).
- `movingTheNeighbourOfThePreviewChannelFollowsIt`: the other side of the swap.
- `clearingTheMixerKeepsTheStoredPreference`: project load keeps the raw config value "3".
- `anIndexBeyondTheProjectIsLeftUntouched`: raw config value "9" is unchanged.
The test is deterministic, with no timing and no sleeps. The original config value is saved and restored.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-131.r1/logs)

| step | command | EXIT | log / key line |
|---|---|---|---|
| RED build | `cmake --build build --target PreviewOutputTest -j4` | 0 | build-2.log (after `cmake --build build --target cmake_check_build_system`, EXIT 0, regen-1.log) |
| RED run | `cd build/tests && ctest -R PreviewOutputTest --output-on-failure` | 8 | test-1.log: `Totals: 5 passed, 4 failed`; the 4 FAIL! are the delete-lower / delete-target / two move cases |
| GREEN build | `cmake --build build --target zene PreviewOutputTest -j4` | 0 | build-3.log |
| GREEN run | `cd build/tests && ctest -R PreviewOutputTest --output-on-failure` | 0 | test-2.log: `100% tests passed out of 1` |
| 4b revert | `git diff -- src/core/Mixer.cpp src/core/PreviewOutput.cpp include/PreviewOutput.h > logs/fix.patch && git apply -R logs/fix.patch` | 0 | fix.patch |
| 4b build | `cmake --build build --target zene PreviewOutputTest -j4` | 0 | build-4.log |
| 4b run without fix | `cd build/tests && ctest -R PreviewOutputTest --output-on-failure` | 8 | test-4.log: `Totals: 5 passed, 4 failed` |
| 4b reapply | `git apply logs/fix.patch` | 0 | |
| 4b build | `cmake --build build --target zene PreviewOutputTest -j4` | 0 | build-5.log |
| 4b run with fix | `cd build/tests && ctest -R PreviewOutputTest --output-on-failure` | 0 | test-5.log: `100% tests passed out of 1` |
| family build | `cmake --build build -j4 --target zene PreviewOutputTest MixerListenTest MixerToolsTest MixerConcurrencyTest MixerStripTest` | 0 | build-7.log (the other Mixer* test binaries were built earlier by a delegate; that log was not retrievable, see Delegation) |
| family run | `cd build/tests && ctest -R "PreviewOutput\|Mixer" --output-on-failure -j4` | 0 | test-7.log: `100% tests passed out of 25` |

## Gates

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`: **EXIT 1, BLOCKED by the
  environment, no table printed** (gates-1.log, gates-2.log). The script's `base_listings()` runs
  `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...`, and the session guard refuses it:
  `bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane`
  followed by `CalledProcessError ... returned non-zero exit status 97`. I did not work around the guard.
- I ran the same gate scripts directly in the worktree, after staging my paths:

| gate | command | EXIT | log |
|---|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | gate-fork-sources-2.log |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | gate-all-sources-2.log |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | gate-no-upstream.log |
| check-namespace | `tests/scripted/check-namespace` | 0 | gate-namespace-2.log (`0 errors.`) |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | gate-no-tautology.log |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | gate-doc-figures.log |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | gate-file-length.log (`PASS (check mode: no regressions ...)`) |
| complexity | `bash tests/complexity-gate.sh --check` | 2 | gate-complexity-2.log: `complexity-gate: lizard is not installed`. The tool is missing on this box (`python3 -c "import lizard"` gives ModuleNotFoundError), so the gate did not analyse anything. I did not install packages. |

  The first fork-sources and all-sources runs (gate-fork-sources.log, gate-all-sources.log) exited 1 only because
  the new test file was still untracked, so the manifest recipe could not see it. Both pass once the file is staged.
- Manual complexity assessment, **not tool-verified**. New functions: `storedChannel` CCN 1, `channelDeleted` CCN 5
  (one `if` with two `||`, plus a ternary), `channelsSwapped` CCN 3, the test functions CCN 1. `Mixer::deleteChannel`
  gains one `if`; it was already well over 10 before the fix (its many branches are at `Mixer.cpp:1396-1535`), and
  the gate keys items by `function@path` without numbers, so this is not a new item. `moveChannelLeft` gains no
  branch.

## Self-check

- Verdict backed by evidence this session: RED test-1.log and test-4.log (EXIT 8), GREEN test-2.log and test-5.log
  (EXIT 0).
- Does the regression test fail with the product change reverted and pass with it? Yes. `git apply -R fix.patch`
  (EXIT 0), rebuild (EXIT 0), then `ctest -R PreviewOutputTest` gave EXIT 8 (test-4.log, 4 FAIL!). `git apply
  fix.patch` (EXIT 0), rebuild (EXIT 0), then `ctest -R PreviewOutputTest` gave EXIT 0 (test-5.log).
- Is the test deterministic? Yes. It has no wall-clock timing, no sleeps, no threads and no audio rendering. It calls
  `Mixer::deleteChannel`, `moveChannelLeft`/`moveChannelRight` and `clear` synchronously on the test thread, on a
  layout each function builds itself (`clear()` plus `createChannel()` up to 5 channels). The injected values are the
  preference indices 1, 2, 3 and 9, and channel ids are recorded before each mutation.
- ALREADY-FIXED / FALSE-POSITIVE item: not applicable. The verdict is FIXED, and the RED runs show the bug on this
  branch.
- Limits and checks added: `channelDeleted` rewrites only a preference with `0 < stored < numChannels`. It rejects no
  caller, and an out-of-range index is left untouched (tested).
- Callers and siblings: both renumbering paths (`deleteChannel`, `moveChannelLeft`; `moveChannelRight` delegates to
  `moveChannelLeft`) are covered. `clear()` is excluded on purpose. Every caller of `deleteChannel` (bus.remove,
  undo paths, drum rack, plugin buses, transplant) goes through the same hook. `browser.preview_output` and
  `FileBrowser` read the preference only through `channel()`, which is unchanged.
- Old data: the config format (an integer index) is unchanged, project load does not touch the preference, and no
  project file is involved.
- Realtime, undo and commands: nothing new on the audio thread, no new control command, no undo change.
- Registration: Mixer.cpp has a reason line in `tests/upstream-modifications.txt`; the new test is in
  `tests/fork-sources.txt` and `tests/all-sources.txt`. PreviewOutput.{h,cpp} are already fork-new.
- Completion check (`submit_check.py`, submit-1.log, EXIT 1): every row passes except `FAIL gates (feature_check.py)`.
  That row is BLOCKED by the environment: the bunny-guard refuses feature_check.py's baseline
  `git checkout --detach` (exit 97), and I did not work around it.
- Gates: feature_check.py is blocked by the guard (see Gates). Every individual gate passes except complexity, which
  cannot run without `lizard`; the manual CCN assessment is above.

## Delegation

Delegation: Sonnet wrote `PreviewOutputTest.cpp` to my design, registered it, and ran the RED build and run. Haiku
ran the GREEN build, the 4b revert/reapply cycle, the family ctest, and the individual gate scripts. DeepSeek built
the Mixer* family test binaries. Its logs went to its own sandboxed `/tmp`, which I could not read, so I did not use
its result as evidence and the family run was repeated by Haiku (test-7.log). I wrote the fix, the registration
line and this report.

## Other findings

- `feature_check.py` cannot run in agent lanes: its baseline `git checkout --detach` in
  `~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree` is refused by the bunny-guard (exit 97).
- `lizard` is not installed on this box, so `tests/complexity-gate.sh` exits 2 without analysing anything.
- The preview preference is not part of undo. If the deleted preview channel is brought back by an undo, the
  preference stays on the master instead of returning to it. This is a safe fallback, and it is outside this
  finding.
