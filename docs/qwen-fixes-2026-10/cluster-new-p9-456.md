FIXED

# cluster new-p9-456 — SF2 per-note updates ignore voices beyond four

## Verdict: REAL, fixed at the cause

The finding is real on this branch. Before the fix, in this worktree:

- `plugins/Sf2Player/Sf2Player.h:192` held `ArrayVector<FluidVoice, 4> fluidVoices;` with the
  comment "The soundfonts I checked used at most two voices per note, so space for four should be
  safe. This may need to be increased if a soundfont with more voices per note is found."
- `plugins/Sf2Player/Sf2Player.cpp:1064` stopped recording the note's voices at that cap:
  `for (int i = 0; i < poly && voices[i] && !n->fluidVoices.full(); ++i)`.
- `plugins/Sf2Player/Sf2Player.cpp:1037-1042` (per-period pitch update) and `:1089-1094` (panning
  at note-on) walked only the voices that loop had stored.

A preset that layers six voices onto one key therefore left voices 5 and 6 on the preset's own
pitch and in the middle of the stereo field. The regression run says it in its own words: "2 of
the note's 6 voices keep the preset's own pitch instead of the note's half semitone; 2 of the
note's 6 voices ignore the note's right panning" (`logs/test-red-4.log`, exit 8).

## Why the fix is at the cause

FluidSynth gives every voice it starts for one note-on the same note id, and
`fluid_synth_get_voicelist(synth, buf, size, id)` selects exactly that set. Measured on this box
(FluidSynth 2.6.2, `logs/scratch/probe3.cpp` driving a generated six-layer font):

```
all playing voices: 12
  voices with id 0: 6        <- one note-on, six voices, one id
  voices with id 1: 6
after detune of id 0 and a third note:   id 0 voices coarse=0.5000, every other voice 0.0000
fresh note 60 voices=6 ids: 3 3 3 3 3 3   <- ids keep increasing over recycled voices
```

So a note needs no list of voice pointers at all: one id names its whole voice set, however many
voices the preset layers. The cap is removed, not raised.

## The fix

`plugins/Sf2Player/Sf2Player.h`
- the capped `FluidVoice` reference type is removed;
- `Sf2PluginData` carries `voiceId` (`:161`, the note's FluidSynth note id), `hasVoices` (`:163`)
  and `appliedPitch` (`:165`, the offset in semitones last written into the voices) in place of the
  four-entry vector;
- declares `applyPitchToNoteVoices(Sf2PluginData&, float)` (`:424`).

`plugins/Sf2Player/Sf2Player.cpp`
- `noteOn()` (`:1048`) records the id of the voices its `fluid_synth_noteon()` created and writes
  the note's panning and pitch into **every** one of them (the loop at `:1088`), then stores the
  pitch it applied (`:1108`);
- `applyPitchToNoteVoices()` (`:1115`, line numbers as of `51a8a329ca`) walks `fluid_synth_get_voicelist(..., voiceId)` (`:1131`)
  and writes the *difference* to the requested pitch into each voice (`:1132-1137`), so each voice
  keeps its preset's own coarse tune underneath. A steady note costs one float compare (`:1041`)
  and no scan;
- `acquirePluginDataSlot()` (`:882-883`) and the synth hand-off in `serviceSynthHandoff()`
  (`:1176-1179`) forget the set (`hasVoices = false`) where they used to clear the vector.

## The regression test

`tests/src/plugins/Sf2PlayerNoteVoiceTest.cpp`, case
`everyVoiceOfALayeredNoteFollowsTheNote` (`:206`):

1. builds a six-layer SoundFont at run time (`sf2test::layeredSoundFont`,
   `tests/src/plugins/Sf2PlayerFixture.h:227`) — no binary asset, identical bytes every run;
2. loads it through the shipped plugin (`openFile`) and lets the render stage adopt the synth;
3. plays one note panned hard right and detuned +0.5 semitone through the note's own detuning
   automation, over the note-on period and one update period;
4. reads the note's voices back through FluidSynth's public voice list (`fluid_synth_get_voicelist`)
   and requires every voice to carry both the pitch and the panning, and requires the update
   period to have allocated nothing on the audio thread (replacement `operator new`, the mechanism
   `Sf2PlayerRealtimeTest` already uses).

It is a companion file on purpose: `tests/src/plugins/Sf2PlayerRealtimeTest.cpp` is at 498 of the
500 code lines `tests/file-length-gate.sh` allows, so adding this case there would turn the
file-length ratchet red. Registration: `tests/CMakeLists.txt` (target and its SF2 module /
FluidSynth wiring), `tests/fork-sources.txt`, `tests/all-sources.txt`; the product files carry
their reasons in `tests/upstream-modifications.txt`.

## Commands and exit codes (all seen in this session)

| what | command | exit | log |
| --- | --- | --- | --- |
| regenerate the build system for the new target | `cmake --build build --target cmake_check_build_system` | 0 | logs/build-2-reconfigure.log |
| build the test (product not yet fixed) | `cmake --build build --target Sf2PlayerNoteVoiceTest -j4` | 0 | logs/build-3.log |
| RED | `cd build/tests && ctest -R Sf2PlayerNoteVoiceTest --output-on-failure` | 8 | logs/test-red-1.log |
| build with the fix | `cmake --build build --target Sf2PlayerNoteVoiceTest -j4` | 0 | logs/build-4-green.log |
| GREEN | `cd build/tests && ctest -R Sf2PlayerNoteVoiceTest --output-on-failure` | 0 | logs/test-green-1.log |
| build the rest of the family | `cmake --build build --target Sf2PlayerRealtimeTest -j4` | 0 | logs/build-5-realtime-test.log |
| family | `cd build/tests && ctest -R Sf2 --output-on-failure` | 0 | logs/test-family-2.log |
| capture the product change | `git diff HEAD -- plugins/Sf2Player/Sf2Player.cpp plugins/Sf2Player/Sf2Player.h > logs/fix.patch` | 0 | — |
| reverse it | `git apply -R logs/fix.patch` | 0 | — |
| rebuild without the fix | `cmake --build build --target Sf2PlayerNoteVoiceTest -j4` | 0 | logs/build-9-red2.log |
| RED proof on the final test | `cd build/tests && ctest -R Sf2PlayerNoteVoiceTest --output-on-failure` | 8 | logs/test-red-4.log |
| restore the fix | `git apply logs/fix.patch` | 0 | — |
| rebuild with the fix | `cmake --build build --target Sf2PlayerNoteVoiceTest -j4` | 0 | logs/build-10-green3.log |
| GREEN after restore | `cd build/tests && ctest -R Sf2 --output-on-failure` | 0 | logs/test-green-4.log |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | logs/gates-3.log |
| pre-submit check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-456` | 0 | logs/submit-2.log |

`logs/test-red-4.log` (the run with the product change reverted): `EXIT 8`, and the failure is
`Sf2PlayerNoteVoiceTest::everyVoiceOfALayeredNoteFollowsTheNote() 'problems.isEmpty()' returned
FALSE. (2 of the note's 6 voices keep the preset's own pitch instead of the note's half semitone;
2 of the note's 6 voices ignore the note's right panning)`.
`logs/test-green-4.log` (with the fix): `Sf2PlayerRealtimeTest` and `Sf2PlayerNoteVoiceTest` both
`Passed`, `100% tests passed`, `EXIT 0`.

## Round 2 — the review's blocking regression (voice ids above the signed range)

Round 1 was sent back for one point: the pitch update handed the note's id to FluidSynth through a
signed conversion,

```cpp
fluid_synth_get_voicelist( m_synth, voices, poly, static_cast<int>( note.voiceId ) );  // round 1, :1131
```

`note.voiceId` is `unsigned int`. At or above `INT_MAX` the conversion to `int` is
implementation-defined, and the value it produces is negative — and FluidSynth reads a negative
filter as "every playing voice", so such an id selected the whole synth instead of one note. That
is not a reading of the library alone: on this box (FluidSynth 2.6.2) the RED run below, whose only
difference from the tree is the reversed `fix.patch`, passes `static_cast<int>(0x80000007)` — a
negative number — and the voices of *both* sounding notes move, which cannot happen unless the
voice list came back unfiltered. Nothing else exercised the path: FluidSynth counts note ids from
zero, so playing notes never reach that range. `fluid_voice_get_id()` returns `unsigned int`
(`/usr/include/fluidsynth/voice.h:97`, FluidSynth 2.6.2 on this box), which is what makes the loop
below able to match the id without converting it.

The fix is in two commits:

- `6085355fbc` (the guard QA added during review) filters the returned list by the voice's own
  unsigned id, so a list holding other notes' voices can never be written.
- `25bf9190c7` removes the conversion itself, which is the cause: the list is taken unfiltered
  (`-1`) and matched unsigned, so no id is ever converted to `int`:

```cpp
fluid_synth_get_voicelist( m_synth, voices, poly, -1 );                  // Sf2Player.cpp:1150
for (int i = 0; i < poly && voices[i]; ++i)
{
        if (fluid_voice_get_id(voices[i]) != note.voiceId) { continue; } // Sf2Player.cpp:1153
```

`fluid_voice_get_id()` returns `unsigned int`, so both sides of the compare are unsigned and the
note id never leaves its own type. For an id below `INT_MAX` the selected set is exactly the set
the filter selected before (the same voices, now matched in the loop), so the round-1 layered-note
behaviour is unchanged.

**Test seam.** The high-id case cannot be produced by playing a note, so the player exposes one
narrow entry point, `applyPitchForVoiceIdForTest(qulonglong, double)` (`Sf2Player.h:281`,
`Sf2Player.cpp:961`). It builds an `Sf2PluginData` carrying the chosen id and calls the same
`applyPitchToNoteVoices()` the note stage calls. It is not on any audio path, takes no lock and
allocates nothing; the render and note paths never call it.

**The regression.** `tests/src/plugins/Sf2PlayerNoteVoiceTest.cpp:280`,
`aHighVoiceIdDoesNotReachOtherNotes`: two sounding notes on different keys, neither carrying an
offset of its own. A seam call with the first note's real id moves only that note (+0.5 semitone,
checked voice by voice); a seam call with `0x80000007` and +0.75 must leave both notes exactly as
they are.

| what | command | exit | log |
| --- | --- | --- | --- |
| build with the round-2 change reversed (`git apply -R logs/fix.patch`) | `cmake --build build --target Sf2PlayerNoteVoiceTest -j4` | 0 | logs/build-4-red.log |
| RED | `cd build/tests && ctest -R Sf2PlayerNoteVoiceTest --output-on-failure` | 8 | logs/test-red-2.log |
| restore and rebuild both test targets | `git apply logs/fix.patch`; `cmake --build build --target Sf2PlayerNoteVoiceTest -j4`; `cmake --build build --target Sf2PlayerRealtimeTest -j4` | 0 / 0 / 0 | logs/build-5-green.log |
| GREEN | `cd build/tests && ctest -R Sf2 --output-on-failure` | 0 | logs/test-green-4.log |

`logs/test-red-2.log` ends `0% tests passed, 1 tests failed out of 1`, `EXIT 8`, and the failure is
`FAIL! : Sf2PlayerNoteVoiceTest::aHighVoiceIdDoesNotReachOtherNotes() 'everyVoicePlays(synth,
FirstKey, 0.5f)' returned FALSE. (an id above the signed range moved the first note's voices)
Loc: [../../tests/src/plugins/Sf2PlayerNoteVoiceTest.cpp(350)]`. The only difference between that
run and the tree is `logs/fix.patch` reversed, i.e. exactly the reviewer's `static_cast` form with
no id filter.
`logs/test-green-4.log`: `Sf2PlayerRealtimeTest` and `Sf2PlayerNoteVoiceTest` both `Passed`,
`100% tests passed out of 2`, `EXIT 0`.
`git apply -R logs/fix.patch` exited 0, `git apply --check logs/fix.patch` exited 0, and
`git apply logs/fix.patch` exited 0.

Review housekeeping: this round's logs are all under the writable
`.../new-p9-456.r2/logs/` folder (every command above wrote there), and `git status --porcelain`
was empty after the round-2 commit — there is no `Testing/` directory in the worktree at all
(`ls -d Testing` reports no such file; only the ignored `build/` tree exists outside version
control).

## Self-check

**Round 2 (review blocker).** The guard is present at `plugins/Sf2Player/Sf2Player.cpp:1153` and the
signed conversion is gone (`:1150` passes `-1`), so a voice id above the signed range matches
nothing and cannot reach another note; the RED run above shows the test fails on the reviewer's
form and the GREEN run shows it passes on this one. The seam is the only new surface and it is
inert outside tests: nothing in `Sf2Player.cpp` calls `applyPitchForVoiceIdForTest`, it takes its
own `Sf2PluginData` by value, and it writes only voices whose id equals the id it was given. No
caller or sibling changed shape: `applyPitchToNoteVoices` is called from the note stage
(`:1057`) and from the seam (`:970`), and both now go through the same unsigned match, so the two
paths cannot diverge. No limit was added or removed in round 2, no saved field changed, and the
round-1 behaviour for ids below `INT_MAX` is identical (the same voices, matched in the loop
instead of inside FluidSynth).

**The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Reverted: `git apply -R logs/fix.patch` (exit 0) → `cmake --build ... -j4` (exit 0,
logs/build-9-red2.log) → `ctest -R Sf2PlayerNoteVoiceTest` exit **8**, message quoted above
(logs/test-red-4.log). Restored: `git apply logs/fix.patch` (exit 0) → rebuild exit 0
(logs/build-10-green3.log) → `ctest -R Sf2` exit **0** (logs/test-green-4.log). The first RED
run before any product change (logs/test-red-1.log, exit 8) shows the same, and the intermediate
pair logs/test-red-2.log (exit 8) / logs/test-green-3.log (exit 0) shows the same for the earlier
form of the test.

**The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
values it uses).** No sleeps, no timers, no threads, no randomness. The stimulus is injected
through product interfaces, not by waiting: the note's own pitch offset is an automation node
written before the note starts (`DetuningHelper::automationClip()->recordValue(TimePos{0}, 0.5f)`,
read back by `NotePlayHandle::currentDetuning()`), the panning is the note's constructor argument,
and the layered preset is a SoundFont the test writes byte for byte (`layeredSoundFont`, fixed
sample and generator tables), so voice count and pitch are fixed values, not thresholds on audio.
The periods are driven explicitly (`instrument->playNote` / `instrument->play`), and the
assertions read FluidSynth's voice list directly.

**The fix is at the cause and complete: every caller and sibling of what you changed was checked
and stays consistent.** `noteOn` (`plugins/Sf2Player/Sf2Player.cpp:1048`) is the only writer of a
note's voice set, the block in `playNoteImpl` (`:1030-1044`) the only reader, and
`acquirePluginDataSlot()` (`:882`) plus `serviceSynthHandoff()` (`:1178`) the only places that
reset it; all four were changed together. `grep` over `plugins/Sf2Player/` for `fluidVoices`,
`FluidVoice`, `coarseTune()` and `isValid()` now returns no hit in the plugin (only the unrelated
`QModelIndex::isValid` in `PatchesDialog.cpp`), and `Sf2Player.h` is included only by
`Sf2Player.cpp`, so the header change has no other consumer to rebuild.
`tests/reference/Sf2Player/*` is the frozen base-commit copy (blob ids in
`tests/reference/ORIGIN.tsv`) and is untouched. The panning path — the finding's other half — was
moved to the same "every voice of the note" loop, which is what the panning assertion in the test
covers.

**No collateral damage: old projects and saved data still load as before, and any limit or check
you added does not hit other callers that legitimately exceed it.** The change is runtime state
only: `Sf2Instrument::saveSettings` (`:293-312`) persists the source file, patch, bank, gain,
reverb and chorus models and never the note slots, so a saved project is byte-identical in shape
and an old project loads and plays as before (no new field, no new version check). No limit was
added — the four-voice cap was removed; nothing in the player bounds the number of voices a note
may have, and the pass is sized from `fluid_synth_get_polyphony`. For a preset with four or fewer
voices the values written are the same values as before (the same panning and coarse tune, the
same detuning and microtuner offset), and the only behaviour that changed is that the update is
skipped when the requested pitch did not change, which writes the identical value anyway.

Checked, and one thing not run: `tests/reference/ORIGIN.tsv` keeps the base-commit copies of
`plugins/Sf2Player/*` for provenance and they are untouched, and no `partc_ref_sf2player` target
is configured in this build tree (`build/tests/CMakeFiles` lists 129 `partc_ref_*` targets, none
of them SF2), so `PluginPortsMigrationTest` — the sample-exact comparison harness — does not
build or compare this plugin and was not run for this fix. The evidence for the area is the SF2
family above (`Sf2PlayerRealtimeTest`, `Sf2PlayerNoteVoiceTest`), both run and passing.

**If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it.** Not applicable: the verdict is FIXED, with the RED evidence above.

**Audio thread.** The two functions this adds to the audio path are `noteOn` (render stage) and
`applyPitchToNoteVoices` (note stage), plus the changed block in `playNoteImpl`. Each takes a
stack pointer buffer sized from `fluid_synth_get_polyphony` (the same VLA / `_alloca` idiom the
function already used), calls `fluid_synth_get_voicelist` (fills the caller's buffer, no lock —
the synth runs with FluidSynth's thread-safe API off, as the plugin documents) and
`fluid_voice_gen_set` / `fluid_voice_update_param` (pure computation). No allocation, no free, no
lock, no wait, no I/O, no logging, no signal is added; the test's own allocation counter records
0 allocations for the update period, and `Sf2PlayerRealtimeTest::notePathAllocatesNothing` still
passes.

## Other findings

- `Sf2PluginData::lastPanning` is written (`Sf2Player.cpp:884`, `:994`) and never read: the
  per-period panning update the field was for no longer exists. Left alone here (not this bug).
- `plugins/Sf2Player/Sf2Player.h` still includes `ArrayVector.h`, whose only user was the removed
  four-voice list. Harmless, left in place to keep the diff to the defect.
