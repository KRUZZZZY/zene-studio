FIXED

# Cluster new-p15-82 — a retrigger that changes a MIDI part's channel left the old channel's modulation voice running

## What is wrong (evidence)

`InstrumentTrack::sendNoteOn` (`src/tracks/InstrumentTrackNotes.cpp:321-347`) resolves two channels for a note: the channel its previous note-on went to (`previousChannel = m_midiParts.channelOfKey(...)`, `:332`) and the channel this one goes to (`channel = m_midiParts.noteOnChannel(...)`, `:333`). When the key is already sounding, it sends the instrument a note-off on `previousChannel` (`:337`), then the note-on on `channel` (`:343`) and tells the per-voice modulators about the new note-on (`noteVoiceChanged(true, channel, key, offset)`, `:344`).

The note-off path does the matching thing for its note-off (`src/tracks/InstrumentTrackNotes.cpp:374`: `noteVoiceChanged(false, channel, key, offset)` right after the instrument's note-off at `:373`). The retrigger branch sent the instrument's note-off at `:337` but never told the voice pool, so a retrigger that landed on another part's channel released the note on the old channel in the instrument and left its modulation voice live.

The voice pool is keyed by the triple (track, channel, key): `ModulationVoices::find` (`src/core/ModulationVoices.cpp:30-44`), `noteOn` (`:46-56`, which restarts only the same triple) and `noteOff` (`:111-126`, which frees only the exact triple), reached through `ModulationLayerPublisher::voiceChanged` (`src/core/ModulationLayerPublisher.cpp:100-118`) from `InstrumentTrack::noteVoiceChanged` (`src/tracks/InstrumentTrackNotes.cpp:417-420`). The release path can never end the old voice: `noteOffChannel` (`src/core/InstrumentMidiParts.cpp:70-76`) answers with the channel the *latest* note-on remembered, and `noteOnChannel` (`:54-66`) overwrote that when the retrigger landed. The orphan therefore keeps one of the pool's 64 slots and the per-voice modulator's cycle for the rest of the session; only disabling per-voice modulation empties the pool (`ModulationLayerPublisher.cpp:96`).

Reachable from the audio thread's note path (`InstrumentTrack::processOutEventImpl` → `sendNoteOn`, `src/tracks/InstrumentTrack.cpp:697-709`), which is why the code that is there is atomic-only.

Verdict: REAL.

## The fix

`src/tracks/InstrumentTrackNotes.cpp:338-341`:

```cpp
			// cluster new-p15-82: the note the old channel carried is over there, so a per-voice modulator's
			// voice on that channel ends with it. A retrigger on the same channel needs nothing - the note-on
			// below restarts that one voice.
			if (previousChannel != channel) { noteVoiceChanged(false, previousChannel, key, offset); }
```

It is called only when the channel changed. A same-channel retrigger must keep its single voice: `ModulationVoices::noteOn` restarts the voice with the same triple (`src/core/ModulationVoices.cpp:48-52`), and ending it first would free and re-claim a slot in the middle of the note for no reason and momentarily drop the voice a modulator follows. Only the channel change — the bug — ends the old voice.

Realtime: `noteVoiceChanged` (`src/tracks/InstrumentTrackNotes.cpp:417-420`) is a `Song::modulationLayer()` lookup and `ModulationLayerPublisher::voiceChanged`, which reads atomics and does a 64-slot scan in `ModulationVoices::noteOff`; no allocation, lock, log, signal or wait (`src/core/ModulationVoices.cpp:111-126`). The same call already runs on this audio-thread path from `sendNoteOff` (`:374`).

No header changed, so no target needs a header rebuild beyond the library. No control command, no saved-data format and no undo step is involved.

Callers and siblings checked:

- `sendNoteOff` (`src/tracks/InstrumentTrackNotes.cpp:349-378`) already pairs its instrument note-off with the voice-off.
- `releaseKeyswitch` (`:256-261`, reached from `sendArticulationEvents` `:247-253`) has no voice on purpose: a keyswitch is not a played note (the comment at `:248-249` says so).
- `NotePlayHandle.cpp:138` (`modulationLayer().noteStarted(...)`) stamps a trigger time; it starts no voice.
- Layers: when the base layer does not take the note (`m_layers.baseTakesNoteOn` false at `:327`), both the note-on and its voice change are skipped; `sendNoteOff` skips its note-off and voice-off symmetrically (`:352`).
- The running count (`m_runningMidiNotes`) is not touched, so overlapping same-key notes keep their rule (`aStrayNoteOffDoesNotReleaseAnOverlappingVoice`).
- Every voice start now has exactly one matching end: same-channel retrigger restarts, changed-channel retrigger ends then starts, release ends.

Edge cases: parts removed between the note-on and the retrigger (the fallback becomes `previousChannel`, the part channel `channel`, so the old voice is ended); `key` outside `[0, NumKeys)` (both note-on and voice change are inside the same guard); count zero (no retrigger, nothing to end).

## Regression test

`tests/src/core/InstrumentRoutingTest.cpp:253` (slot declaration) and `:279-324` (definition), `retriggerOnAnotherPartEndsThePreviousChannelsVoice`. It is defined in the test's main file rather than in `tests/src/core/InstrumentRoutingTestParts1.h` because that fixture header's code-line count is at the file-length ratchet: the first version pushed it to 503 and the gate failed (`gates-1.log`).

Test matrix:

1. Normal path: a note-on on part 1's channel leaves one voice (`:300-301`).
2. The bug: the same key retriggered at velocity 100, which part 2 claims (velocity 100 is note volume 156), moves channel 1 → 2. The instrument gets the note-off on channel 1, so the pool must hold the new note's voice only — one voice, not two (`:302-304`, the RED assertion).
3. Failure/release path: two note-ons are two held notes (the rule `aStrayNoteOffDoesNotReleaseAnOverlappingVoice` states), so the key is released twice; the second release ends the note on channel 2 and the pool is empty (`:307-309`). Without the fix the leaked channel-1 voice is still there.
4. What the instrument saw: exactly four events, on channels 1, 1, 2, 2 (`:312-317`) — the second event is the note-off whose voice the retrigger must end.
5. Exhaustion: not exercised. The fix only removes a voice, and a freed slot is claimable again (`ModulationVoices::claimable`), so it cannot make a note the unfixed code voiced go unvoiced; the pool's fill/drop/clear rules are already covered by `voicePoolIsFixed`, `clearingThePoolDoesNotHandOutAHalfFilledSlot`, `aClaimThatSpansAClearStaysOutOfThePool` and `aStaleClaimSnapshotCannotTakeANewerVoice` in the same test.
6. Determinism: no threads, sleeps, clocks or timers. The fixture stops the dummy audio device (`tests/src/core/RackTestSupport.h:212`), one `modulation.edit` on the test thread sets the per-voice runtime, and the pool is read synchronously after each `processOutEvent`. The seam is the real publisher's pool: `ModulationLayer::voices()` (`include/ModulationLayer.h:459`).
7. Platform: plain C++/Qt with no platform-specific API.

## Commands run and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-82.r1/logs`. Builds ran from the worktree root with `-j4`; tests ran from `build/tests`.

| # | Step | Command | EXIT | Evidence |
|---|---|---|---:|---|
| 1 | RED build (test only, unfixed code) | `cmake --build build --target InstrumentRoutingTest -j4 > .../build-1.log 2>&1` | 0 | built |
| 2 | RED test, first version of the test | `ctest -R '^InstrumentRoutingTest$' --output-on-failure > .../test-1-red.log 2>&1` | 8 | `FAIL! : ...retriggerOnAnotherPartEndsThePreviousChannelsVoice() 'modulation.voices().activeCount() == 1' returned FALSE` (`test-1-red.log`). Earlier assertions passed, so the parts routing and the voice plumbing work. |
| 3 | GREEN build (fix + family targets) | `cmake --build build --target InstrumentRoutingTest MidiInputTransformTest zene -j4 > .../build-2-green.log 2>&1` | 0 | `[100%] Built target zene` |
| 4 | GREEN test, first version | `ctest -R '^(InstrumentRoutingTest\|MidiInputTransformTest)$' --output-on-failure > .../test-2-green.log 2>&1` | 8 | `Actual (modulation.voices().activeCount()): 1  Expected (0): 0` (`test-2-green.log:26-29`). The test was wrong, not the product: two note-ons are two held notes, so one note-off leaves the second sounding. Test corrected to release twice. |
| 5 | GREEN build | `cmake --build build --target InstrumentRoutingTest -j4 > .../build-3-green.log 2>&1` | 0 | built |
| 6 | GREEN family | `ctest -R '^(InstrumentRoutingTest\|MidiInputTransformTest)$' --output-on-failure > .../test-3-green.log 2>&1` | 0 | `100% tests passed out of 2` |
| 7 | GREEN single test | `./InstrumentRoutingTest retriggerOnAnotherPartEndsThePreviousChannelsVoice > .../test-4-single-green.log 2>&1` | 0 | `PASS : ...retriggerOnAnotherPartEndsThePreviousChannelsVoice()` |
| 8 | Gates, first run | `python3 .../feature_check.py <worktree>` (saved in `.../gates-1.log`, exit line appended) | 1 | `FAIL file-length NEW: new file over 500 lines: tests/src/core/InstrumentRoutingTestParts1.h (503)`; the test body was moved to `InstrumentRoutingTest.cpp` |
| 9 | Step 4b RED, first version | `git diff -- src/tracks/InstrumentTrackNotes.cpp > .../fix.patch` (0); `git apply -R .../fix.patch` (0); `cmake --build build --target InstrumentRoutingTest -j4 > .../build-4-unfixed.log 2>&1` (0); `./InstrumentRoutingTest retriggerOnAnotherPartEndsThePreviousChannelsVoice > .../test-5-single-red.log 2>&1` | 1 | `Actual 2, Expected 1` at `InstrumentRoutingTestParts1.h(380)` |
| 10 | Step 4b GREEN, first version | `git apply .../fix.patch` (0); `cmake --build build --target InstrumentRoutingTest zene -j4 > .../build-5-reapplied.log 2>&1` (0); `./InstrumentRoutingTest retrigger... > .../test-6-single-reapplied-green.log 2>&1` | 0 | `PASS : ...retriggerOnAnotherPartEndsThePreviousChannelsVoice()` |
| 11 | Family after reapply | `ctest -R '^(InstrumentRoutingTest\|MidiInputTransformTest)$' --output-on-failure > .../test-7-family-green.log 2>&1` | 0 | `100% tests passed out of 2` |
| 12 | Green build after moving the test | `cmake --build build --target InstrumentRoutingTest -j4 > .../build-6-moved.log 2>&1` | 0 | built |
| 13 | Family after moving the test | `ctest -R '^(InstrumentRoutingTest\|MidiInputTransformTest)$' --output-on-failure > .../test-8-family-moved.log 2>&1` | 0 | `100% tests passed out of 2` |
| 14 | Single test after moving it | `./InstrumentRoutingTest retriggerOnAnotherPartEndsThePreviousChannelsVoice > .../test-9-single-moved.log 2>&1` | 0 | `PASS` |
| 15 | Gates, final code | `python3 .../feature_check.py <worktree>` (saved in `.../gates-2.log`) | 0 | all 8 gates `PASS`, `RESULT: PASS` |
| 16 | Step 4b RED, final files | `git diff -- src/tracks/InstrumentTrackNotes.cpp > .../fix.patch` (0); `git apply -R .../fix.patch` (0); `cmake --build build --target InstrumentRoutingTest -j4 > .../build-7-final-unfixed.log 2>&1` (0); `./InstrumentRoutingTest retriggerOnAnotherPartEndsThePreviousChannelsVoice > .../test-10-final-red.log 2>&1` | 1 | `Actual (modulation.voices().activeCount()): 2  Expected (1): 1`, `Loc: [../../tests/src/core/InstrumentRoutingTest.cpp(304)]` |
| 17 | Step 4b GREEN, final files | `git apply .../fix.patch` (0); `cmake --build build --target InstrumentRoutingTest zene -j4 > .../build-8-final-green.log 2>&1` (0); `./InstrumentRoutingTest retrigger... > .../test-11-final-green.log 2>&1` | 0 | `PASS : ...retriggerOnAnotherPartEndsThePreviousChannelsVoice()` |
| 18 | Final family | `ctest -R '^(InstrumentRoutingTest\|MidiInputTransformTest)$' --output-on-failure > .../test-12-final-family.log 2>&1` | 0 | `100% tests passed out of 2` |

The RED and GREEN proofs of steps 16-17 use the final test file and the final product file (`fix.patch` is the complete product diff).

## Files committed

- `src/tracks/InstrumentTrackNotes.cpp` — the fix. It is already a fork source (`tests/fork-sources.txt`), so no registration change.
- `tests/src/core/InstrumentRoutingTest.cpp` — the regression test and its slot declaration. No new file, so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` are unchanged; `tests/CMakeLists.txt` already builds this test.
- `docs/qwen-fixes-2026-10/cluster-new-p15-82.md` — this report.

## Self-check

- **The regression test fails with the product change reverted and passes with it.** `git apply -R fix.patch` + rebuild → `test-10-final-red.log`, EXIT 1, `Actual 2 / Expected 1` at `InstrumentRoutingTest.cpp(304)`. `git apply fix.patch` + rebuild → `test-11-final-green.log`, EXIT 0, `PASS`. The patch is the whole product diff (`git diff -- src/tracks/InstrumentTrackNotes.cpp`).
- **The test is deterministic.** There is no wall-clock timing, sleep, thread or race in it. The audio device is stopped by the fixture (`RackTestSupport.h:212`), the per-voice runtime is installed by one `modulation.edit` on the test thread, every event is driven synchronously through `InstrumentTrack::processOutEvent`, and the assertion reads the real pool (`ModulationLayer::voices()`, `include/ModulationLayer.h:459`). No injected timestamps are needed because the note-on offset is 0 and the publisher's block time is 0 without a render period.
- **The fix is at the cause and complete.** Every note-off of a played note now has its voice-off: `sendNoteOff` (`:374`) already did, the retrigger branch (`:341`) now does, and a same-channel retrigger keeps its one restarted voice. Callers and siblings are listed under "The fix"; `releaseKeyswitch` has no voice on purpose, and the layers guard skips note-on and voice alike.
- **No collateral damage.** Nothing in save or load changed (no attribute, no element, no id), so old projects load exactly as before. No limit or check was added — the new `if` only fires when a retrigger crosses channels, and same-channel retriggers behave exactly as before. The only new behaviour is that the voice of a channel the instrument no longer plays is ended.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; the code reference for the REAL verdict is `src/tracks/InstrumentTrackNotes.cpp:337-341` (the note-off at `:337` without a voice-off before this fix, and the paired call at `:341` after it).

## Other findings

- `InstrumentTrack::silenceAllNotes` (`src/tracks/InstrumentTrack.cpp:726-745`) resets `m_runningMidiNotes` but does not end the modulation voices; they are only cleared when per-voice modulation is switched off (`ModulationLayerPublisher.cpp:96`). A voice for a note silenced by a stop therefore stays in the pool until something else clears it. Not fixed here: it is a different path and a different finding.
- The retrigger's note-off does not decrement `m_runningMidiNotes`, so two note-ons of one key need two note-offs before the note ends (deliberate, per `aStrayNoteOffDoesNotReleaseAnOverlappingVoice`, cluster new-p9-189). A reader of this bug may expect one release to end a retriggered note; it does not, and this fix does not change that.
