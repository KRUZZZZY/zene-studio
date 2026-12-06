FIXED

# cluster new-p8-190 - Finished sample voices stay reserved until their notes end

## The finding and the verdict

Luna's patrol: *"When playback reaches the end of a sample, `ended` is set, but the voice owner remains
assigned. `playVoice` keeps touching that voice on later periods, so `endPeriod` does not free it. Hold 32
notes whose zone samples have ended, then play another zoned sample note. The new note cannot get a voice even
though all 32 samples finished."*

REAL, and fixed at the cause: a sample that runs out inside a period now hands its voice back **in that same
period**, and the note remembers, per rack, that its sample is spent - so it neither keeps a voice it cannot
use nor restarts the sample it already finished, and the memory ends with the note instead of with a rack's
voice table.

## Evidence (file:line, this tree)

- `src/core/RackZoneInputs.cpp:196` - a note that has already played its sample out in **this** pool is
  silence: `if (playedOut(note)) { return false; }` (it takes no voice).
- `src/core/RackZoneInputs.cpp:213-214` - the period the voice runs out: `markPlayedOut(note);` and
  `voice->owner.store(nullptr, std::memory_order_release);` - the voice is freed now, not at the next
  `endPeriod` that finds it untouched.
- `src/core/RackZoneInputs.cpp:154` / `:165` - `playedOut()` reads the note's marks, `markPlayedOut()` appends
  this pool to them (own mark first, then a free one, then the first mark makes room: a fixed set, no
  allocation).
- `src/core/RackZoneInputs.cpp:71-75` - `s_nextId`/`m_id`: a pool's identity in a mark is unique for the
  process and never reused, so a rebuilt rack cannot inherit another pool's finished samples.
- `include/RackZoneMarks.h:22,29` - `RackZoneMark` = (rack id, note generation); `RackZoneMarkCount = 4`;
  `RackZoneMarks` = `std::array` of them. Fixed storage, nothing allocates.
- `include/NotePlayHandle.h:236,500` - the marks are the **note's** (`m_rackZoneMarks`), reset by every
  construction, so a pooled handle reused for a new note starts empty.
- `src/core/RackZoneFeed.cpp:97` - the note handed to a rack carries its marks:
  `note.marks = &static_cast<NotePlayHandle*>(handle)->rackZoneMarks();`.
- `include/RackZoneInputs.h:61,155` - `RackZoneNote::marks` and `RackZoneInputs::id()`.

Why this shape (the round-2 review): a per-pool record table (round 2) was rack-scoped but finite - a 33rd
note that finished a sample overwrote the first note's record and brought it back to life, and the review
asked for the finished state to be scoped to the playback identity. The mark is now keyed by
(rack, note instance): another mixer channel's rack still plays its own sample for the same held note, a note
returning to a rack it already finished in stays silent, and no pool table can run out.

## Test matrix

| path | what is covered | test |
| --- | --- | --- |
| exhaustion (the finding) | 32 held notes whose 1-frame samples run out: every voice is back, a 33rd one-shot is voiced, and the first note stays silent and takes no voice | `RackZoneFeedRunTest::aSpentSampleReleasesItsVoiceForTheNextNote` |
| reconfiguration | a held note moved between two mixer racks (own sample in each, return to the first) | `RackZoneFeedRunTest::aMovedHeldNotePlaysTheNewRacksSample` |
| reuse | a pooled handle constructed for a new note plays its sample again | `RackZoneFeedRunTest::aReusedHandlePlaysItsSampleAgain` |
| normal / failure | a live voice is not stolen; pitch 0 / -1 / NaN / inf and a rate-0 sample are not voiced | `aSoundingVoiceIsNotTakenForANewNote`, `aNoteWithoutAPlayableStepIsNotVoiced` |
| allocation | delivering zoned notes and rendering a zone sample allocate nothing | `zonedNotesAllocateNothing`, `RackZoneRoutingTest` |
| supported platforms | no new Qt-6-only API, no new platform call; `std::array`/`std::atomic`/`std::uint64_t` only | builds with the tree's Qt 5/6 and MSVC sets |

Realtime: the marks are two atomics in a fixed 4-element array on the note handle; `playVoice`,
`markPlayedOut` and `playedOut` do no allocation, no lock beyond the pool's existing spin flag, no logging and
no Qt call. `RackZoneInputs` keeps its spin lock, so two racks of different channels may render on different
workers; each mark word is atomic, and `markPlayedOut` claims a slot with `compare_exchange_strong` before
publishing the generation. (Local TSan does not run on this box, so this is the design argument, not a TSan
run.)

## The regression test, red and green

The test is `tests/src/core/RackZoneFeedRunTest.cpp`; its exhaustion phase now also plays a 33rd one-frame
note after the 32 spent ones and asserts the first note stays silent (`RackZoneFeedRunTest.cpp:432`). The base
assertions of `RackZoneRoutingTest` were restored verbatim; only its fixtures changed (`kWavFrames` 100 ->
1024, ramp increment 256 -> 32 so `frame * 32 / 32768 == frame / 1024`, the loop expectation `f/1024`, and the
flat sample 64 -> `4 * fpp`), so the restored assertions describe a still-playing voice. No assertion was
removed or skipped.

Red/green (the reversal is the fix's implementation in `src/core/RackZoneInputs.cpp`: `playedOut()` inert,
`markPlayedOut()` inert, and the spent-voice release removed; the header/type declarations stayed so the
plugin ABI did not churn between the two runs):

```
git diff -R -- src/core/RackZoneInputs.cpp > .../new-p8-190.r3/logs/fix.patch   EXIT=0
git apply -R .../logs/fix.patch                                                 EXIT=0   (fix off)
ZENE_BUILD_GUARDED=1 /usr/bin/cmake --build build -j4 --target zene RackZoneFeedRunTest RackZoneRoutingTest   BUILD_EXIT=0   (build-14-red.log)
cd build/tests && ctest -R RackZone --output-on-failure                          EXIT=8   (test-8-red.log)
git apply .../logs/fix.patch                                                     EXIT=0   (fix on)
ZENE_BUILD_GUARDED=1 /usr/bin/cmake --build build -j4 --target zene RackZoneFeedRunTest RackZoneRoutingTest RackMacrosTest RackTest RackZonesTest RackMenuTest RackDeferredLifetimeTest DrumRackPadsTest EffectRackAddTest ZeneRackTest DrumRackPanelTest   BUILD_EXIT=0   (build-15-green.log)
cd build/tests && ctest -R Rack --output-on-failure                              EXIT=0   (test-10-green.log, 13/13)
```

Red output (`logs/test-8-red.log`):

```
FAIL!  : RackZoneFeedRunTest::aSpentSampleReleasesItsVoiceForTheNextNote() 'inputs.busyVoices() == 0' returned FALSE. (every sample ran out, yet 32 of 32 voices are still reserved)
   Loc: [../../tests/src/core/RackZoneFeedRunTest.cpp(432)]
FAIL!  : RackZoneFeedRunTest::aMovedHeldNotePlaysTheNewRacksSample() Compared values are not the same
   Actual   (firstRack.busyVoices()): 1
   Expected (0)                     : 0
2/3 tests passed, 1 failed out of 3
EXIT=8
```

Green output (`logs/test-10-green.log`): `100% tests passed out of 13`, `EXIT=0` - the 10 `Rack`-named test
programs plus `ControlDrumRackPads`, `ControlDrumRackChains`, `DrumRackPanelTest` and `ZeneRackTest`.

An earlier, wider reversal was exercised too: `git diff 09515067be^ 09515067be -- include/RackZoneInputs.h
src/core/RackZoneInputs.cpp src/core/RackZoneFeed.cpp` (233 lines) and `git apply -R` (EXIT=0). Its rebuilds
(`build-12-red.log`) were cut by this session's repeated app-server restarts, so the quoted red run is the
narrower one above.

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
```

`logs/gates-2.log`:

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
EXIT=0
```

(The first gate run, `logs/gates-1.log`, failed `fork-sources`/`all-sources-reproduce`: the new
`include/RackZoneMarks.h` was in `tests/fork-sources.txt` but not in the derived `tests/all-sources.txt`.
After adding it there, both pass.)

## Registration

- `tests/fork-sources.txt`: `include/RackZoneMarks.h` (new product file), in sorted position.
- `tests/all-sources.txt`: `include/RackZoneMarks.h`, in the position its header recipe derives.
- `tests/upstream-modifications.txt`: `include/NotePlayHandle.h` and `src/core/NotePlayHandle.cpp`, with the
  reason (the per-note mark set and its value-initialisation; no allocation on the audio thread).

## Self-check (the round-3 review, point by point)

1. **Restore the four base QCOMPARE lines verbatim.** Restored: `aZoneSampleLoadsAndPlays` has
   `busyVoices()` 1, 1, 0 with the base comments (`// its note played this period: kept`,
   `// a period without its note: freed`) and the base `printEvidence` text; `aNoteWithoutAPlayableStepIsNotVoiced`
   has `QCOMPARE(inputs.busyVoices(), 1)` with the base comment. `git diff 8e48d6bd35 --
   tests/src/core/RackZoneRoutingTest.cpp` is now 9 insertions / 5 deletions, all fixtures and comments, no
   assertion removed.
2. **Fix the fixtures instead.** `kWavFrames` 100 -> 1024, `writeRampWav` `qint16(frame * 32)` (values stay
   exact: `frame * 32 / 32768 == frame / 1024`), the loop expects `f / 1024.0f`, and the flat sample is
   `4 * fpp` frames. Both restored assertions describe a voice that is still playing when the period ends.
3. **Remove `m_finished`/`m_finishedNext`/`recordSlot()`/`finished()`/`rememberFinished()` and put the mark on
   the note.** Gone (`grep`-free check: no such names in `src/core/RackZoneInputs.cpp` or
   `include/RackZoneInputs.h`). The note now carries `RackZoneMarks` (`include/NotePlayHandle.h:500`), reset by
   construction (`src/core/NotePlayHandle.cpp` constructor), carried in `RackZoneNote::marks`
   (`include/RackZoneInputs.h:61`) by `RackZoneFeed::noteOf` (`src/core/RackZoneFeed.cpp:97`); `playVoice`
   returns false when the set holds (this rack, this generation) (`src/core/RackZoneInputs.cpp:196`), appends
   the pair in the period the voice runs out (`:213`) and frees the voice there (`:214`).
4. **Extend `aSpentSampleReleasesItsVoiceForTheNextNote` with a 33rd one-frame note.** Added: a 33rd note
   (`kHeldFirstKey + VoiceCount + 1`) is voiced and plays out, then the first note is asked again and must stay
   silent and take no voice. In the red run its first assertion already fails ("yet 32 of 32 voices are still
   reserved"); with the fix the whole test passes.
5. **Re-add the `tests/upstream-modifications.txt` entries and correct the weakened-assertion claim.** Both
   entries are in the file, and this report states the facts: round 2 had removed three `QCOMPARE` lines from
   `RackZoneRoutingTest`; this round restores them with the base fixture texts adapted as in point 2, so the
   base assertions hold again.

### The submit check's five ASK items

1. **The regression test fails with the product change reverted and passes with it.** Reverted (fix off):
   `git apply -R .../logs/fix.patch` EXIT=0, `cmake --build ... --target zene RackZoneFeedRunTest
   RackZoneRoutingTest` BUILD_EXIT=0 (`logs/build-14-red.log`), `ctest -R RackZone --output-on-failure`
   **EXIT=8** (`logs/test-8-red.log`). Restored: `git apply .../logs/fix.patch` EXIT=0, build BUILD_EXIT=0
   (`logs/build-15-green.log`), `ctest -R Rack --output-on-failure` **EXIT=0**, 13/13
   (`logs/test-10-green.log`).
2. **The test is deterministic.** No sleep, no wall-clock read, no thread: the test injects the period
   (`Engine::audioEngine()->framesPerPeriod()`), plays a one-frame sample (ends inside the period) and a
   `64 * fpp` sample, and advances the pool by calling `playVoice`/`endPeriod` directly. The moved-note test
   drives two `RackZoneInputs` instances by hand with one-frame samples; the reuse test uses the
   `NotePlayHandleManager` pool, not a timer.
3. **The fix is at the cause and complete.** The only producer of `RackZoneNote` is
   `RackZoneFeed::noteOf` (it now attaches the note's marks, `src/core/RackZoneFeed.cpp:97`); the only
   consumer that had to change is `RackZoneInputs::playVoice` (`src/core/RackZoneInputs.cpp:196,213-214`).
   Its siblings stay consistent: `voiceFor`/`endPeriod` still free an untouched voice (unchanged), `clear()`
   still frees every voice (it no longer has a pool table to forget, which is the point), `prepare`/
   `releaseBlocks` are untouched, and `NotePlayHandle`'s constructor is the single reset point for the marks.
   No caller of the removed `finished()`/`recordSlot()`/`rememberFinished()` remains.
4. **No collateral damage.** The marks are runtime-only: nothing is saved or loaded differently (no project
   or preset format change), so old projects load exactly as before - the `Rack` family's save/reopen checks
   pass, including `ControlDrumRackChains`' save-and-reopen phase. No limit or check was added that another
   caller could hit: the set is per note, four entries, and only that note's racks read it; a note routed
   through more racks than four simply forgets the oldest one. Behaviour outside the bug is unchanged (13/13
   in the family).
5. **Verdict.** FIXED, not ALREADY-FIXED or FALSE-POSITIVE: the red run above is the evidence that the bug
   was real in this tree.

## Other findings (not fixed here)

- **Stale plugin modules after a header change.** Rebuilding only `zene` after `include/NotePlayHandle.h`
  changed left `build/plugins/lib*.so` compiled against the old `NotePlayHandle` layout; a render subprocess
  then threw `SRC ratio outside [1/256, 256] range` and left its safe-start marker, which failed
  `ControlDrumRackPads`/`ControlDrumRackChains` for an unrelated reason. Rebuilding the modules fixed it; the
  two tests pass now. Worth a note in the build docs: a `NotePlayHandle.h` change needs the plugin modules
  rebuilt, not just `zene`.
- `build/plugins/libcarla_native-plugin.so` is still older than `include/NotePlayHandle.h` in this build tree
  (nothing in the `Rack` family loads it).
- This session's app server restarted several times and each restart re-checked-out the branch, dropping
  uncommitted work; the build tree therefore needed several resumed builds (`build-5..15` in
  `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-190.r3/logs`). Nothing in this report rests on a run
  that did not finish.
