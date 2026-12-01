FIXED

# cluster testfix-RecordToolsTest-port — `RecordToolsTest` fails on the train branch

Port source: train repair `34b5e30a24` ("Make RecordToolsTest use a real mixer channel and an existing
recovery directory…", cherry-pick of `64a23775b8`, note `docs/qwen-fixes-2026-10/train-56-record-tools.md`).

## What the finding is, and what this port lands

The train repair repaired two failing fixtures of `RecordToolsTest`. Its tap-table half replaced the old
fixture — which pinned mixer channel id `7` and asserted the tap *survived* as `Source::Channel` — with a
live channel created on the spot. That was the right fixture repair, but it deleted the only test of the
contract the old assertion had been (wrongly) aimed at, quoted by the header itself
(`include/RecorderTaps.h:60`): "A Source::Channel tap whose channel no longer exists puts the route on the
input instead." The product implements it in `src/core/RecorderTaps.cpp:107-126`:

```cpp
bool channelExists(int channelId)              // RecorderTaps.cpp:107
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr) { return true; }
	for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
	{
		if (mixer->mixerChannel(i)->id() == channelId) { return true; }
	}
	return false;
}

void set(int route, const Tap& tap)            // RecorderTaps.cpp:120
{
	if (route < 0 || route >= MultiTrackRecorder::MaxRoutes) { return; }
	const Tap stored = tap.source == Source::Channel && !channelExists(tap.channelId) ? Tap{} : tap;   // :123
	pendingTable()[static_cast<std::size_t>(route)].store(pack(stored), std::memory_order_release);
}
```

After the repair, nothing in the suite exercised `:123` or its sibling `channelDeleted()` (`:139`, called
from `Mixer.cpp:1457` when a channel is deleted while routes tap it). This port lands that half: one new
case, `RecordToolsTest::theTapTablePutsAGoneChannelBackOnTheInput`, declared beside the tap-table case
(`tests/src/core/RecordToolsTest.cpp:200-205`) and defined in `tests/src/core/RecordToolsTestParts2.h:160-187`
(Parts1.h stays at 484 lines, under the 500-line gate).

## The new case

```cpp
void RecordToolsTest::theTapTablePutsAGoneChannelBackOnTheInput() {
	using recordertaps::Source;
	Mixer* const mixer = Engine::mixer();
	QVERIFY(mixer != nullptr);
	const auto restore = qScopeGuard([] { recordertaps::set(0, {}); });
	const int doomed = mixer->createChannel();
	const int gone = mixer->mixerChannel(doomed)->id();
	mixer->deleteChannel(doomed);
	recordertaps::set(0, {Source::Channel, gone, 2, 0});     // a channel the mixer handed out and took back
	QCOMPARE(recordertaps::get(0).source, Source::Input);
	QCOMPARE(recordertaps::get(0).channelId, -1);
	QCOMPARE(recordertaps::get(0).point, 0);
	QVERIFY(!recordertaps::tapped(0));
	const int live = mixer->createChannel();                 // selective, not a blanket refusal
	const int liveId = mixer->mixerChannel(live)->id();
	recordertaps::set(0, {Source::Channel, liveId, 2, 0});
	QCOMPARE(recordertaps::get(0).source, Source::Channel);
	QCOMPARE(recordertaps::get(0).channelId, liveId);
	mixer->deleteChannel(live);                              // the other path into the contract: Mixer.cpp:1457
	QCOMPARE(recordertaps::get(0).source, Source::Input);
	QVERIFY(!recordertaps::tapped(0));
}
```

No skip, no sleep, no clock: the case creates and deletes its own mixer channel and reads the table it
just wrote, so it drives `channelExists()` and `channelDeleted()` from one test.

## Red proof against the product guard

This branch already carries the guard, so the red run is the product *without* it: `fix.patch` holds the
`git diff` of `src/core/RecorderTaps.cpp` with `channelExists()` neutralised (`return true`, the
pre-repair "trust the id" behaviour). With `fix.patch` applied the new case fails; `git apply -R`
restores the guard and it passes. The checkpoint's two commands are run in that order and both exits are
recorded below.

```
$ git diff -- src/core/RecorderTaps.cpp > .../r3/logs/fix.patch        # EXIT=0, 22 lines
$ cmake --build build --target RecordToolsTest -j4                     # EXIT=0   build-2-red.log
$ ./RecordToolsTest theTapTablePutsAGoneChannelBackOnTheInput          # EXIT=1   test-2-red.log
FAIL!  : RecordToolsTest::theTapTablePutsAGoneChannelBackOnTheInput() Compared values are not the same
   Actual   (recordertaps::get(0).source): 2
   Expected (Source::Input)              : 0
   Loc: [../../tests/src/core/RecordToolsTestParts2.h(172)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 132ms
$ git apply -R .../r3/logs/fix.patch                                   # EXIT=0
$ cmake --build build --target zene RecordToolsTest RecordToolsNoEngineTest -j4   # EXIT=0  build-3-green.log
$ ./RecordToolsTest theTapTablePutsAGoneChannelBackOnTheInput          # EXIT=0   test-3-green.log
PASS   : RecordToolsTest::theTapTablePutsAGoneChannelBackOnTheInput()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 150ms
```

The green run also prints the sibling path working: `QWARN : Mixer: deleting channel 1 put 1 record
route(s) tapping it back on the input` (the `Mixer.cpp:1457` warning).

## Test matrix

| Path | Case | Coverage |
| --- | --- | --- |
| normal | a tap on a live channel stays `Source::Channel` with its id | new case, second half |
| failure (fallback) | a tap naming a channel the mixer has taken back is stored as the input, whole word reset (`channelId -1`, `point 0`, `tapped()` false) | new case, first half; `RecorderTaps.cpp:123` |
| sibling path | the channel goes *after* the tap was set: the mixer puts the route back on the input | new case, second half; `Mixer.cpp:1457` → `RecorderTaps.cpp:139` |
| reconfiguration | undo replays a route change through the same `set()` (`ControlCommandsRecordTools.cpp:254`), so a replayed tap on a gone channel is the input too | `aRouteTakesTheMasterOrAChannel` (unchanged) |
| exhaustion | the table is `MultiTrackRecorder::MaxRoutes` words; `set()` ignores out-of-range routes (`RecorderTaps.cpp:122`) | unchanged, exercised by the existing cases |
| audio thread | nothing new on the audio path: the guard runs in `set()` (UI thread) and reads the mixer's channel vector; `beginPeriod()`, `channelAt()`, `master()`, `audioTapped()` are untouched | `RecorderTaps.cpp` diff is the guard only |
| platforms | no platform-specific code in the case; it uses the mixer the test already builds | `test-4-family.log` (Qt 6.12.0, GCC 16.2.1) |

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-RecordToolsTest-port.r3/logs`.
Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-testfix-RecordToolsTest-port`.

| # | Command | Exit | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target RecordToolsTest -j4` | 0 | `build-1.log` |
| 2 | `./RecordToolsTest theTapTablePutsAGoneChannelBackOnTheInput` (from `build/tests`) — PASS | 0 | `test-1-newcase.log` |
| 3 | `git diff -- src/core/RecorderTaps.cpp > .../fix.patch` | 0 | `fix.patch` |
| 4 | `cmake --build build --target RecordToolsTest -j4` (guard removed) | 0 | `build-2-red.log` |
| 5 | `./RecordToolsTest theTapTablePutsAGoneChannelBackOnTheInput` — FAIL, `2 passed, 1 failed` | 1 | `test-2-red.log` |
| 6 | `git apply -R .../fix.patch` | 0 | — |
| 7 | `cmake --build build --target zene RecordToolsTest RecordToolsNoEngineTest -j4` | 0 | `build-3-green.log` |
| 8 | `./RecordToolsTest theTapTablePutsAGoneChannelBackOnTheInput` — PASS | 0 | `test-3-green.log` |
| 9 | `ctest -R 'RecordTools' --output-on-failure` (from `build/tests`) — 2/2 passed | 0 | `test-4-family.log` |
| 10 | `./RecordToolsTest` (whole binary, from `build/tests`) — `Totals: 30 passed, 0 failed, 0 skipped` | 0 | `test-5-full.log` |
| 11 | `git status --short` — only the two test files | 0 | — |
| 12 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — `RESULT: PASS` | 0 | `gates-1.log` |

## What changed

- `tests/src/core/RecordToolsTest.cpp` — the declaration and its comment (10 lines added).
- `tests/src/core/RecordToolsTestParts2.h` — the case (28 lines added; 187 lines total).
- No product file, no header the product includes, no command, no undo path, no GUI.

## Previous round

Round 2's report (kept in the commit trail) diagnosed the *other* half of `34b5e30a24`: the recovery
directory case. It recorded the historical failure by reversing the repair's fixture hunks
(`test-4-reverted.log` of run r2: `cannot measure the volume holding '/home/kruzzzzy/Documents/Zene
Studio'` and `channel.source 0 vs Source::Channel 2`, `27 passed, 2 failed`, `EXIT=8`) and passed the
family with the repair present. This round adds the coverage that repair deleted, and the verdict is
`FIXED` with `34b5e30a24` as the port source.

## Gates

`feature_check.py` on this tree: every row PASS, `RESULT: PASS`, unpiped `EXIT=0`
(`gates-1.log`; base `697aa92bb`, 4 changed files):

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

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   The product change this test pins is the guard at `RecorderTaps.cpp:107-123`, which this branch
   already carries; the red run therefore removes it (`fix.patch`, `EXIT=0` for the `git diff`) and the
   green run restores it (`git apply -R`, `EXIT=0`). Red: `./RecordToolsTest
   theTapTablePutsAGoneChannelBackOnTheInput` → `EXIT=1`, `FAIL!` at `RecordToolsTestParts2.h(172)`
   (`test-2-red.log`). Green: same command → `EXIT=0`, `PASS` (`test-3-green.log`), family 2/2
   (`test-4-family.log`).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The case injects its own
   state: it creates the mixer channel, reads the id the mixer assigned, deletes that channel and then
   writes the tap — no clock, no sleep, no thread. The tap table's own contract is per-call on the
   caller's thread (`get()` reads the pending word, `RecorderTaps.cpp:128-132`); the audio-side
   `beginPeriod()` publication is not involved, so no race window is sampled.
3. **"The fix is at the cause and complete: every caller and sibling checked."** `set()`'s guard is the
   single choke point for writing a tap: `record.route_source` (`ControlCommandsRecordTools.cpp:253`) and
   its undo lambdas (`:254`) both go through it, and the deletion sibling `channelDeleted()`
   (`RecorderTaps.cpp:139`) is now asserted from the other side in the same case. The case also proves
   the guard is selective — a live channel still stores `Source::Channel` and its id — so it cannot pass
   by refusing every channel tap.
4. **"No collateral damage: old projects and saved data still load as before, and any limit hits no
   other caller."** No product file, no persistence and no limit changed; the only edits are in the test
   file and its parts header. The family run is 2/2 (`test-4-family.log`) and the whole binary
   reports `Totals: 30 passed, 0 failed, 0 skipped` (`test-5-full.log`, `EXIT=0`).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)…"** This closure is
   `FIXED`, not those verdicts. The contract the new case pins is stated at `include/RecorderTaps.h:60`
   and implemented at `src/core/RecorderTaps.cpp:107-126`, with its deletion sibling reached from
   `src/core/Mixer.cpp:1457`; `34b5e30a24` is the port source whose fixture edit deleted that coverage.

## Other findings

- The suite still prints `QWARN : Mixer: deleting channel N put 1 record route(s) tapping it back on the
  input` in the new case's second half. That is the product's honest line (cluster new-p17-140), not a
  failure.
- `armedRoutesOnIndependentMountsDoNotShare` keeps its inherited `QSKIP` guards for hosts without two
  independent mounts; nothing was added or removed there.
