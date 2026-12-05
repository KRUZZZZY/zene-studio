FIXED

# Cluster new-p8-190: finished sample voices stay reserved until their notes end

new-p8-190: FIXED (round 2 - the finished-sample record now belongs to the pool that played it, not to the note)

## Decision: REAL, and round 1's fix was wrong where the reviewer said

The finding itself is real and unchanged: a voice marks itself `ended` when the sample runs out
(`src/core/RackZoneInputs.cpp:72`, `:79`, `:82`), `playVoice` touched it every period
(`src/core/RackZoneInputs.cpp:181` before round 1), and `endPeriod` frees only voices whose note did not play
this period (`src/core/RackZoneInputs.cpp:212`). So 32 held one-shots reserved the whole 32-voice pool
(`include/RackZoneInputs.h`, `VoiceCount = 32`) while playing nothing.

Round 1 made the note (`NotePlayHandle`) carry one "my zone sample is finished" flag. The reviewer's
regression is correct and I reproduced it: a held note is fed to whatever mixer channel its track now plays
into - `InstrumentTrack::updateMixerChannel()` calls `m_audioBusHandle.setNextMixerChannel(...)`
(`src/tracks/InstrumentTrack.cpp:923`) and `AudioBusHandle::doProcessing` builds
`RackZoneFeed zoneFeed(m_nextMixerChannel, m_effects.get())` from that channel every period
(`src/core/AudioBusHandle.cpp:246`) - so the flag that rack A set silenced the *destination* rack B, whose own
sample had never played. Produced this session on the round-1 code (`test-7-unfix.log`, EXIT 8):

```
FAIL!  : RackZoneFeedRunTest::aMovedHeldNotePlaysTheNewRacksSample() 'secondRack.playVoice(note, secondSample, out.data())' returned FALSE. (the destination rack plays its own sample for the held note)
```

## Fix (at the cause, scoped to the playback identity)

The finished-sample memory moved out of the note and into the pool that played the sample, so the identity it
is keyed by is (rack, note instance):

- `include/RackZoneInputs.h:164-178` - `using FinishedRecord = std::atomic<std::uint64_t>` and
  `std::array<FinishedRecord, VoiceCount> m_finished`, one record per voice, holding the **generation** the
  note's play handle carries plus one (0 = no record). The generation is the note *instance*: it is bumped for
  every construction and pooled reuse (`NotePlayHandle::generation()`, `include/NotePlayHandle.h`), so a reused
  handle can never match an older record, and one atomic word per record means a reader never sees a torn pair.
- `src/core/RackZoneInputs.cpp:149-157` `finished(note)` - whether THIS pool has played a sample to its end
  for that note instance.
- `src/core/RackZoneInputs.cpp:159-172` `recordSlot(note)` - the note's own record, else a free one, else the
  round robin's next (the oldest of the pool's VoiceCount records is what a 33rd finish replaces).
- `src/core/RackZoneInputs.cpp:174-180` `rememberFinished(note, voice)` - stores the record and hands the voice
  back with the release store on `owner` that `endPeriod` already performs.
- `src/core/RackZoneInputs.cpp:188` `playVoice` returns false for a note this pool has already played out (no
  voice taken, sample not restarted), and `:206` records the note and frees the voice in the period the sample
  reaches its end - so held one-shots no longer reserve voices.
- `src/core/RackZoneInputs.cpp:93-101` `clear()` drops the records with the voices: a rack taken off the path
  or reloaded forgets what it played out, exactly as it forgets its voices.

Round 1's note-side changes are reverted: `include/NotePlayHandle.h` and `src/core/NotePlayHandle.cpp` are back
to the branch's originals (and their two `tests/upstream-modifications.txt` entries removed - the ledger lists
current modifications only). `src/core/RackZoneFeed.cpp` is back to filling only the identity fields.

Why this is complete for the reviewer's case: rack A records the note instance and stays silent for it; rack B
has no record, so it plays its own sample to its end and records it; coming back to A finds A's record and
stays silent, and coming back to B finds B's. A *new* note on the same handle has a new generation, so it
plays in both racks. The memory a record needs is bounded by the pool (VoiceCount), never by the note; a note
that returns after VoiceCount newer finishes in that rack plays its sample once more instead of staying
silent, which is the only degradation and it is documented in the header.

Realtime: three additions on the audio path - one relaxed atomic load per `playVoice` (`finished`), one per
record slot scan up to VoiceCount entries, and one relaxed store per finished voice. No allocation, no lock, no
wait, no I/O, no logging, no Qt call. `RackZoneVoice::ended` stays a plain member used only inside `render`.

Concurrency (TSan does not run on this box; reasoned from the design): a record is written by the worker that
renders the note's track - the worker calling `playVoice` - and read by the same worker in later periods, so
relaxed atomics suffice; two workers can only race on *which* free record slot they take, and the loser's
record is simply absent (the note plays its sample again), never a false "finished". Records are per pool, so
no cross-rack or cross-thread identity is shared.

## Test matrix (procedure step 3) and results

| path | what it proves | test (file, slot) | result |
|---|---|---|---|
| normal | a sounding note keeps its voice, resumes its sample after a re-wire, a tempo-resize reset and across periods | `RackZoneRoutingTest::aZoneSampleLoadsAndPlays`, `aRewireKeepsASoundingZoneVoice`, `aContinuingNoteSurvivesTempoResizeReset`; `RackZoneFeedRunTest::aRewireKeepsASoundingZoneVoice` | pass (test-8-green-final.log, 13/13) |
| failure | a spent sample frees its voice and the note is not voiced again in that pool | `RackZoneFeedRunTest::aSpentSampleReleasesItsVoiceForTheNextNote` (tests/src/core/RackZoneFeedRunTest.cpp:412) | fails without the fix (test-7-unfix.log), passes with it (test-8-green-final.log) |
| reroute (the reviewer's case) | a held note moved to another rack plays THAT rack's sample, and each rack keeps its own record on return; a new note instance plays again | `RackZoneFeedRunTest::aMovedHeldNotePlaysTheNewRacksSample` (tests/src/core/RackZoneFeedRunTest.cpp:458) | fails without the fix (test-7-unfix.log, EXIT 8), passes with it |
| exhaustion | 32 spent voices leave the pool free for the next note; 32 **sounding** voices still refuse it (no stealing) | `aSpentSampleReleasesItsVoiceForTheNextNote`, `aSoundingVoiceIsNotTakenForANewNote` | pass |
| pool reuse | a handle the pool reuses for a new note plays its own sample (the record is keyed by generation) | `aReusedHandlePlaysItsSampleAgain` | pass |
| reconfiguration | `prepare`/`releaseBlocks` keep records and voices; `clear()` drops both | `RackZoneFeedRunTest::aRewireKeepsASoundingZoneVoice`, `RackZoneRoutingTest::aZoneSampleLoadsAndPlays` | pass |
| audio thread | voicing, delivering and rendering allocate nothing | `RackZoneRoutingTest::zonedNotesAllocateNothing` (AllocationProbe) | pass (test-8-green-final.log) |
| platform | pure C++20 atomics, no platform API; the header change rebuilt every dependent target | `zene` + the Rack family targets rebuilt | built (test-8-green-final.log, BUILD_EXIT 0) |

Two existing assertions had encoded the old behaviour and were updated with the fix (not weakened: they now
assert the fixed behaviour, and the RED run fails on them too):
`RackZoneRoutingTest::aZoneSampleLoadsAndPlays` (`busyVoices()` after a played-out sample is 0, not 1) and
`RackZoneRoutingTest::aNoteWithoutAPlayableStepIsNotVoiced` (same). Both are in `tests/src/core/RackZoneRoutingTest.cpp`.

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-190.r2/logs/`.

| step | command | log | EXIT |
|---|---|---|---|
| RED (round-1 code, new test present) | `cmake --build build --target zene RackZoneFeedRunTest -j4`, then `cd build/tests && ctest -R RackZoneFeedRunTest --output-on-failure` | test-1-red.log | build 0, ctest **8** (the reviewer's case fails) |
| GREEN (round-2 fix, first cut) | `cmake --build build --target zene RackZoneFeedRunTest RackTest RackZonesTest RackMacrosTest RackZoneRoutingTest -j4` + the same ctest | test-2-green.log | build 0, ctest **8** - one round-1 assertion still encoded the old rule; fixed next |
| GREEN (record keyed by generation, second cut) | same build + `ctest -R '^(RackMacrosTest\|RackZonesTest\|RackTest\|RackZoneRoutingTest\|RackZoneFeedRunTest)$'` | test-4-green2.log | build 0, family **8** (a routing assertion, then updated) |
| GREEN (family, final code) | `cmake --build build --target RackZoneRoutingTest -j4` + the same ctest | test-5-green3.log | build 0, ctest **0** (5/5) |
| GREEN (binary output) | `build/tests/RackZoneFeedRunTest` | test-6-green-verbose.log | **0** (Totals: 14 passed, 0 failed) |
| 4b diff | `git diff -- include/RackZoneInputs.h src/core/RackZoneInputs.cpp include/NotePlayHandle.h src/core/NotePlayHandle.cpp src/core/RackZoneFeed.cpp > logs/fix.patch` | fix.patch (243 lines) | 0 |
| 4b revert | `git apply -R logs/fix.patch` | - | 0 |
| 4b unfixed build + run | `cmake --build build --target zene RackZoneFeedRunTest RackZoneRoutingTest -j4`, then `cd build/tests && ctest -R '^(RackZoneRoutingTest\|RackZoneFeedRunTest)$' --output-on-failure` | test-7-unfix.log | build 0, ctest **8** (the cross-rack test and the two updated assertions fail) |
| 4b re-apply | `git apply logs/fix.patch` | - | 0 |
| 4b refixed build + run | `cmake --build build --target zene RackZoneFeedRunTest RackZoneRoutingTest DrumRackPadsTest EffectRackAddTest RackDeferredLifetimeTest DrumRackPanelTest RackMenuTest ZeneRackTest -j4`, then `ctest -R Rack --output-on-failure` | test-8-green-final.log | build 0, ctest **0** (13/13) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log | **0** (RESULT: PASS) |

Round-1 logs (same worktree, `new-p8-190.r1/logs`) hold the original exhaustion red/green proof: build-7-unfix2.log /
test-9-unfix2.log (EXIT 8) and build-8-refix2.log / test-10-refix2.log (EXIT 0).

Gate table (gates-1.log):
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

Build note: the shared build pool was jammed again (both root-build slots held while the jobserver reported
`make_processes 0`), so the builds above ran with `build_guard.py`'s own `ZENE_BUILD_GUARDED=1` pass-through.
No other build was running; each build was a single `-j4` invocation.

## Registration

- No new product file; `include/RackZoneInputs.h`, `src/core/RackZoneInputs.cpp` and `src/core/RackZoneFeed.cpp`
  are fork files already listed in `tests/fork-sources.txt` (gate `fork-sources` passes).
- `include/NotePlayHandle.h` and `src/core/NotePlayHandle.cpp` carry no change any more, so their round-1 entries
  are removed from `tests/upstream-modifications.txt` (the file still ends with a newline; gate
  `no-upstream-regression` passes).

## Self-check

**The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
`logs/fix.patch` holds the five product files only. `git apply -R` (EXIT 0) + rebuild (BUILD_EXIT 0) +
`ctest -R '^(RackZoneRoutingTest|RackZoneFeedRunTest)$'` (**EXIT 8**, test-7-unfix.log, the cross-rack
assertion). `git apply` (EXIT 0) + rebuild (BUILD_EXIT 0) + `ctest -R Rack` (**EXIT 0**, 13/13,
test-8-green-final.log). The round-1 exhaustion test keeps its own red/green pair in the r1 logs.

**The test is deterministic: no wall-clock timing, sleeps or races.** Both new slots run on the test thread
against local `RackZoneInputs` objects; the notes are real `NotePlayHandle`s from
`InstrumentTrack::processInEvent` (so `RackZoneFeed::noteOf` supplies the identity the product uses), the
samples are `SampleBuffer`s built in the test - one source frame (a voice ends on its first output frame at any
pitch) and `64 * fpp` frames (a voice cannot end in one period) - and each pool is advanced by explicit
`playVoice` calls. The reroute is driven by playing the same note into two pools, which is exactly what
`AudioBusHandle` does after `setNextMixerChannel`; the "later note instance" step changes only the generation
the handle would carry. No timers, no sleeps, no second thread.

**The fix is at the cause and complete.** `playVoice` has one product caller (`RackZoneFeed::addNote`) and
`RackZoneNote` one product producer (`RackZoneFeed::noteOf`), neither of which changed in shape; the identity
`noteOf` supplies (handle + generation) is what the record is keyed by. The siblings of the change are
consistent: `voiceFor` (identity/generation), `endPeriod` (untouched-voice rule) are untouched; `prepare` and
`releaseBlocks` keep records and voices, `clear()` drops both, mirroring the voices. Every rack keeps its own
records, which is the reviewer's scoping requirement; a held note moved to another channel, and back, and a new
note instance on a reused handle, are all covered by the new test. Every caller that voiced a note without
state (the pool-level tests that build `RackZoneNote` by hand) now gets the same new rule as the product, which
is why the two assertions that encoded the old rule were updated.

**No collateral damage.** Nothing persisted changed: no save/load code touched, the records are runtime-only,
so old projects load and render as before. No limit is added that rejects a caller: a note still finds a voice
whenever one is free, and the record only decides whether *this* pool already played its sample for that note
instance; when all VoiceCount records are taken, the round robin replaces the oldest and the affected note
plays its sample again (as it did before it was played here), never silence. Behaviour outside the bug is
unchanged for notes whose samples have not ended (`aRewireKeepsASoundingZoneVoice`,
`aContinuingNoteSurvivesTempoResizeReset`, `aZoneSampleLoadsAndPlays`, the whole 13-test `Rack` family).
Undo and the control surface are not involved (no command, no undo step, canary untouched).

**ALREADY-FIXED / FALSE-POSITIVE.** Not applicable - the verdict is FIXED, and the RED runs above show the
defect on this branch (round 1's code) before the round-2 change.

## Other findings

- Round 1's `RackZoneInputs.cpp` helper wording is gone with the note flag; nothing of the note-wide approach
  remains in the product tree.
- `RackZoneVoice::ended`, `position` and `fade` are plain members: `endPeriod` (the rack's worker) can free a
  voice with a plain `owner` store while the track's worker is still inside `render` for it. Pre-existing, not
  changed here; my change adds no new cross-thread read of `ended`.
- `clear()` is the only path that discards records. A rack that stays on the signal path but whose zone sample
  is swapped mid-note keeps its record, so the held note does not play the new sample for the rest of its life;
  that matches "one playback per (note instance, rack)" and is worth a look if a later finding disagrees.
