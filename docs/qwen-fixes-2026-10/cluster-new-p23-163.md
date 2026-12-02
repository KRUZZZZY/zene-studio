FALSE-POSITIVE

## Decision and evidence

The reported defect cannot occur on this branch: the offset parameter is unsigned, and the line already
saturates before the narrowing cast.

- `include/LmmsTypes.h:43` is `using f_cnt_t = std::uint64_t; // standard frame-count`. The parameter of
  `MidiJack::processOutEventAt` (`src/core/midi/MidiJack.cpp:231`) and of its base declaration
  (`include/MidiClient.h:66`) is that type, so the function cannot hold a negative offset. The finding's
  premise - "keeps a negative value when f_cnt_t is signed" - is false for this tree. A caller's signed
  negative would be converted to 2^64-1 at the call boundary, before the function body runs.
- The line itself (`src/core/midi/MidiJack.cpp:239`) is

  ```cpp
  message.frame = static_cast<std::uint32_t>( std::min<f_cnt_t>( offset, std::numeric_limits<std::uint32_t>::max() ) );
  ```

  The bound 4294967295 converts to `f_cnt_t` exactly, the minimum is therefore <= 4294967295, and the
  narrowing cast is exact. There is no wrap to "~2^32", no truncation, and no undefined behaviour. The
  saturation is what makes the cast to `OutMessage::frame` (`std::uint32_t`,
  `include/MidiJackOutSchedule.h:44-49`) well defined; the opposite of the reported hazard.
- Whatever frame reaches `midijack::OutMessage::frame` is bounded again where it is used:
  `cycleFrame()` returns `nframes == 0 ? 0 : std::min(frame, nframes - 1)`
  (`include/MidiJackOutSchedule.h:81-84`), and a message from an earlier cycle returns 0
  (`include/MidiJackOutSchedule.h:87-90`). `jack_midi_event_write()` in `MidiJack::JackMidiWrite()`
  (`src/core/midi/MidiJack.cpp:260-275`, the call at `:269`) therefore never receives a frame >= nframes.
- The suggested fix ("clamp offset to 0 before the min/cast") is a no-op here: for an unsigned
  `f_cnt_t`, `offset < 0` is always false. The demonstration below prints
  `((f_cnt_t)-1 < 0) = 0`.

## History on this branch

The clamp did not arrive as a later repair: `processOutEventAt` was written with it.

- `git log -S 'numeric_limits<std::uint32_t>::max()' -- src/core/midi/MidiJack.cpp` lists one commit,
  `d92e543437` ("0.5.0 catch-up wave 1: engine gaps and the open fixes"), which is also the commit
  `git blame -L 228,245 src/core/midi/MidiJack.cpp` attributes line 239 to.
- In the earlier W4 feature commit `6cd04161e6` the file is 267 lines and has no `processOutEventAt`
  (`git show 6cd04161e6:src/core/midi/MidiJack.cpp` writes every queued message at frame 0). No state of
  this branch ever contained an unclamped negative-to-uint32 cast at this site, so "ALREADY-FIXED" would
  overstate the history; the mechanism simply never existed.

## Producers and siblings checked

- `MidiJack::processOutEvent()` passes a literal 0: `processOutEventAt( event, time, port, 0 )`
  (`src/core/midi/MidiJack.cpp:226-229`).
- `MidiPort::processOutEvent( const MidiEvent&, const TimePos&, f_cnt_t offset )`
  (`src/core/midi/MidiPort.cpp:196`) forwards its own `f_cnt_t` parameter to the client
  (`:222`); the declaration documents it as "frames into the engine period the event was produced at"
  (`include/MidiPort.h:156-159`).
- Every producer of that offset is `f_cnt_t`-typed or passes 0: `NotePlayHandle::play()`
  (`src/core/NotePlayHandle.cpp:326-329`), the keyswitch sends (`src/tracks/InstrumentTrackNotes.cpp:252`
  and `:260`), `MidiController::processOutEvent` (`src/core/midi/MidiController.cpp:121-124`), the
  `InstrumentTrack::processOutEventImpl` forward (`src/tracks/InstrumentTrack.cpp:720`); the remaining
  callers pass the default 0 (`src/core/ControllerScript.cpp:489`, `:506`, `src/core/McuSurface.cpp:263`,
  `include/MidiSurfaceInput.h:113`, `src/core/midi/MidiClient.cpp:59-63`).
- Sibling implementation `MidiAlsaSeq::processOutEventAt` (`src/core/midi/MidiAlsaSeq.cpp:348-362`) takes
  the same unsigned `f_cnt_t offset` and uses it only as a relative nanosecond due point; it narrows
  nothing to 32 bits. Nothing to keep consistent: no producer yields a negative or wrapped offset, and the
  ALSA sibling's contract is documented separately at `include/MidiAlsaSeq.h:120-124`.

## Demonstration (compiled against the product headers)

A scratch program in the log folder (`scratch-frame-check.cpp`, not added to the repository) includes
`include/LmmsTypes.h` and `include/MidiJackOutSchedule.h` and reproduces the exact expression from
`MidiJack.cpp:239`. `frame-check-build.log`:

```
COMPILE_EXIT=0
sizeof(f_cnt_t)=8  is_unsigned=1  is_signed=0
(f_cnt_t)-1 = 18446744073709551615
frameFor(0)          = 0
frameFor(200)        = 200
frameFor((f_cnt_t)-1)= 4294967295
cycleFrame(frameFor((f_cnt_t)-1), 256)      = 255
cycleFrame(msg, sameCycle 7, 256)           = 255
cycleFrame(msg, laterCycle 8, 256)          = 0
((f_cnt_t)-1 < 0) = 0
RUN_EXIT=0
```

The worst case any caller can produce is the cycle's last frame (255 of 256), which is the documented
bound for "a frame past the cycle" (`include/MidiJackOutSchedule.h:79-84`), not an arbitrary or
out-of-range frame. The existing regression `MidiJackOutScheduleTest::aMessageIsWrittenAtItsFrame`
(`tests/src/core/MidiJackOutScheduleTest.cpp:158-166`, including `cycleFrame(9000, 256) == 255` and
`cycleFrame(10, 0) == 0`) pins that contract and passes in this session (below).

## Commands and results

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-163.r1/logs`.

| Command | Exit | Evidence |
|---|---:|---|
| `cmake --build build --target MidiJackOutScheduleTest MidiOutTimingTest -j4` (from the worktree) | 0 | `build-1.log`; ends `[100%] Built target MidiOutTimingTest`, `BUILD_EXIT=0`. The build waited in the shared `build_guard.py` pool before it started; both test binaries were produced at 08:51. |
| `ctest -R 'MidiJackOutScheduleTest|MidiOutTimingTest' --output-on-failure` (from `build/tests`) | 0 | `test-1.log`; `100% tests passed out of 2`, `Total Test time (real) = 0.61 sec`, `TEST_EXIT=0`. Registration 162 `MidiOutTimingTest` and 310 `MidiJackOutScheduleTest` both `Passed`. |
| `./MidiJackOutScheduleTest -v1` (from `build/tests`) | 0 | `test-2.log`; `Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms`, `RUN_EXIT=0`. `quitFlagIsAtomic` passes rather than skipping, so this binary has `LMMS_HAVE_JACK`. |
| `g++ -std=c++20 -O2 -Wall -Wextra -I <worktree>/include scratch-frame-check.cpp -o scratch-frame-check` (in the log folder), then `./scratch-frame-check` | 0, 0 | `frame-check-build.log`; `COMPILE_EXIT=0`, `RUN_EXIT=0`, output quoted above. |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-2.log`; `RESULT: PASS`, `GATE_EXIT=0`, with this report counted (`1 changed files`). All eight rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`); the two ratchets report "no new item in your files". The first run (`gate-1.log`, same result, `0 changed files`) preceded the report. The wording-only commits after `gate-2.log` touch this report only; `tests/fork-sources-gate.sh` scans `src/`, `include/`, `plugins/`, `tests/`, `tools/` and `modules/`, so no gate reads this file. |

No RED/GREEN pair exists because there is no product change: the packet is this report alone. The
procedure's step 4b (revert the product diff, rebuild, expect a failing test) has nothing to revert.

## Test matrix

No fix target exists, so the applicable checks are the contract's:

- Normal path: `offset` 0 and 200 keep their frame (`frame-check-build.log`); the ctest family above passes.
- Degenerate / failure path: the largest value the parameter can hold (2^64-1) saturates to 4294967295 and
  is bounded to the cycle's last frame, or to frame 0 when the cycle has moved on.
- Exhaustion: `aFullCycleLeavesTheRestQueued` and `deferredMessagesKeepTheirCycleOrder` pass
  (`test-2.log`); this packet changes no queue, capacity or draining code.
- Audio thread: `MidiJack::JackMidiWrite()` is untouched; this packet adds no allocation, lock, wait, log
  or Qt call to any realtime function, because it adds no code.
- Platforms: the type is fixed in `include/LmmsTypes.h:43` (`std::uint64_t` on every toolchain), and the
  demonstration uses only `<algorithm>`, `<limits>`, `<cstdint>` and the header-only schedule helpers, so it
  is not platform-specific. No build option, feature flag or JACK version is involved.

## Self-check

- **Regression FAILS with the product change reverted / PASSES with it (exit codes).** Not applicable: this
  packet has no product change (verdict FALSE-POSITIVE; the branch diff is this report alone). No test was
  weakened or added. The pass side that exists was run: `test-1.log` (`TEST_EXIT=0`, 2/2) and `test-2.log`
  (`RUN_EXIT=0`, 7 passed, 0 failed, 0 skipped), including `aMessageIsWrittenAtItsFrame`, which pins the
  frame bound the finding is about. The fail side cannot exist without inventing a defect; the arithmetic
  that rules it out was executed instead (`frame-check-build.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The demonstration injects constants
  only: 0, 200, `(f_cnt_t)-1`, and fixed cycle ids 7 and 8 against `nframes` 256. It has no clock read,
  sleep, thread or random input. The ctest family I ran contains `MidiOutTimingTest`, which does measure
  wall-clock latency, but it is a pre-existing, unrelated test of the ALSA due-time path, not part of my
  evidence for this verdict; the verdict rests on `MidiJackOutScheduleTest` and the constant demonstration.
- **The fix is at the cause and complete: every caller and sibling was checked.** No fix was applied, so no
  caller can be left inconsistent by this packet. For completeness of the verdict: the base declaration
  (`include/MidiClient.h:66`), the only call into the JACK override
  (`src/core/midi/MidiPort.cpp:222`, declared `include/MidiPort.h:156-159`), the per-track and play-handle
  producers (`src/tracks/InstrumentTrack.cpp:720`, `src/tracks/InstrumentTrackNotes.cpp:252`, `:260`,
  `src/core/NotePlayHandle.cpp:326-329`, `src/core/midi/MidiController.cpp:121-124`) and the sibling
  `MidiAlsaSeq::processOutEventAt` (`src/core/midi/MidiAlsaSeq.cpp:348-362`) all carry a `f_cnt_t` or a
  literal 0; none can supply a negative value.
- **No collateral damage.** The branch changes only `docs/qwen-fixes-2026-10/cluster-new-p23-163.md`: no
  product code, test, project format or command code changed. Old projects load exactly as before, and no
  limit or validation check was added that could reject another caller.
- **If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract that shows it.**
  `include/LmmsTypes.h:43` (`f_cnt_t` is `std::uint64_t`) removes the premise; `src/core/midi/MidiJack.cpp:239`
  already saturates to `std::numeric_limits<std::uint32_t>::max()` before the cast; and the intended bound is
  documented and tested at `include/MidiJackOutSchedule.h:79-90` and
  `tests/src/core/MidiJackOutScheduleTest.cpp:158-166`. The executed values are in `frame-check-build.log`.

## Other findings

- `src/core/midi/MidiAlsaSeq.cpp:357-358` converts the same unsigned offset with
  `static_cast<std::int64_t>( offset ) * 1000000000LL / rate` without a guard. For offsets beyond roughly
  9.2e9 frames that multiplication overflows a signed 64-bit value; no caller in the tree sends such an
  offset (all pass 0 or a within-period frame count), so it is not reachable today and is not this
  cluster's finding. Left unchanged.
- `schemas/proof.json` is not present on this machine (checked the run directory, `~/.config/kads/zene`,
  `~/.local/share/zene-bunny-fix` and the worktree), so the manifest's `code-reference` field names
  (`kind`, `file`, `line`, `note`) were taken from earlier accepted manifests under
  `~/.config/kads/zene/state/runs/*/logs/proof.json` and could not be validated against the schema here.
