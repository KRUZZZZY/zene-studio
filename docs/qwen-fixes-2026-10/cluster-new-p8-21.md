FALSE-POSITIVE

## The finding

`cluster new-p8-21`, "BUG 13: Removing a mixer channel can leave listen state pointing at the wrong
channel". It claims that `src/core/ControlCommandsMixer.cpp` does not update or clear the listen
state when removing a channel, so listening to index 2 and removing index 1 leaves a stored index
that names a different channel or falls out of range.

## What the code does (evidence seen this session)

- `src/core/ControlCommandsMixer.cpp:365` - the `mixer.remove_channel` handler deletes through the
  mixer: `mixer->deleteChannel(index);` (it reads `removedId` at :362 and the record routes at :363
  before the delete). It is the only removal call in the handler.
- `src/core/Mixer.cpp:1439` `void Mixer::deleteChannel( int index )`; at `src/core/Mixer.cpp:1443`
  it runs `mixerlisten::clear();  // 0.5.0 L09: the indices move, so no listen flag survives`,
  unconditionally and after `Engine::audioEngine()->requestChangeInModel()` (:1442). The whole
  vector erase is at `src/core/Mixer.cpp:1550`; there is no other `m_mixerChannels.erase`.
- The intended contract says exactly this: `include/MixerListen.h:45` - "Interface state - not
  saved with the project; deleting a channel clears every flag (indices move)".
- The sibling index shift is handled too: `src/core/Mixer.cpp:1686-1691` swaps the listen flags of
  the two channels `moveChannelLeft` reorders, so a reorder does not point the bus at the neighbour.
- Project replacement is covered: `src/core/Mixer.cpp:2678` `deleteChannel(1)` in `Mixer::clear()`
  removes every non-master channel through the same clearing path (`Song::clearProject` calls
  `Engine::mixer()->clear()`).
- A regression test for the guard already existed: `tests/src/core/MixerListenTest.cpp:186`
  `deletingAChannelClearsTheBus`, which deletes a channel while another listens and asserts
  `!mixerlisten::anyListening()`. It passes on this branch.

The clear is not new: `git log -S'mixerlisten::clear' -- src/core/Mixer.cpp` shows it landed with the
listen bus itself, commit `b46eb050f0` (2026-10-03). The reported defect therefore never existed on
this branch: the report read the command file and missed the callee that performs the clear.

## Reproduction of the reported scenario

Two tests were added to the existing test file (`tests/src/core/MixerListenTest.cpp:219` and `:241`),
driving the exact command the report names, `mixer.remove_channel`, with a channel still above the
removed one so a surviving index would stay in range and address the wrong channel:

| test | reported scenario | assertion |
|---|---|---|
| `removingBelowAListenedChannelLeavesNoListenState` (line 219) | listen to index 2, remove index 1 of 0..3 | flags for index 2 and every index are clear; `mixer.listen_mode` reports an empty `listening` array and `active:false` |
| `removingBelowTheLastListenedChannelKeepsTheMixOnTheMaster` (line 241) | listen to the last index 3, remove index 1 | no flag survives (index 3 is past the end) and the next rendered period still carries the mix (`hasSignal`), not the empty listen bus |

Helpers: `hasSignal` (`tests/src/core/MixerListenTest.cpp:111`), `mixerWithChannels` (`:122`, uses
`Song::clearProject` then creates channels 0..n).

## Commands and exit codes

All from `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-21`,
logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-21.r1/logs`.

| log | command | EXIT |
|---|---|---|
| build-1.log | `cmake --build build --target MixerListenTest -j4` | 0 |
| test-1.log | `cd build/tests && ctest -R '^MixerListenTest$' --output-on-failure` | 0 |
| build-2.log | `cmake --build build --target MixerListenTest -j4` (guard temporarily removed, see below) | 0 |
| test-2-red.log | `cd build/tests && ctest -R '^MixerListenTest$' --output-on-failure` (guard removed) | 8 |
| build-3.log | `cmake --build build --target MixerListenTest -j4` (guard restored) | 0 |
| test-3-green.log | `cd build/tests && ctest -R '^MixerListenTest$' --output-on-failure` | 0 |
| build-4-family.log | `cmake --build build -j4 --target MixerStripTest MixerAdjustGainTest MixerToolsTest MixerConcurrencyTest MixerOrderByTracksTest` | 0 |
| test-5-family.log | `cd build/tests && ctest -R '^(MixerListenTest\|MixerStripTest\|MixerAdjustGainTest\|MixerToolsTest\|MixerConcurrencyTest\|MixerOrderByTracksTest)$' --output-on-failure` | 0 |
| gates-1.log | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 |
| fix.patch | `git diff -- src/core/Mixer.cpp src/core/ControlCommandsMixer.cpp src/core/ControlCommandsMixerListen.cpp src/core/MixerListen.cpp include/MixerListen.h > .../fix.patch` | 0 (empty: no product change) |

test-2-red.log records 4 failures, including both new tests:

```
FAIL!  : MixerListenTest::removingBelowAListenedChannelLeavesNoListenState() '!mixerlisten::listening(2)' returned FALSE. (the channel that moved into the listened slot is heard as listened)
FAIL!  : MixerListenTest::removingBelowTheLastListenedChannelKeepsTheMixOnTheMaster() '!mixerlisten::anyListening()' returned FALSE. (an out-of-range listen flag survived the removal)
```

They failed only because the existing guard was temporarily removed from the working tree for that
one build; the exact mutation and its restore are recorded in `logs/probe.md`, and the committed
tree has no change under `src/`. The restored build and run (`build-3.log`, `test-3-green.log`) pass.

`test-5-family.log`: 6/6 passed (`MixerConcurrencyTest`, `MixerListenTest`, `MixerStripTest`,
`MixerToolsTest`, `MixerOrderByTracksTest`, `MixerAdjustGainTest`), EXIT=0. The rest of the
`ctest -R 'Mixer|Listen'` family (24 targets, mostly GUI) is not built in this tree and ctest reports
them "Not Run", not failed; `test-4-family.log` is the record.

## Gates

`gates-1.log` (EXIT=0):

```
feature-check kads-new-p8-21 (base 8e48d6bd3, 1 changed files; logs in .../build/feature-check)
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

## Registration

No product file and no new file: `tests/src/core/MixerListenTest.cpp` already exists and is
registered (`tests/CMakeLists.txt:929`, `tests/fork-sources.txt:2994`). Nothing to add to
`tests/fork-sources.txt` or `tests/upstream-modifications.txt`.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  There is no product change in this fix (verdict FALSE-POSITIVE), so the equivalent proof was run
  against the guard that implements the contract: with `mixerlisten::clear()` removed from
  `Mixer::deleteChannel` and the target rebuilt, `test-2-red.log` exits 8 with both new tests failing
  at `!mixerlisten::listening(2)` / `!anyListening()`; with the line restored and rebuilt,
  `test-3-green.log` exits 0. `logs/probe.md` records the mutation and the restore; `fix.patch` is
  empty, so no product file moved.
- **The test is deterministic.** It drives the registered command `mixer.remove_channel` and reads
  the atomic listen flags plus the `mixer.listen_mode` reply; no wall clock, no sleeps, no threads.
  The one audio assertion renders exactly one period with fixed input frames (the file's existing
  `period()` seam, index 31) and checks that any frame is non-zero; the test setup is the file's
  existing `Engine::init(true)` + `audioDev()->stopProcessing()` fixture, so no real device runs.
- **The fix is at the cause and complete: every caller and sibling checked.** There is no fix to
  place; the guard already sits at the one function that erases a channel. Every `deleteChannel(`
  caller under `src/` goes through `Mixer::deleteChannel` (bus, DAW-project, drum-rack, mixer,
  mixer-tools, plugin-buses, transplant, track-routing, scripts, `MixerView`/`MixerChannelView`,
  `TrackFolder`), and `Mixer::clear()` (`src/core/Mixer.cpp:2678`) uses it too, so project
  replacement also clears the bus. Reordering, the other index shift, swaps the flags
  (`src/core/Mixer.cpp:1686-1691`). The report's own suggested fix - "reindex and clear it as part
  of channel removal" - is what the code already does.
- **No collateral damage.** No behaviour changed: only a test file was edited. The listen state stays
  interface state (not saved, not journalled), undo is untouched, and no command was added, so the
  `ControlCommandsSnapshot` canary does not move. Old projects load as before; nothing in the diff
  parses or writes project data.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract that shows it.**
  `src/core/Mixer.cpp:1443` clears every listen flag inside `Mixer::deleteChannel`, called from
  `src/core/ControlCommandsMixer.cpp:365`; `include/MixerListen.h:45` states that contract
  ("deleting a channel clears every flag (indices move)"). The behaviour has been there since the
  listen bus landed (`b46eb050f0`), so the report's premise ("This file does not update or clear the
  listen state") is wrong, not a past defect.

## Other findings (not fixed here)

- `src/core/ControlCommandsMixerListen.cpp:2` and `:25` name a `listen_get` command that is not
  registered (the snapshot has only `mixer.listen` and `mixer.listen_mode`); comment drift.
- `mixerlisten::MaxChannels` is 512 (`include/MixerListen.h:49`) while mixer channels are unbounded;
  `setListening` silently ignores index >= 512 (`src/core/MixerListen.cpp:70`), so `mixer.listen` on
  channel 600 answers success with an empty bus. Unrelated to removal; left as is.
