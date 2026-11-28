ALREADY-FIXED

# Cluster new-p21-209-port: trackLevelBar dereferences the mixer and channel strip without null checks

**Verdict: ALREADY-FIXED on `bugs/qwen-new-p21-209-port-port` (product code at `3f0657056d`, unchanged by this
report).** No product change was needed and none was made; this report is the only file in its commit. The body the finding describes was real, and the branch no
longer reads the mixer or a channel strip in that function at all: it reads the track's own `AudioBusHandle` behind a
null check.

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
- `tests/src/gui/TrackIconsLevelBarTest.cpp:251-289` (`aTrackLevelBarReadsItsOwnTrackNotTheSharedMixerChannel`) is the
  branch's regression test for exactly this: two sample tracks both routed to channel 2 (`:265-266`), the channel's
  RMS set to 0.9 (`:267-268`), the playing track's bus given 0.9 (`:269`), then the playing bar must be
  `pal.meterHigh` (`:270`) and the quiet bar `pal.control` (`:271`). `:279-288` is the null case: a bar whose track
  was deleted reads silence rather than a dead pointer.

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
  that commit's version of the file byte for byte. `logs/evidence-1-old-vs-new.txt` holds the old and current bodies
  side by side and the commit's diff.

## Why ALREADY-FIXED, not REAL and not FALSE-POSITIVE

- **Not REAL today.** The two dereferences the finding names (`Engine::mixer()`, the `MixerChannel*`) are gone from
  `trackLevelBar`; the value now comes from `AudioBusHandle::takePeak()`, and the only pointer that can be null (the
  bus) is checked at `src/gui/LevelBar.cpp:113`. The track pointer cannot dangle: it is held in a `QPointer` and read
  through `watched.data()`, which is null after the track's deletion, and `qobject_cast` of a null pointer returns
  null.
- **Not FALSE-POSITIVE.** The defect was real in the old body: `Engine::mixer()` (line 108-109 of `da48346fe1`) and
  `strip` (line 110) were dereferenced with no null check. The fix removed the access rather than adding checks, which
  also fixed the behaviour that one playing track lit every meter.

## RED/GREEN proof: the branch's test catches the pre-fix body

This is procedure step 4b adapted to a no-product-change verdict. There is no product diff of mine to reverse, so the
historical fix itself was reversed: the pre-fix file was written over `src/gui/LevelBar.cpp`, the test target rebuilt,
the test run, and then the file restored byte for byte (`git diff --exit-code` = 0).

`$LOGS` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-209-port.r8/logs`; the worktree is
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-209-port`. Each log ends with its
own `EXIT=` line.

| Step | Command | Exit | Evidence |
|---|---|---|---|
| GREEN baseline | `cd build/tests && ctest -R '^TrackIconsLevelBarTest$' --output-on-failure > $LOGS/test-5-green.log 2>&1; echo "EXIT=$?" >> $LOGS/test-5-green.log` | 0 | 1/1 passed, 10.12 s |
| Reverse the historical fix | `git show 693073c624^:src/gui/LevelBar.cpp > src/gui/LevelBar.cpp` (backup first: `cp src/gui/LevelBar.cpp $LOGS/LevelBar.cpp.head`) | 0 | `logs/evidence-4-revert2.log`: `1 file changed, 6 insertions(+), 9 deletions(-)` |
| RED build | `cmake --build build --target TrackIconsLevelBarTest -j4 > $LOGS/build-4-red.log 2>&1; echo EXIT=$? >> $LOGS/build-4-red.log` | 0 | "Built target TrackIconsLevelBarTest" |
| RED test | `cd build/tests && ctest -R '^TrackIconsLevelBarTest$' --output-on-failure > $LOGS/test-6-red.log 2>&1; echo "EXIT=$?" >> $LOGS/test-6-red.log` | 8 | `FAIL! : aTrackLevelBarReadsItsOwnTrackNotTheSharedMixerChannel()` `Actual (pixelOf(*quietBar, 3, 21)): #ffff5468` / `Expected (pal.control): #ff292d33`, `Loc: [../../tests/src/gui/TrackIconsLevelBarTest.cpp(271)]`; "0% tests passed, 1 tests failed out of 1" |
| Restore the fix | `cp $LOGS/LevelBar.cpp.head src/gui/LevelBar.cpp` | 0 | `logs/evidence-5-restore2.log`: `RESTORE_DIFF_EXIT=0`, `git status --porcelain` empty |
| GREEN build | `cmake --build build --target TrackIconsLevelBarTest -j4 > $LOGS/build-5-restore-green.log 2>&1; echo EXIT=$? >> $LOGS/build-5-restore-green.log` | 0 | "Built target TrackIconsLevelBarTest" |
| GREEN test | `cd build/tests && ctest -R '^TrackIconsLevelBarTest$' --output-on-failure > $LOGS/test-7-green.log 2>&1; echo "EXIT=$?" >> $LOGS/test-7-green.log` | 0 | "100% tests passed out of 1" |
| GREEN, the one case | `cd build/tests && ./TrackIconsLevelBarTest aTrackLevelBarReadsItsOwnTrackNotTheSharedMixerChannel > $LOGS/test-8-green-case.log 2>&1; echo "EXIT=$?" >> $LOGS/test-8-green-case.log` | 0 | "Totals: 3 passed, 0 failed, 0 skipped" |

With the pre-fix body the quiet track's bar painted `#ffff5468`, the meter-high colour, because the old code read the
shared channel; with the branch's code it stays `pal.control`. The test is not mine - it shipped with `693073c624` -
so this run proves it pins the fix rather than adding a new one.

## Gates

`cd <worktree> && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` with the output
in `logs/feature-check-1.log`, exit 0:

```
feature-check kads-new-p21-209-port (base 3f0657056, 0 changed files; ...)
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

Re-run with the report in the tree (`logs/feature-check-3.log`): the same table, `1 changed files` (this report),
`RESULT: PASS`, `EXIT=0`.

## Self-check

1. **Does the regression test fail with the product change reverted, and pass with it?** Yes, and the exit codes are
   above: `TEST-6-RED` exit 8 (`logs/test-6-red.log`, failure at `tests/src/gui/TrackIconsLevelBarTest.cpp:271`),
   `TEST-7-GREEN` exit 0 (`logs/test-7-green.log`), with the fixed file restored and `git diff --exit-code` at 0
   (`logs/evidence-5-restore2.log`). There is no product change of mine to reverse; the reverse applied is the
   historical fix commit's file, which is the same thing for this verdict.
2. **Is the test deterministic?** The failing assertion is the plain `QCOMPARE` at `TrackIconsLevelBarTest.cpp:271`,
   evaluated once, right after the channel RMS values are set at `:267-268`; it does not wait for anything. The level
   is injected, not played: `playing->audioBusHandle()->recordPeak(0.9f)` at `:269` and
   `mixerChannel(2)->m_rmsLeft/m_rmsRight.set(0.9f)` at `:267-268` are the seam. There are no sleeps and no
   wall-clock comparisons; the `QTRY_COMPARE`/`QTRY_VERIFY` calls at `:270`, `:273`, `:286`, `:287` poll a condition
   in the event loop (the existing test's design), and none of them is the assertion that fails in the RED run.
3. **Is the fix at the cause and complete - every caller and sibling checked?** There is one definition
   (`src/gui/LevelBar.cpp:104`) and two callers, `src/gui/tracks/InstrumentTrackView.cpp:160` and
   `src/gui/tracks/SampleTrackView.cpp:120`; both pass `getTrack()` of a live view and a real settings widget, and
   both get the same guarded function. The sibling meter that also builds a `LevelBar` with a raw pointer,
   `src/gui/shell/InspectorChannelRouting.cpp:190-195`, guards its source itself (`if (watched.isNull())` at `:192`).
   `src/gui/shell/ChannelLevelMeter.cpp:100` guards its channel the same way (`channel != nullptr ? ... : 0.f`). The
   mixers' own `Mixer::mixerChannel()` has a testing-seam range guard at `include/Mixer.h:663-669`; the fixed function
   no longer calls it.
4. **No collateral damage?** None, because no product byte changed: after the RED cycle, `git diff --exit-code --
   src/gui/LevelBar.cpp` exited 0 and `git status --porcelain` printed nothing (`logs/evidence-5-restore2.log`). Old
   projects and saved data take the same code paths as before, and no limit or check was added anywhere, so no other
   caller can be rejected by this work.
5. **ALREADY-FIXED evidence:** `src/gui/LevelBar.cpp:104-115` (no mixer or channel access; `bus != nullptr` check at
   `:113`) and `include/AudioBusHandle.h:161-169` (the atomic source), with `logs/ancestry-1.log` showing
   `ANCESTOR_EXIT=0` for `693073c624` and `SAME_AS_FIX_COMMIT_EXIT=0` for the file against that commit.

## Realtime, undo and commands

The product code this verdict reports is unchanged by this session. For the record: the source the meter reads,
`AudioBusHandle::takePeak()`, is a single relaxed atomic exchange on the interface thread; nothing on the audio
thread allocates, frees, locks, waits or logs. No control command was added or changed, so `ControlCommandsSnapshot`
is untouched, and undo is unaffected.

## Other findings

Not fixed here (outside this finding):

- `src/gui/MixerWindows.cpp:92-93` dereferences `Engine::mixer()->mixerChannel(0)` into `master` and reads
  `master->m_rmsLeft` with no null check - the same shape as this finding, in the mixer window's master meter, not in
  `trackLevelBar`. It is safe in practice only because channel 0 always exists while the engine is up.
- `include/LevelBar.h:66` still describes the function as "a LevelBar on @a track's mixer channel, after its fader (the
  channel's RMS)", which contradicts the implementation at `src/gui/LevelBar.cpp:104-115`. A stale comment, not a
  defect, and changing it would touch a GUI header for no behavioural gain.
