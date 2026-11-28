ALREADY-FIXED

# Cluster new-p21-209-port: trackLevelBar dereferences the mixer and channel strip without null checks

**Verdict: ALREADY-FIXED on `bugs/qwen-new-p21-209-port-port` (product code at `3f0657056d`).** No product byte was
changed: the fix belongs to commit `693073c624`, which this branch carries. This round adds one regression slot of the
branch's own, `tests/src/gui/TrackIconsLevelBarTest.cpp:291-309` `aTrackWhoseChannelIsSilentStillShowsItsOwnOutput`,
so the proof is a test this branch owns rather than one inherited from the fix commit.

## The finding

Luna's patrol: "Port: trackLevelBar dereferences the mixer and channel strip without null checks." Its line numbers
are historical.

## Code evidence in this tree

- `src/gui/LevelBar.cpp:104-115` is the whole function now. It keeps a `QPointer<Track>` (`:106`), finds the track's
  own bus (`:110-112`) and returns `bus != nullptr ? bus->takePeak() : 0.f` (`:113`). The file contains no
  `Engine::mixer()` call and no `MixerChannel` access; `Mixer.h` and `Engine.h` are not even included any more
  (the includes are `AudioBusHandle.h` at `:34`, `InstrumentTrack.h` at `:37`, `SampleTrack.h` at `:38`).
- `include/AudioBusHandle.h:161-169` is that source: one `std::atomic<float>`, read with
  `m_peak.exchange(0.f, std::memory_order_relaxed)` at `:169`, written lock-free by `recordPeak()` at `:164-168`. Its
  comment at `:161-163` states the contract the fix follows: the header meter takes the track's own output because
  every track feeds Master, so the channel's level lit every track's meter.
- `tests/src/gui/TrackIconsLevelBarTest.cpp:251-289` (`aTrackLevelBarReadsItsOwnTrackNotTheSharedMixerChannel`, added
  by the fix commit) pins one direction: a track whose shared channel is loud but which made no sound must stay
  silent.
- `tests/src/gui/TrackIconsLevelBarTest.cpp:291-309` (`aTrackWhoseChannelIsSilentStillShowsItsOwnOutput`, added in
  this round) pins the complement: a track whose shared channel is dead quiet but whose own bus carries a peak must
  show that peak. It sets channel 2's RMS to 0 (`:300-301`), injects `recordPeak(0.9f)` on the track's own bus
  (`:302`), shows the bar (`:305`) and requires the meter-high colour at `:307`. The pre-fix body reads channel 2
  instead, so it returns `std::max(0.f, 0.f) = 0.f` and the bar stays empty - the RED run below shows exactly that.

## The code the finding describes, and the commit that removed it

Pre-fix body, `git show da48346fe1:src/gui/LevelBar.cpp:103-112` (copy in `logs/evidence-1-old-vs-new.txt`):

```cpp
LevelBar* trackLevelBar(Track* track, QWidget* parent)
{
	const QPointer<Track> watched(track);
	return new LevelBar([watched] {
		const IntModel* channel = watched.isNull() ? nullptr : watched->mixerChannelModel();
		if (channel == nullptr || channel->value() < 0 || channel->value() >= Engine::mixer()->numChannels()) { return 0.f; }
		const MixerChannel* strip = Engine::mixer()->mixerChannel(channel->value());
		return std::max(strip->m_rmsLeft.get(), strip->m_rmsRight.get());
	}, QObject::tr("The track's level"), parent);
}
```

The channel model and its range were checked, but `Engine::mixer()` was dereferenced twice with no null check
(`:108-109`) and the returned strip with none either (`:110`). That is the finding's description precisely.

- `693073c624` ("fix(fundamentals): ruler, loop handles, note entry, per-track meters, Sync label") replaced that body
  with the bus read. Its message names the reason: "a track header's level bar reads that track's own output
  (AudioBusHandle::recordPeak/takePeak, lock-free) instead of its mixer channel's level, which every track routed to
  Master shared".
- `logs/ancestry-1.log`: `git merge-base --is-ancestor 693073c624 HEAD` gave `ANCESTOR_EXIT=0`, and
  `git diff --quiet 693073c624 HEAD -- src/gui/LevelBar.cpp` gave `SAME_AS_FIX_COMMIT_EXIT=0`, so the branch carries
  that commit's version of the file byte for byte.

## Why ALREADY-FIXED, not REAL and not FALSE-POSITIVE

- **Not REAL today.** The two dereferences the finding names (`Engine::mixer()`, the `MixerChannel*`) are gone from
  `trackLevelBar`; the value now comes from `AudioBusHandle::takePeak()`, and the only pointer that can be null (the
  bus) is checked at `src/gui/LevelBar.cpp:113`. The track pointer cannot dangle: it is held in a `QPointer` and read
  through `watched.data()`, which is null after the track's deletion, and `qobject_cast` of a null pointer returns
  null.
- **Not FALSE-POSITIVE.** The defect was real in the old body: `Engine::mixer()` (lines 108-109 of `da48346fe1`) and
  `strip` (line 110) were dereferenced with no null check. The fix removed the access rather than adding checks, which
  also fixed the behaviour that one playing track lit every meter.

## RED/GREEN proof: the new slot catches the pre-fix body

`$LOGS` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-209-port.r9/logs`; the worktree is
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-209-port`. Every log ends with its
own `EXIT=` line. The only product file touched, and only temporarily, is `src/gui/LevelBar.cpp`; the test file is the
branch's change.

| Step | Command | Exit | Evidence |
|---|---|---|---|
| Build with the new slot | `cmake --build build --target TrackIconsLevelBarTest -j4 > $LOGS/build-1.log 2>&1; echo EXIT=$? >> $LOGS/build-1.log` | 0 | "Built target TrackIconsLevelBarTest" |
| Suite, branch code | `cd build/tests && ctest -R '^TrackIconsLevelBarTest$' --output-on-failure > $LOGS/test-1.log 2>&1; echo "EXIT=$?" >> $LOGS/test-1.log` | 0 | "100% tests passed out of 1" |
| New slot alone, branch code | `cd build/tests && ./TrackIconsLevelBarTest aTrackWhoseChannelIsSilentStillShowsItsOwnOutput > $LOGS/test-2-newslot.log 2>&1; echo "EXIT=$?" >> $LOGS/test-2-newslot.log` | 0 | "Totals: 3 passed, 0 failed, 0 skipped" |
| Restore the pre-fix body only | `git show 693073c624^:src/gui/LevelBar.cpp > src/gui/LevelBar.cpp` | 0 | `logs/evidence-1-revert.log`: `1 file changed, 6 insertions(+), 9 deletions(-)` against HEAD |
| RED build | `cmake --build build --target TrackIconsLevelBarTest -j4 > $LOGS/build-2-red.log 2>&1; echo EXIT=$? >> $LOGS/build-2-red.log` | 0 | "Built target TrackIconsLevelBarTest" |
| RED suite | `cd build/tests && ctest -R '^TrackIconsLevelBarTest$' --output-on-failure > $LOGS/test-3-red.log 2>&1; echo "EXIT=$?" >> $LOGS/test-3-red.log` | 8 | `logs/test-4-red-newslot.log` names the failure: `FAIL! : TrackIconsLevelBarTest::aTrackWhoseChannelIsSilentStillShowsItsOwnOutput()`, `Actual (pixelOf(*bar, 3, 21)): #ff292d33`, `Expected (pal.meterHigh): #ffff5468`, `Loc: [../../tests/src/gui/TrackIconsLevelBarTest.cpp(307)]` |
| RED, new slot alone | `cd build/tests && ./TrackIconsLevelBarTest aTrackWhoseChannelIsSilentStillShowsItsOwnOutput > $LOGS/test-4-red-newslot.log 2>&1; echo "EXIT=$?" >> $LOGS/test-4-red-newslot.log` | 1 | the failure block quoted here; "Totals: 2 passed, 1 failed" |
| Restore the product file | `git checkout -- src/gui/LevelBar.cpp` | 0 | `logs/evidence-2-restore.log`: `PRODUCT_DIFF_EXIT=0`; `git status --porcelain` shows only the test file |
| GREEN build | `cmake --build build --target TrackIconsLevelBarTest -j4 > $LOGS/build-3-green.log 2>&1; echo EXIT=$? >> $LOGS/build-3-green.log` | 0 | "Built target TrackIconsLevelBarTest" |
| GREEN suite | `cd build/tests && ctest -R '^TrackIconsLevelBarTest$' --output-on-failure > $LOGS/test-5-green.log 2>&1; echo "EXIT=$?" >> $LOGS/test-5-green.log` | 0 | "100% tests passed out of 1" |
| GREEN, new slot alone | `cd build/tests && ./TrackIconsLevelBarTest aTrackWhoseChannelIsSilentStillShowsItsOwnOutput > $LOGS/test-6-green-newslot.log 2>&1; echo "EXIT=$?" >> $LOGS/test-6-green-newslot.log` | 0 | "Totals: 3 passed, 0 failed, 0 skipped" |

The RED failure is the old code returning the shared channel's silence: `#ff292d33` is `pal.control`, the empty meter,
where `#ffff5468` (`pal.meterHigh`) was required. With the branch's code the bar reads its own bus and lights up.

## Gates

`cd <worktree> && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`, output in
`logs/feature-check-1.log`, exit 0:

```
feature-check kads-new-p21-209-port (base 3f0657056, 2 changed files; ...)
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

The test file is already registered as a fork source, so no list file changed; the new slot adds no product file.

## Self-check

1. **Does the regression test fail with the product change reverted, and pass with it?** Yes: `test-3-red.log` exit 8
   (the failure names `aTrackWhoseChannelIsSilentStillShowsItsOwnOutput` at `TrackIconsLevelBarTest.cpp:307`) and
   `test-5-green.log` exit 0, with the product file restored byte for byte (`evidence-2-restore.log`,
   `PRODUCT_DIFF_EXIT=0`). The reverted code is the historical body `git show 693073c624^:src/gui/LevelBar.cpp`, the
   code this branch's fix replaced; no product change of this round was reverted because there is none.
2. **Is the test deterministic?** Yes. The level is injected, never played: `recordPeak(0.9f)` on the track's own bus
   (`:302`) and `m_rmsLeft/m_rmsRight.set(0.f)` on channel 2 (`:300-301`); `initTestCase` stops the audio device
   (`:108`), so nothing overwrites the readings. The failure in the RED run is the `QTRY_COMPARE` at `:307` timing out
   against a value that never changes, not a race: the old code returned the channel's constant 0. There are no
   sleeps and no wall-clock comparisons; `QTRY_COMPARE` polls the event loop for the paint.
3. **Is the fix at the cause and complete - every caller and sibling checked?** The product fix is unchanged and
   already complete at the cause. There is one definition (`src/gui/LevelBar.cpp:104`) and two callers,
   `src/gui/tracks/InstrumentTrackView.cpp:160` and `src/gui/tracks/SampleTrackView.cpp:120`, both passing
   `getTrack()` of a live view; both get the same guarded function. The sibling meter that also builds a `LevelBar`
   from a raw pointer, `src/gui/shell/InspectorChannelRouting.cpp:190-195`, guards its source itself at `:192`, and
   `src/gui/shell/ChannelLevelMeter.cpp:100` guards its channel (`channel != nullptr ? ... : 0.f`). This round's only
   change is a test slot calling the same public entry point.
4. **No collateral damage?** No product byte changed: `evidence-2-restore.log` shows `PRODUCT_DIFF_EXIT=0` after the
   RED cycle, and `git status --porcelain` lists only `tests/src/gui/TrackIconsLevelBarTest.cpp`. Old projects and
   saved data take the same code paths, and no limit or check was added anywhere. The new slot creates a track and a
   bar of its own and deletes the bar, so it adds no global state for later cases.
5. **Verdict evidence:** `src/gui/LevelBar.cpp:104-115` (no mixer or channel access; `bus != nullptr` at `:113`) and
   `include/AudioBusHandle.h:161-169` (the atomic source), with `logs/ancestry-1.log` showing `ANCESTOR_EXIT=0` for
   `693073c624` and `SAME_AS_FIX_COMMIT_EXIT=0` for the file against that commit.

## Realtime, undo and commands

The product code is unchanged by this round. For the record: the source the meter reads, `AudioBusHandle::takePeak()`,
is a single relaxed atomic exchange on the interface thread; nothing on the audio thread allocates, frees, locks,
waits or logs. No control command was added or changed, so `ControlCommandsSnapshot` is untouched, and undo is
unaffected.

## Other findings

Not fixed here (outside this finding):

- `src/gui/MixerWindows.cpp:92-93` dereferences `Engine::mixer()->mixerChannel(0)` into `master` and reads
  `master->m_rmsLeft` with no null check - the same shape as this finding, in the mixer window's master meter, not in
  `trackLevelBar`. It is safe in practice only because channel 0 always exists while the engine is up.
- `include/LevelBar.h:66` still describes the function as "a LevelBar on @a track's mixer channel, after its fader (the
  channel's RMS)", which contradicts the implementation at `src/gui/LevelBar.cpp:104-115`. A stale comment, not a
  defect, and changing it would touch a GUI header for no behavioural gain.
