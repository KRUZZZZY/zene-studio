FIXED

# Cluster new-p14-349: a malformed folder channel index adopted the master

## Decision

REAL, with one half already fixed on this branch.

The finding names two mechanisms. The second - `~TrackFolder()` passing an in-range
non-negative index to `Mixer::deleteChannel()`, including 0 - is ALREADY-FIXED:
commit `0b4b9d7f1e` (`qa-fix(new-p23-8): protect master from stale folder channels`)
put a `m_mixerChannel > 0` guard on both release paths
(`src/tracks/TrackFolder.cpp:190-194` in `~TrackFolder()`, `src/tracks/TrackFolder.cpp:517-521`
in `releaseRouting()`), and its regression
`TrackFolderTest::aMalformedFolderChannelCannotDeleteTheMaster`
(`tests/src/core/TrackFolderTest.cpp:588`) passes in this session's RED run
(`logs/test-1.log`, exit 8 for the new test only). So a malformed index no longer
deletes the master.

The first mechanism is still live at the cause: `mixch` was read with an unchecked
`toInt()` (`src/tracks/TrackFolder.cpp`, the old
`element.hasAttribute("mixch") ? element.attribute("mixch").toInt() : -1`).
`QString::toInt()` without the `ok` flag answers 0 for `"bad"`, an empty attribute and
any value that does not fit an `int` - and 0 is the MASTER channel, a real one
(`Mixer::createChannel()` numbers from 1: `src/core/Mixer.cpp:1156` takes
`index = m_mixerChannels.size()` before the push, and the master occupies 0). The
folder therefore owned the master: it wrote `mixch="0"` back on save, and
`enableRouting()` (`src/tracks/TrackFolder.cpp:473-481`) skips channel creation while
`m_mixerChannel >= 0`, so turning routing on summed the children into the master
instead of giving the folder a strip. That residual defect is what this change fixes.
The intended contract is already stated in `src/tracks/TrackFolder.cpp:188`
("A channel that is not there is not ours to delete") and in
`include/TrackFolder.h:167-172` ("or -1 when it has none").

## Fix

`src/tracks/TrackFolder.cpp:102-121`: a new file-local
`parseFolderChannel(const QDomElement&)` reads `mixch` with the `ok` flag and accepts
only a positive index; anything else - absent, non-numeric, empty, zero, negative,
overflow - is `-1`, "this folder has no channel". The upper bound deliberately stays a
use-time check: the mixer may not have loaded its channels when the track is read, and
a saved high index must not be dropped for that.

`src/tracks/TrackFolder.cpp:719`: `m_mixerChannel = parseFolderChannel(element);`
replaces the old unchecked read.

Siblings checked and left alone on purpose:

| Sibling | Behaviour | Why it stays |
|---|---|---|
| `parseBindings()` (`TrackFolder.cpp:79-100`) | child `prevch` pairs | a child's previous channel may legitimately be 0 (master); it already validates both halves with `ok` |
| `InstrumentTrack.cpp:1287`, `SampleTrack.cpp:396` | track's own `mixch` | a track's own channel may be the master; loaded through its model, not this path |
| `~TrackFolder()` / `releaseRouting()` | delete the folder's channel | keep `> 0` and the in-range check as use-time defences |
| `ensureRoutingChannel()` / `enableRouting()` | give a routing folder a channel | read `m_mixerChannel < 0`; with the malformed value now `-1` they create the strip instead of reusing master |
| copy payloads (`ProjectIds::isDocumentElement`) | routing half reset | unchanged; still clears mode, channel and bindings |

## Test matrix

| Path | Case | Test |
|---|---|---|
| normal | a real routing folder's positive `mixch` is still adopted, children still bound | `membershipAndModeSurviveASaveAndReopen` (existing, passes) |
| failure | `mixch` = `bad`, empty, `0`, `-4`, `9999999999999` loads as no channel | `aMalformedFolderChannelIsNotAdoptedAsTheMaster` (new, 5 data rows) |
| reconfiguration | after the corrupted load, turning routing ON creates a strip >= 1, points the child at it and leaves the master alone | same test, last four assertions |
| release/delete with an invalid index | master survives | `aMalformedFolderChannelCannotDeleteTheMaster` (existing, passes) |
| exhaustion | `Mixer::createChannel()` refusing a channel (`created < 0`) | unchanged code path; there is no deterministic seam to make the mixer refuse, so it is not driven here - stated, not skipped |
| audio thread | none of `play()` / `processImpl()` / mixer render code is touched; the parse runs only on the project-load path | by construction (`Song::loadProject` -> `Track::loadSettings` -> `loadTrackSpecificSettings`) |
| platform | `QString::toInt(bool*)` and `QDomElement` only; Qt 5/6 and MSVC-safe | by construction |

No skip, `QSKIP`, `QEXPECT_FAIL` or weakened assertion was added.

## Commands and exits (this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-349.r1/logs`

| Run | Command | EXIT | Log |
|---|---|---:|---|
| RED build | `cmake --build build --target TrackFolderTest -j4` (new test, no product change) | 0 | `build-1.log` |
| RED | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure` | 8 | `test-1.log` |
| GREEN build | `cmake --build build --target TrackFolderTest -j4` (fix applied) | 0 | `build-2.log` |
| GREEN | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure` | 0 | `test-2.log` |
| rows | `./TrackFolderTest aMalformedFolderChannelIsNotAdoptedAsTheMaster aMalformedFolderChannelCannotDeleteTheMaster` | 0 | `test-3.log` |
| family build | `cmake --build build --target FolderSummaryLaneTest TrackFolderMenuTest -j4` | 0 | `build-3.log` |
| family | `cd build/tests && ctest -R 'Folder' --output-on-failure` (4 tests; `ControlTrackFolderTranscript` reports Skipped by its own condition) | 0 | `test-4.log` |
| 4b save | `git diff -- src/tracks/TrackFolder.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| 4b reverse | `git apply -R .../logs/fix.patch` | 0 | - |
| 4b reversed build | `cmake --build build --target TrackFolderTest -j4` | 0 | `build-4.log` |
| 4b reversed | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure` | 8 | `test-5.log` |
| 4b restore | `git apply .../logs/fix.patch` | 0 | - |
| 4b restored build | `cmake --build build --target TrackFolderTest -j4` | 0 | `build-5.log` |
| 4b restored | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure` | 0 | `test-6.log` |
| app build | `cmake --build build --target zene -j4` | 0 | `build-6.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |

RED output (both RED runs, identical):

```
FAIL!  : TrackFolderTest::aMalformedFolderChannelIsNotAdoptedAsTheMaster(not a number) 'reloaded->mixerChannel() < 0' returned FALSE.
FAIL!  : ...(empty) ...
FAIL!  : ...(the master index) ...
PASS   : ...(negative) ...
FAIL!  : ...(overflows int) ...
Totals: 45 passed, 4 failed, 0 skipped, 0 blacklisted
0% tests passed, 1 tests failed out of 1
```

The `negative` row passes before and after by design: `-4` was already below the "has a
channel" threshold; the row pins that the strict parse does not change it.

Gate table (`gates-1.log`, unpiped exit 0):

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

## Files changed

- `src/tracks/TrackFolder.cpp` - the strict parse and its use.
- `tests/src/core/TrackFolderTest.cpp` - the regression (`#include <QRegularExpression>`,
  the `_data()` slot and the slot).
- `tests/upstream-modifications.txt` - one ledger line for the test-file change.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Reverted: `git apply -R` (exit 0), rebuild (`build-4.log`, exit 0), ctest exit **8**
  (`test-5.log`), the four malformed rows failing on `reloaded->mixerChannel() < 0`.
  Restored: `git apply` (exit 0), rebuild (`build-5.log`, exit 0), ctest exit **0**
  (`test-6.log`). The same new test was RED before the first product edit (`test-1.log`,
  exit 8).
- **Deterministic.** No clock, sleep, timer or race is used. The fixture is a project the
  application itself saves; the folder element's `mixch` is replaced with a regular
  expression, and the real loader reads it back
  (`Song::loadProject` -> `Track::loadSettings` -> `TrackFolder::loadTrackSpecificSettings`).
  All values are injected; the load path is single-threaded and synchronous.
- **Fix at the cause and complete.** `loadTrackSpecificSettings` is the only reader of a
  folder's `mixch`; every sibling in the table above was checked and keeps its behaviour,
  including `parseBindings()`, which must keep accepting 0 because a child's previous
  channel may be the master. The upper bound is still checked where the index is used, so
  a saved index above the current channel count is not rejected at load.
- **No collateral damage.** Old projects: a folder with a positive `mixch` loads as before
  (`membershipAndModeSurviveASaveAndReopen` passes in `test-6.log`), a folder with no
  `mixch` is unchanged, copies still reset the routing half, and the release/delete guard
  test still passes. New data round-trips: the fixture is saved and reloaded in every
  data row.
- **Verdict evidence.** FIXED; the already-fixed half is commit `0b4b9d7f1e` with
  `src/tracks/TrackFolder.cpp:190-194` and `:517-521`, and its test passes in the RED run
  (`test-1.log`). The live half was the unchecked read at the pre-fix
  `loadTrackSpecificSettings`, shown failing in `test-1.log`.
- **Undo / realtime.** No command, undo step or transaction is added or changed; the
  parse runs on the project-load/restore path only. Nothing was added to process or
  render code - no allocation, free, lock, wait, log or signal on the audio thread.

## Other findings

- `mixch` names an index, not an owner. A hand-edited POSITIVE index that another track
  legitimately owns is still adopted and that strip is still deleted when the folder dies;
  fixing that needs an ownership record (a design decision, not a parser rule), so it is
  left alone here.
- `ctest -R Folder` reports `ControlTrackFolderTranscript` as Skipped; that is its own
  pre-existing condition and this change does not touch it.
