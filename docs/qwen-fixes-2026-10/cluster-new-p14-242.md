FIXED

# cluster new-p14-242 - the audio overrun count was published after the frame snapshot

Finding (Luna patrol, BUG 6): "The ring publishes an even sequence value before incrementing
`m_overwritten`. A reader can therefore accept the new frames while observing the old overrun count."
Where: `include/RetroAudioRing.h:113` (historical). When: "The producer is paused after publishing
the even sequence but before updating `m_overwritten`; a snapshot times out and reads
`overwrittenCount()` during that gap, underreporting frames overwritten for the copied window."
Suggested fix: "Update the overrun counter before publishing the even sequence, so both are covered
by the same snapshot boundary."

## Verdict: REAL, and reproduced before the fix

On the base commit the producer published the window at `include/RetroAudioRing.h:134` (the even
sequence) and only then counted the loss at `:141`, i.e. outside the boundary that sequence defines.
`copyOut()` (`:199-230` on this branch) accepts a copy when the even sequence it read before the copy
is still the value it reads afterwards; `overwrittenCount()` (`:287`) was not covered by that
sequence at all, so the count a reader gets can belong to the previous period. The consumer that
pairs them is `RetroAudioCapture::takeWindow()` (`src/core/RetroAudioCapture.cpp:191-241`): it begins
a snapshot (`:201`), waits at most `QuiesceTimeoutMs = 5` ms for the producer's acknowledgement
(`:48`), reads `overwrittenCount()` (`:212`), then copies (`:215`). A producer that is *inside*
`push()` cannot acknowledge, so the timeout path is exactly where the finding's gap is observable:
`copyOut()` returns the frames that in-flight push published, while the count read a moment earlier
is the one from before it. The number is user-visible: `Window::overwritten` becomes
`overwritten_frames` in `record.retro_capture_to_take`
(`src/core/ControlCommandsRecordingRetro.cpp:216-217`).

Reproduced with the two new tests, before any product fix (`test-1-red-seam.log`):

    cmake --build $W/build --target RetroAudioCaptureTest -- -j4                    EXIT=0
    cd $W/build/tests && ctest -R '^RetroAudioCaptureTest$' --output-on-failure     EXIT=8
      FAIL!  : RetroAudioCaptureTest::theOverwriteCountIsPublishedWithTheWindowItDescribes()
         Actual   (probe.overwritten): 0
         Expected (std::uint64_t{64}): 64
      FAIL!  : RetroAudioCaptureTest::aTimedOutSnapshotCarriesTheCountOfTheFramesItCopied()
         Actual   (static_cast<std::uint64_t>(probe.window.overwritten)): 0
         Expected (before + static_cast<std::uint64_t>(chunk.size()))   : 1024
      Totals: 17 passed, 2 failed, 0 skipped, 0 blacklisted

The same run carries the rest of the finding's claim: the copied windows held the *new* frames (those
assertions in the same tests passed), only the count lagged.

## The fix

| File | Change | Why |
| --- | --- | --- |
| `include/RetroAudioRing.h:133-147` | the loss is counted at `:142`; the even sequence is published after it at `:144` | the counter is now sequenced before the release store that publishes the window, so a `copyOut()` acquire load of that value covers both |
| `include/RetroAudioRing.h:282-290` | `overwrittenCount()`'s contract states the ordering | the promise now sits where the getter is |
| `include/RetroAudioRing.h:151-166`, `:319-327`, `:361-366` | the test seam `setPublishTestHook()` / `notifyPublishTestHook()`, under `#ifdef LMMS_TESTING` | gives the regression a deterministic way to stand at the publication instant (see the test matrix); compiled out of product builds |

A `memory_order_relaxed` counter is enough *provided* it is sequenced before the release store that
publishes the window: the consumer's acquire load of the even sequence then synchronises with that
store, and everything the producer wrote before it - slots, head and now the count - is visible to
the reader that accepted the window. A counter written after the store is not covered by it, which
is exactly the defect. The reorder is the whole fix: no new atomic, no new field, no extra pass over
the frames, no extra work per period.

The file already followed this rule everywhere else, which is what makes the defect a deviation
rather than a design choice: `push()`'s paused branch (`:115-121`) increments `m_pausedDrops`
*before* it stores `m_writerAck`, and `dropPeriod()` (`:244-252`) does the same, so the counter that
covers a dropped period is published before the acknowledgement the consumer waits on
(`writerIdle()`, `:177`). `discardRetained()` (`:262-271`) deliberately leaves the cumulative
counters alone (they describe the capture, not one segment) and `reset()` (`:305`) runs with neither
side live. Only the audio ring's `m_overwritten` was published after its boundary.

Callers and siblings checked, no other product change needed:

- `src/core/RetroAudioCapture.cpp:212` - the take's read inside the handshake; now really the count
  that goes with the copied frames, including on the quiesce-timeout path.
- `src/core/ControlCommandsRecordingRetro.cpp:116` - the status line's live-ring read
  (`overwritten_frames` for `record.retro_capture_status`); a plain cumulative read, unchanged in
  meaning.
- `src/core/ControlCommandsRecordingRetro.cpp:216-217` - the take's `overwritten_frames`, taken from
  `Window::overwritten` (cluster 4901's fix), so it inherits this fix.
- `include/RetroMidiRing.h:158-163` - the MIDI ring has the same pattern (see `## Other findings`);
  deliberately not touched by this unit.

## Test matrix

- **Normal path** - `theOverwriteCountIsPublishedWithTheWindowItDescribes`
  (`tests/src/core/RetroAudioCaptureTest.cpp:315-350`): a 64-frame ring; the first 64-frame push has
  lost nothing, so the count sampled at publication must be 0; the second must publish the second
  chunk together with a count of 64. All 64 copied frames are compared against the pusher's values,
  so the test also proves the *window* was accepted, not just the counter.
- **Failure path** - the second push of the same test is the finding's failure case: before the fix
  the reader copies the new frames while the count still reads 0. The reported red run is that exact
  mismatch (`0` vs `64`).
- **Exhaustion** - `aTimedOutSnapshotCarriesTheCountOfTheFramesItCopied` (`:352-383`) fills the
  capture's 1 Mi-frame ring to `capacity()` and then pushes one more 1024-frame period, so the window
  is at its bound and that period's loss is exactly 1024 frames; the expectation is
  `before + 1024`, computed from the ring, not hardcoded to the default capacity.
- **Reconfiguration** - the capture-level test drives the real consumer `takeWindow()` from inside
  the seam: `window.quiesced` is false (the wait cannot be acknowledged while the producer is parked
  in `push()`), the copy holds the newest frames and the window's count includes their loss. The
  sample-rate reconfiguration path (`discardRetained()` on a rate change, counters untouched by
  design) stays covered by `aRateTransitionKeepsTheCumulativeCounters` (`:723-731`) in the same
  binary.
- **Audio-thread constraints** - product builds contain no seam code (`#ifdef LMMS_TESTING`); in a
  test build the seam is one acquire load of a null pointer, plus an indirect call only when a test
  installed it. No allocation, lock, wait, log or I/O, and the counter block was moved, not added to.
  Machine-checked: `python3 tests/rt-safety-sweep.py --check` **EXIT=0** - "measured 5269 region
  line(s); 3 hit(s) in 2 key(s) ... 0 key(s) fresh" (`gate-rt-safety.log`) - and the existing
  `theProducerPathDoesNotAllocate` still reports 0 allocations (in the 19 passing tests).
- **Supported platforms** - nothing outside the C++20 standard library: `std::atomic`, `static inline`
  data members (C++17), no Qt and no platform API in the added lines. The reorder uses the same
  release/relaxed operations the file already used, so Qt 5 + MSVC CI builds see no new construct.
  Every dependent target was rebuilt: `zene` plus seven test targets (`build-2`, `build-4`,
  `build-5`).

## Commands and EXIT codes

Logs: `L=/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-242.r1/logs`,
`W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-242`.

RED, first (test seam committed, fix not written):

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build $W/build --target RetroAudioCaptureTest -- -j4` | 0 | `build-1-red-seam.log` |
| `cd $W/build/tests && ctest -R '^RetroAudioCaptureTest$' --output-on-failure` | **8** | `test-1-red-seam.log` - 17 passed, 2 failed (0 vs 64; 0 vs 1024) |

GREEN (fix written):

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build $W/build --target zene RetroAudioCaptureTest -- -j4` | 0 | `build-2-green-fix.log` (`Built target zene`, `Built target RetroAudioCaptureTest`) |
| `cd $W/build/tests && ctest -R '^RetroAudioCaptureTest$' --output-on-failure` | 0 | `test-2-green.log` |
| `cd $W/build/tests && ./RetroAudioCaptureTest` | 0 | `test-7-green-unit.log` - 19 passed, 0 failed, 0 skipped |

Step 4b, with the seam kept out of the reverted patch. The seam lives in its own commit
(`ef74c8bc34`) so that reverting the *fix* leaves the test scaffolding in place; `fix.patch` is
therefore the product diff of the fix commit (`c780facdae`) against the seam commit, not
`git diff --` (which is empty once the fix is committed). Commands and codes as run:

| Command | EXIT | Log |
| --- | --- | --- |
| `git diff ef74c8bc34 c780facdae -- include/RetroAudioRing.h > $L/fix.patch` | 0 (`DIFF_EXIT=0`) | `step4b-red.log` (`fix.patch`, 42 lines) |
| `git apply -R $L/fix.patch` | 0 (`APPLY_REVERSE_EXIT=0`) | `step4b-red.log` |
| `cmake --build $W/build --target zene RetroAudioCaptureTest -- -j4` | 0 | `build-3-red-reverted.log` |
| `cd $W/build/tests && ctest -R '^RetroAudioCaptureTest$' --output-on-failure` | **8** (`CTEST_EXIT=8`) | `test-3-red-reverted.log` - 17 passed, 2 failed (0 vs 64; 0 vs 1024) |
| `git apply $L/fix.patch` | 0 (`APPLY_FORWARD_EXIT=0`) | `step4b-green.log` |
| `cmake --build $W/build --target zene RetroAudioCaptureTest -- -j4` | 0 | `build-4-green-restored.log` |
| `cd $W/build/tests && ctest -R '^RetroAudioCaptureTest$' --output-on-failure` | 0 (`CTEST_EXIT=0`) | `test-4-green-restored.log` |

Family (the ring/capture/retro set, plus the realtime sweep's own positive control):

| Command | EXIT | Log |
| --- | --- | --- |
| `cd $W/build/tests && ctest -R '^(RetroAudioCaptureTest\|RetroMidiRingTest\|MidiRetroCaptureTest\|RetroMidiCaptureCommandsTest\|RetroTakeDefaultPathTest\|SessionAudioRecordTest\|RecordingInputPathTest\|RtSafetySelfTest)$'` before those binaries existed | **8** | `test-5-family.log` - 6 `(Not Run)` (never built in this tree), the 2 that ran passed; recorded so the next row is not read as a first success |
| `cmake --build $W/build --target RetroTakeDefaultPathTest MidiRetroCaptureTest RetroMidiCaptureCommandsTest RecordingInputPathTest RetroMidiRingTest SessionAudioRecordTest -- -j4` | 0 | `build-5-family.log` |
| the same `ctest -R` family, after those builds | 0 | `test-6-family-green.log` - 100% tests passed out of 8 |

Gates:

| Command | EXIT | Log |
| --- | --- | --- |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W` (fix + tests) | 0 | `gates-1.log` (table below) |
| `python3 tests/rt-safety-sweep.py --check` | 0 | `gate-rt-safety.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $W new-p14-242` | 0 | `submit-1.log` and `submit-2.log` (re-run after the report edits) - every mechanical row PASS, `RESULT: PASS - submit`, five ASK items answered in `## Self-check` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W` (after this report and its `tests/fork-sources.txt` line were committed) | 0 | `gates-2-final.log` - same eight rows PASS, 4 changed files |

`gates-1.log` (unpiped exit 0):

```
feature-check kads-new-p14-242 (base 8e48d6bd3, 2 changed files; logs in .../build/feature-check)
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

`gates-2-final.log` (the same gates with the report and its registration line in the tree, unpiped
exit 0):

```
feature-check kads-new-p14-242 (base 8e48d6bd3, 4 changed files; logs in .../build/feature-check)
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

## Registration

`include/RetroAudioRing.h` is already registered as fork-NEW (`tests/fork-sources.txt:1405`) and
`tests/src/core/RetroAudioCaptureTest.cpp` as a fork test (`tests/all-sources.txt:3300`), so changing
both needs no manifest edit. The only new file is this report, registered in
`tests/fork-sources.txt` in the same commit (the list keeps its trailing newline). No inherited
upstream file was touched, so `tests/upstream-modifications.txt` is unchanged.

## Self-check

**The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Reverted (`git apply -R $L/fix.patch`, EXIT 0): `cmake --build ... --target zene
RetroAudioCaptureTest` **EXIT 0**, `ctest -R '^RetroAudioCaptureTest$'` **EXIT 8** with
`probe.overwritten 0, expected 64` and `probe.window.overwritten 0, expected 1024`
(`test-3-red-reverted.log`). Restored (`git apply $L/fix.patch`, EXIT 0): builds **EXIT 0**
(`build-4-green-restored.log`), the unit binary **EXIT 0** with `19 passed, 0 failed`
(`test-7-green-unit.log`) and ctest **EXIT 0** (`test-4-green-restored.log`). The same pair also
exists as the first red and green of the unit (`test-1-red-seam.log` **EXIT 8** before the fix,
`test-2-green.log` **EXIT 0** after it).

**The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values
it uses).** Both tests are single-threaded: they install the ring's publish seam
(`RetroAudioRing::setPublishTestHook`, `include/RetroAudioRing.h:159-165`) which calls back at the
publication instant inside `push()` (`:145-147`), so a reader stands exactly where the finding's
paused producer would leave it - no thread, no sleep, no timer, no retry loop. The probe's numbers
are the ring's own `copyOut()`/`overwrittenCount()` at that point; the injected values are the frame
counts (64-frame ring, 64-frame pushes; the capture's `capacity()` and 1024-frame period, read from
the ring rather than hardcoded). The capture-level test does pass through `takeWindow()`'s bounded
quiesce wait, but its outcome cannot vary: the producer is parked inside `push()` and therefore
cannot store the acknowledgement, so `window.quiesced` is always false and `overwritten` always
includes that one period. The seam is cleared by an RAII guard (`PublishSeam`,
`tests/src/core/RetroAudioCaptureTest.cpp:115-126`) so a failing assertion cannot leave a hook
pointing at a destroyed probe.

**The fix is at the cause and complete: every caller and sibling of what you changed was checked and
stays consistent.** The cause is the order of two stores inside `push()`; the fix moves the counter
before the publication. Callers of the counter: `RetroAudioCapture::takeWindow()`
(`src/core/RetroAudioCapture.cpp:212`, inside the handshake - now consistent with the frames even on
the timeout path), the capture status (`src/core/ControlCommandsRecordingRetro.cpp:116`, cumulative,
meaning unchanged) and the take's `overwritten_frames` (`:216-217`, from `Window::overwritten`).
Siblings inside the class: `m_pausedDrops` is already published before `m_writerAck` in `push()`
(`include/RetroAudioRing.h:115-121`) and in `dropPeriod()` (`:244-252`), so they did not need the same
move; `discardRetained()` (`:262-271`) leaves counters alone by documented design and `reset()`
(`:305`) runs with both sides live-free. The one sibling that does share the pattern is the MIDI ring
(`include/RetroMidiRing.h:158-163`), reported under `## Other findings` as its own unit rather than
smuggled into this diff.

**No collateral damage: old projects and saved data still load as before, and any limit or check you
added does not hit other callers that legitimately exceed it.** No project, save, serialisation or
command schema is touched: the diff is two source files, a ring header and its test
(`git diff --stat 8e48d6bd3..HEAD`). No limit and no new check was added, so nothing can refuse a
caller. The only interface addition is a test-only seam compiled out of product builds
(`#ifdef LMMS_TESTING`), and the counter's arithmetic is untouched (`lost` is computed exactly as
before, only the store order changed), so counts after a push returns are bit-for-bit what they were
- the 17 pre-existing tests in the binary, including `theWindowIsTheMostRecentFramesAndCountsWhatFellOut`
(`36` after a 100-frame push into a 64-frame ring), `theWindowCarriesTheOverwriteCountItWasCopiedWith`
and `aRateTransitionKeepsTheCumulativeCounters`, all pass unchanged.

**If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
that shows it.** Not applicable - the verdict is FIXED and the defect was reproduced (see the red
logs above). For the record, the "already fixed" reading was excluded by reading the base commit:
`git show 8e48d6bd35:include/RetroAudioRing.h` still stores the even sequence at `:134` and
increments `m_overwritten` at `:141`.

## Other findings

- **The MIDI sibling has the same ordering** (`include/RetroMidiRing.h:156-163`): `push()` stores the
  even sequence at `:158` and only then does `m_overwritten.fetch_add(1)` at `:162`, so a consumer
  that copies the last event can read a count one event short. The window is narrower (one event per
  `push()` call) and no current caller pairs the two inside a handshake `copyOut()` - the MIDI
  status/take reads (`src/core/ControlCommandsMidi.cpp:269`, `:484`) read the counter on its own -
  so it is latent rather than user-visible today. Proposed follow-up (separate unit, same shape as
  this one): move the increment before the even store, add a publish seam to `RetroMidiRing` and the
  matching assertion in `tests/src/core/RetroMidiRingTest.cpp`.
- `tests/src/core/RetroAudioCaptureTest.cpp` grew from 683 to 814 lines, over the 500-line guideline.
  The file-length gate passes (no new item in my files: the file was already over the line and the
  ratchet measures new items), but a later unit may want to split the ring-level cases into their own
  registered test file the way the interleaved-WAV dither regression was split.
