FIXED

# cluster new-p20-104-port: A mid-block note release fades the zone sample too early

## Verdict: REAL (FIXED on the current train tree)

The work from the earlier `new-p20-104` commits (`2a08cc276d`, `14492b1295`) was replayed
onto this branch's base `f52c148cbf` (`050/m0-train-82`; `050/m0-train-73` is an ancestor,
`git merge-base --is-ancestor 050/m0-train-73 HEAD` EXIT 0), explicitly reconciling
`new-p8-191` and the `new-p8-190` voice marks that arrived in between.

Evidence before the fix (on this base):

- `src/core/RackZoneInputs.cpp:57` (before edit): `RackZoneVoice::render` applied
  `fade -= 1.0f / FadeFrames` from frame 0 of the block whenever `released` was true.
- `src/core/RackZoneFeed.cpp:102` (before edit): `noteOf` copied only `released`, so no
  release frame reached the voice.
- `src/core/NotePlayHandle.cpp:395-412`: `play()` consumed `m_framesBeforeRelease` before
  the feed read the note, and its comparison used `framesThisPeriod` against a
  period-relative note-off frame.

## Fix (at the cause)

1. **Release frame from the note itself** (`include/NotePlayHandle.h:188-196`,
   `src/core/NotePlayHandle.cpp:394-395`, `:492-517`, `:544-546`):
   - `noteOff(_s)` records the period-relative note-off in `m_releaseCountdown` next to
     `m_framesBeforeRelease`; upstream's release accounting is unchanged.
   - `play()` records `advanceReleaseFrame(framesThisPeriod)` into
     `m_releaseFrameThisPeriod` after the note rendered. This counts the note-off down by
     whole periods, reports the note's first frame in its first period, keeps the fade
     moving once begun, and waits while the sustain pedal holds the release.
   - `RackZoneFeed::noteOf` carries `finished` (`isFinished()`) and `releaseOffset`
     (`releaseFrameThisPeriod()`) (`src/core/RackZoneFeed.cpp:102-104`).
   - `RackZoneVoice::render` fades only when `released && f >= releaseFrom`
     (`src/core/RackZoneInputs.cpp:77-95`); `playVoice` converts the period-relative
     offset to the voice block's start (`:259-262`).

2. **Fade tails past a short release** (`include/RackZoneInputs.h:63-104`,
   `src/core/RackZoneInputs.cpp:224-273`, `:275-300`, `:309-326`,
   `include/RackZoneFeed.h:84-118`, `src/core/RackZoneFeed.cpp:137-161`):
   - A finished, released note whose zone voice is still fading leaves the voice as a
     tail (`leaveTail` sets owner to the voice's own address, written before the release
     store). A pooled handle reused for another note cannot take the tail over.
   - `RackZoneFeed::run` ORs `tailChains` into the period's chain set and `renderChain`
     renders `playTails`; tails play through the same bus gain and are dropped when no
     zone still holds their sample.
   - `endPeriod` frees a tail once it ended or was not played in the period.

## Reconciliation with `new-p8-191` and `new-p8-190`

- `include/RackZoneFeed.h:110-113` keeps the `new-p8-191` documentation ("a note that is
  not sounding adds nothing") together with the new
  `addNote(handle, note, zone, scratch, chain, source)` signature and the
  `tailChains`/`playTails` declarations (`:114-118`).
- `src/core/RackZoneFeed.cpp:129-130` retains the `new-p8-191`
  `if (!note.sounding) { return false; }` guard before summing the handle's own buffer;
  the sample path at `:127` still requires `note.sounding` and passes `chain`/`source` to
  `playVoice`.
- `playVoice` keeps the `new-p8-190` `playedOut(note)` check (`src/core/RackZoneInputs.cpp:247`),
  spent-sample marking and voice return (`:267-272`); tails only use the existing owner
  field and are reset by `restart()` (`:59-70`).
- `tests/src/core/RackZoneFeedRunTest.cpp` is unchanged from the target tree, preserving
  its existing `aNoteThatIsNotSoundingAddsNoInstrumentBufferToItsChain` regression and the
  `new-p8-190` tests.

## Regression tests

`tests/src/core/RackZoneReleaseTest.cpp` (new; registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt`, `tests/all-sources.txt`), all deterministic — injected note
offsets/lengths, a constant sample, periods driven one at a time, no sleeps/threads:

- `aMidPeriodReleaseFadesTheZoneSampleFromTheNoteOff`: frames before the release at
  quarter-period are unfaded; the sample fades after it.
- `aReleaseInALaterPeriodDoesNotFadeTheZoneSampleYet`: the period before the release
  stays unfaded; the release period fades from its frame.
- `aSamePeriodNoteOffFadesFromItsFrame`: note acquired at offset 3/8 fpp, length 3/8 fpp,
  released at frame 3/4 fpp; silence before offset, unfaded to note-off, fading after it,
  and the next period resumes the fade rather than restarting it.
- `aZoneFadeOutlivesAShortRelease`: end-to-end through `RackZoneFeed::run` over a fixed
  handle list and scratch; a finished short-release note's zone fade is still delivered
  after the handle is removed, completes within `FadeFrames`, frees its voice, and the
  following period delivers nothing.

## Commands and EXIT codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-104-port.r3/logs`

| step | command | log | EXIT |
|---|---|---|---|
| configure attempt | `cmake -S . -B build` (guard: configuring is the parent's job) | configure-1.log | 97 |
| RED build 1 | `cmake --build build --target RackZoneReleaseTest RackZoneFeedRunTest -j4` (target not generated yet) | build-1.log | 2 |
| RED build 2 | `cmake --build build --target RackZoneFeedRunTest -j4` (regenerates makefiles) | build-1b.log | 0 |
| RED build 3 | `cmake --build build --target RackZoneReleaseTest RackZoneFeedRunTest -j4` | build-1c.log | 0 |
| RED test | `ctest -R 'RackZoneReleaseTest|RackZoneFeedRunTest' --output-on-failure` | test-1.log | 8 (all 4 new regression slots failed; `new-p8-191` and `new-p8-190` slots passed) |
| GREEN build | `cmake --build build --target zene RackZoneReleaseTest RackZoneFeedRunTest RackZoneRoutingTest NotePlaybackTest MpePlaybackTest SlideNotesTest InstrumentTrackRenderPathTest Sf2PlayerRealtimeTest InstrumentLayerZonePublishTest ArticulationPlaybackTest MpeInputPathTest RackZonesTest -j4` | build-2.log | 0 |
| GREEN test | `ctest -R 'RackZoneReleaseTest|RackZoneFeedRunTest' --output-on-failure` | test-2.log | 0 |
| GREEN family | `ctest -R 'RackZone|NotePlaybackTest|MpePlaybackTest|SlideNotesTest|InstrumentTrackRenderPathTest|Sf2PlayerRealtimeTest|InstrumentLayerZonePublishTest|ArticulationPlaybackTest|MpeInputPathTest' --output-on-failure` | test-3.log | 0 (12/12) |
| round-2 test move build | `cmake --build build --target RackZoneReleaseTest RackZoneFeedRunTest -j4` (moved round-1 release slots into `RackZoneReleaseTest` to keep `RackZoneFeedRunTest` below the file-length ratchet and untouched for `new-p8-191`) | build-5.log | 0 |
| moved tests | `ctest -R 'RackZoneReleaseTest|RackZoneFeedRunTest' --output-on-failure` | test-6.log | 0 (both suites passed; `RackZoneReleaseTest` has 4 regression slots) |
| gates (pre-commit) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-2.log | 1 (only `fork-sources`/`all-sources-reproduce` failed because the new test file was still untracked; all other gates PASS) |
| 4b diff | `git diff -- include/NotePlayHandle.h src/core/NotePlayHandle.cpp include/RackZoneInputs.h src/core/RackZoneInputs.cpp include/RackZoneFeed.h src/core/RackZoneFeed.cpp > logs/fix.patch` | - | 0 |
| 4b unfix | `git apply -R logs/fix.patch` | - | 0 |
| 4b RED build | `cmake --build build --target zene RackZoneReleaseTest RackZoneFeedRunTest -j4` | build-6.log | 0 |
| 4b RED test | `ctest -R 'RackZoneReleaseTest|RackZoneFeedRunTest' --output-on-failure` | test-7.log | 8 (`RackZoneReleaseTest`: 4 failed; `RackZoneFeedRunTest`: passed, including `new-p8-191`) |
| 4b refix | `git apply logs/fix.patch` | - | 0 |
| 4b GREEN build | `cmake --build build --target zene RackZoneReleaseTest RackZoneFeedRunTest RackZoneRoutingTest NotePlaybackTest MpePlaybackTest SlideNotesTest InstrumentTrackRenderPathTest Sf2PlayerRealtimeTest InstrumentLayerZonePublishTest ArticulationPlaybackTest MpeInputPathTest RackZonesTest -j4` | build-7.log | 0 |
| 4b GREEN family | `ctest -R 'RackZone|NotePlaybackTest|MpePlaybackTest|SlideNotesTest|InstrumentTrackRenderPathTest|Sf2PlayerRealtimeTest|InstrumentLayerZonePublishTest|ArticulationPlaybackTest|MpeInputPathTest' --output-on-failure` | test-8.log | 0 (12/12) |

Test builds were at most `-j4`. Changed `NotePlayHandle.h` and `RackZoneInputs.h` were
rebuilt through `zene` and all listed note/rack test targets; the queue owns the full
integration build.

## Realtime / threading

- All new audio-path code is fixed-size loops over the 32-voice pool, zone list and
  handles; atomics only; no allocation, free, lock, wait or logging.
- TSan does not run on this box; threading was reasoned: a tail's fields are written
  before the release store of its owner marker and stay fixed while it is a tail; readers
  check `isTail()` (acquire load) before reading `source`; only the worker of the tail's
  source renders it; `endPeriod` runs on the rack's worker after the bus stage.

## Self-check

- **Real / fixed:** original code faded from frame 0 of the block; fixed at the note and
  voice cause; evidence and lines above.
- **Fails without fix, passes with it (ASK 1):** `test-7.log` EXIT 8 with all four
  `RackZoneReleaseTest` slots failing after `git apply -R logs/fix.patch` exited 0;
  `test-8.log` EXIT 0 after `git apply logs/fix.patch` exited 0 and rebuild EXIT 0.
  `RackZoneFeedRunTest` passed both ways, proving the preserved `new-p8-191` regression.
- **Deterministic (ASK 2):** injected values are the `NotePlayHandleManager::acquire`
  offset/length (3/8 fpp each), `noteOff()` frames (quarter period, 3/4 period, and
  period-plus-quarter), a constant sample, and periods stepped one at a time with
  `doProcessing()`, `RackZoneFeed::run` and `endPeriod()` on the test thread; no wall-clock
  timing, sleeps, threads or audio device.
- **At the cause and complete (ASK 3):** release frame comes from `NotePlayHandle`'s own
  note-off countdown; tails live in `RackZoneInputs` and are driven by the only feed path
  `RackZoneFeed::run`/`renderChain`; `addNote` carries chain/source; `endPeriod` and
  `clear()` free tails; pooled-handle reuse cannot take a tail over. Siblings checked:
  `noteOf` is the only producer of the new `RackZoneNote` fields; render callers are
  `playVoice`, `playTails` and `RackZoneRoutingTest`; direct `playVoice` callers keep
  default arguments.
- **No collateral damage (ASK 4):** upstream release accounting, serialisation and saved
  data are unchanged; direct `playVoice` callers keep defaults (no chain/source means no
  tail); `zonesHold` only releases a tail when no zone still holds its sample; no new
  limit or check rejects another caller. The 12-test family passed (`test-8.log` EXIT 0).
- **ALREADY-FIXED / FALSE-POSITIVE evidence (ASK 5):** not applicable; the verdict is
  FIXED and the pre-fix code is cited at the top.
- **Registration:** `RackZoneReleaseTest.cpp` registered in CMake/fork-sources/
  all-sources; inherited `NotePlayHandle.h`/`.cpp` changes recorded in
  `tests/upstream-modifications.txt`; list files end with a newline.
- **Gates:** after committing the fix and tracked new file,
  `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  (`gates-3.log`) exited 0 with `RESULT: PASS` and all 8 gates PASS, including
  `fork-sources` and `all-sources-reproduce`.

## Other findings

- Upstream `NotePlayHandle::play` itself still defers a same-period release by up to
  `offset()` frames in its own release accounting; deliberately unchanged here.
- `zonesHold` matches tail samples by address; a sample freed and reallocated at the same
  address within one 256-frame fade could play the new sample for the remainder of that
  fade. Accepted in the earlier round to avoid an audio-thread reference count.
