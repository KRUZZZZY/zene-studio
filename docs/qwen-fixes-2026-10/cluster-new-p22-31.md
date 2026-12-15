FALSE-POSITIVE

new-p22-31: FALSE-POSITIVE

The finding says `snapshotWindow()` under-reports loss when `copyOut()` returns more than 0 but fewer than `bufferedCount()`. That return value cannot occur, and even if it could, the field it would set is unobservable. No product file was changed. The premise is refuted twice, independently: by the ring's copy contract (the copy is a clamp by the caller's buffer, and the caller's buffer is `bufferedCount()` read earlier from a monotonically growing head) and by the consumers (`snapshot.refused` is only read for an EMPTY window, so a non-zero `refused` next to a non-empty window would be dead code).

## Evidence: a partial copy of the caller's own request is impossible

- The caller sizes the destination from `bufferedCount()` before the snapshot (`src/core/ControlCommandsMidi.cpp:93`), copies into it (`:103`) and never offers a larger or smaller request.
- `copyOut()` copies exactly `min(retained, maxEvents)` and returns that count on a validated read: `include/RetroMidiRing.h:199-201` (`first` clamps at capacity, `retained = head - first`, `count = std::min(retained, maxEvents)`) and `:213` (`return count`). On a torn read it retries, then returns 0 and counts the refusal (`:217-218`). There is no third return value: the function never returns a truncation.
- `bufferedCount()` is the same clamp on the same head: `include/RetroMidiRing.h:229-233`, `min(head, capacity)`. `m_head` only ever increases, and the only store is the producer's `m_head.store(head + 1, ...)` at `:157`.
- So with `maxEvents` taken at an earlier instant, `retained` at copy time is `>= maxEvents`, and `min(retained, maxEvents) == maxEvents`. Concretely: `copied == bufferedCount()` on every successful read, and `copied == 0` on a refused one.
- The producer cannot add events while the copy runs either: `push()` drops and acknowledges while a snapshot is pending (`include/RetroMidiRing.h:142-149`), and a push that slipped in before `beginSnapshot()` can only make `retained` larger, which cannot shrink `copied`.
- Executable check of the same contract, single-threaded, no sleeps and no timers: the scratch probe `probe-snapshot-partial.cpp` (in the log folder, not in the repository) drives the shipped header over `retained 0..12 x requested 0..12` and over the caller's exact shape (`counted 0..12` with `0..4` arrivals in the gap before `beginSnapshot()`). Result `probe-run-2.log`, EXIT=0: "copied == min(retained, requested) for every pair" and "the copy fills the request the caller measured". The existing suite pins the same two properties: `tests/src/core/RetroMidiRingTest.cpp:183` (`CopyOut_IsClampedByTheBufferTheCallerOffers`) and `:225` (`Snapshot_PausesTheProducerAndCountsWhatItDropped`), both passing (ctest EXIT=0 below).

## Evidence: even a hypothetical partial copy would be unobservable

- `snapshot.refused` is written in one place (`src/core/ControlCommandsMidi.cpp:111`) and read in one place (`:346`, inside `emptyWindowFailure()`).
- `emptyWindowFailure()` is only called when the window is empty: `src/core/ControlCommandsMidi.cpp:439` and `:497`, both guarded by `snapshot.events.empty()`. So `refused` is consulted only when `copied == 0`, which is exactly the case the current code already handles.
- `midi.retro_capture_status` does not report `refused` at all: it reports the ring's own counters (`paused_dropped` at `:269`, `refused_snapshots` at `:271`). So the proposed `refused = bufferedCount - copied` would set a field that no non-empty window ever reads.
- The proposed arithmetic is also wrong for the one state it names. When events arrive between the count and `beginSnapshot()`, the copy still fills its request and `bufferedCount() - copied` becomes the number of NEW arrivals. Probe case 4 (`probe-run-2.log`): `requested=8 copied=8 refusedByProposedFix=3` - a complete copy reported as 3 refused events. No loss happened: those three events are retained in the ring for the next snapshot.
- The audio sibling uses the same shape deliberately: `src/core/RetroAudioCapture.cpp:225` and `:238` set `window.refused = ring.bufferedCount()` only on a read that did not validate, and its destination is oversized by `SnapshotSlackFrames` (`:53`, `:199`) precisely because `copyOut()` copies the OLDEST frames that fit. The MIDI path has no slack, but its request is the exact count, so the "newest left out" case there is a snapshot boundary, not loss: the events remain in the ring and the next snapshot includes them.

## Test matrix (written before concluding; no product edit)

| Path | What the code does | How it was checked |
| --- | --- | --- |
| Normal: N retained, request N | `copied == N`, refused 0 | probe case 1 (`requested=3 copied=3`), probe case 2 (all pairs == `min`), `RetroMidiRingTest` `CopyOut_IsClampedByTheBufferTheCallerOffers` PASS |
| Failure: no consistent window inside 64 attempts | `copied == 0`, `refused == bufferedCount()`, reply is `Busy` with the count (`ControlCommandsMidi.cpp:346-351`) | read: `include/RetroMidiRing.h:217-218` + `:346`; not driven, because the retry budget is a producer/consumer race and the brief forbids a timing test (the ring counts it in `refusedSnapshots()`, covered by `RetroMidiRingTest`) |
| Exhaustion / drop-oldest (window at capacity, head wrapped) | both `bufferedCount()` and `copyOut()` clamp at capacity, so the equality holds | probe case 3 (`requested=8 copied=8 overwritten=13`), `RetroMidiRingTest` `WrapAround_PreservesArrivalOrder` PASS |
| Reconfiguration | the ring is a fixed-capacity member built once (`src/core/RetroMidiCapture.cpp:94`) and never re-created or cleared; only `push()` (`:129`) moves the head | read of `include/RetroMidiCapture.h:115-123` and every use of `m_ring`; no reset/reallocate path exists |
| Audio-thread constraints | no product change, so nothing new on the MIDI or audio thread | n/a |
| Platform build | no product change, no header/ABI change | the three test binaries built on this Linux configuration, and the probe builds against the unmodified header |

Because no product code changed, procedure step 4 (RED) and step 4b (reverse-apply the fix, show the test fail, restore, show it pass) do not apply: there is no fix to reverse and no test that could distinguish a change. `fix.patch` is therefore empty, and I did not create a fake one.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-31.r1/logs`. Every command below ran in this session; the log named holds its output.

| Evidence | Command | Result |
| --- | --- | --- |
| Gates, baseline (nothing changed yet) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-0-baseline.log 2>&1` | EXIT=0, `RESULT: PASS`, 8 rows PASS, "no new item in your files" for both ratchets |
| Test inventory | `ctest -N > .../ctest-list-1.log 2>&1` (from `build/tests`) | EXIT=0; the retro-capture family exists: `RetroMidiRingTest`, `RetroMidiCaptureCommandsTest`, `MidiRetroCaptureTest`, `ControlRetroCapture` |
| Family, first attempt | `ctest -R 'RetroMidiRingTest\|RetroMidiCaptureCommandsTest\|MidiRetroCaptureTest\|ControlRetroCapture' --output-on-failure > .../test-1-retro-baseline.log 2>&1` | EXIT=8 - the three C++ tests were "Not Run": their binaries were not built in this tree yet (recorded, not a code failure) |
| Build those binaries | `cmake --build build --target RetroMidiRingTest RetroMidiCaptureCommandsTest MidiRetroCaptureTest -j4 > .../build-1-tests.log 2>&1` | EXIT=0, `[100%] Built target MidiRetroCaptureTest` |
| Family, after the build | `ctest -R 'RetroMidiRingTest\|RetroMidiCaptureCommandsTest\|MidiRetroCaptureTest' --output-on-failure > .../test-2-retro-family.log 2>&1` | EXIT=0, `100% tests passed out of 3` |
| Scripted control test | `ctest -R '^ControlRetroCapture$' --output-on-failure > .../test-3-control-retro-capture.log 2>&1` | EXIT=0, `***Skipped` - it returns 77 because this host supplies no real MIDI source (`tests/CMakeLists.txt:8446-8457`, `SKIP_RETURN_CODE 77`); skipped before and after, unrelated to this work |
| Probe build, v1 | `g++ -std=c++20 -O1 -I include -o <log>/probe-snapshot-partial <log>/probe-snapshot-partial.cpp > .../probe-build-1.log 2>&1` | EXIT=0 |
| Probe run, v1 | `<log>/probe-snapshot-partial > .../probe-run-1.log 2>&1` | EXIT=1 - my own check was mis-specified: "copied is 0 or exactly the request" is false for `requested < retained`, which is a CLAMP by design (`include/RetroMidiRing.h:184-192`: "at most maxEvents", and `:191` returns 0 for a zero request). Fixed the probe to the caller's shape; nothing in the product changed |
| Probe build, v2 | same `g++` line, `> .../probe-build-2.log 2>&1` | EXIT=0 |
| Probe run, v2 | `<log>/probe-snapshot-partial > .../probe-run-2.log 2>&1` | EXIT=0, `SUMMARY: 0 failed` |

## Files committed

- `docs/qwen-fixes-2026-10/cluster-new-p22-31.md` (this report). No product file, test file, gate or registration list was changed, which is why `tests/fork-sources.txt` and `tests/upstream-modifications.txt` are untouched.

## Self-check

Pre-submit run: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-31 > .../logs/submit-check-1.log 2>&1` -> EXIT=0, `RESULT: PASS - submit`, with every mechanical item PASS (commits on the branch, tree clean, report verdict, claim-only closure, gates) and no FAIL. The proof manifest is `.../logs/proof.json`: unit `new-p22-31`, the worktree, this commit, the claim, and three `code-reference` artifacts (`src/core/ControlCommandsMidi.cpp:107`, `:346`, `include/RetroMidiRing.h:201`) plus the probe and family logs with their sha256.

- **Regression test fails with the product change reverted and passes with it.** Not applicable and not claimed: there is no product change and no new test, because the code path the finding names is unreachable and its output unobservable. The evidence for the verdict is the code references plus the probe (`probe-run-2.log`, EXIT=0) and the passing existing family (`test-2-retro-family.log`, EXIT=0).
- **The test is deterministic.** No new test was written. The probe is single-threaded, uses injected tick values (`0..12`), and has no sleep, timer, thread or wall clock; it drives `beginSnapshot()` / `push()` / `copyOut()` / `endSnapshot()` in a fixed order. The two existing tests cited (`RetroMidiRingTest.cpp:183`, `:225`) are deterministic in the same way - the second one asserts the drop by calling `push()` between `beginSnapshot()` and `copyOut()`.
- **The fix is at the cause and complete; every caller and sibling was checked.** No fix was made. The three callers of `snapshotWindow()` are `midi.retro_capture_status` (`src/core/ControlCommandsMidi.cpp:244`), `midi.retro_capture_to_clip` (`:438`) and `readRetroWindow` (`:496`, used by `src/core/ControlCommandsSessionCapture.cpp:128`); all route an empty window through `emptyWindowFailure()` (`:439`, `:497`), so all three read `refused` only when `copied == 0`. Sibling: the audio capture's `takeWindow()` keeps the same rule (`src/core/RetroAudioCapture.cpp:225`, `:238`). Sibling commands in the same group (`midi.retro_capture_arm`, `midi.retro_capture_status`, `midi.retro_capture_to_clip`, and `midi.retro_capture_reconnect*`) are untouched.
- **No collateral damage.** No product file changed, so project files, saved data, the undo stack and every existing caller behave exactly as before. The pre-existing test family passes (`test-2-retro-family.log`, EXIT=0).
- **Verdict evidence (FALSE-POSITIVE).** `src/core/ControlCommandsMidi.cpp:107` sets `refused` only when `copied == 0`; `include/RetroMidiRing.h:199-201`, `:213`, `:217-218` and `:229-233` make `copied` either `bufferedCount()` or 0, never anything in between; and `src/core/ControlCommandsMidi.cpp:346` is the only read of the field, reachable only from `:439` and `:497` under `snapshot.events.empty()`.
- **Gates.** `feature_check.py` before the change: EXIT=0, `RESULT: PASS` (`gates-0-baseline.log`). After the report: see `gates-1-after-report.log`, linked in the commit message - this report is the only changed file, and complexity/file-length report "no new item in your files".

## Other findings

- `src/core/ControlCommandsMidi.cpp:93` sizes the snapshot from `bufferedCount()` before `beginSnapshot()`, so events that arrive in that gap are left out of the window (they stay in the ring and the next snapshot sees them). The audio sibling avoids the equivalent gap with `SnapshotSlackFrames` (`src/core/RetroAudioCapture.cpp:53`, `:199`). Not loss, and not the finding; noted, not changed.
- A narrow race makes a *spurious* `Busy` possible: if the ring is empty at `:93` and one event arrives before `beginSnapshot()` at `:95`, `copyOut()` returns 0 at once (empty request) and `:107` then sees `bufferedCount() > 0`, so `emptyWindowFailure()` says "the MIDI thread never stopped writing long enough" (`:349`) instead of "the capture window is empty" (`:354`). Over-reporting, not under-reporting, and a retry captures the event. Not changed: out of this finding's scope.
- Nothing verified with a thread sanitizer: local TSan does not run on this box, so the concurrency argument above is a reading of the release/acquire protocol in `include/RetroMidiRing.h`, plus the single-threaded probe and the suite's own concurrent test (`CopyOut_WithoutASnapshotIsSafeWhileTheProducerRuns`).
