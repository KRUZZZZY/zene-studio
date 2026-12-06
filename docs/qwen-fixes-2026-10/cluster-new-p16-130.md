FALSE-POSITIVE

# new-p16-130: JACK MIDI output truncates messages longer than three bytes

## Verdict evidence

The three-byte `OutMessage` cannot truncate a longer message, because no caller ever
feeds it more than three bytes:

- `include/MidiJackOutSchedule.h:43-47` documents `OutMessage` as "One short MIDI
  message" with `bytes[3]`.
- `src/core/midi/MidiJack.cpp:221-222` stages assembly in `t_outBytes[3]`;
  `MidiJack.cpp:231-243` (`processOutEventAt`) resets the staging length, runs the
  shared encoder, returns without queueing when the length is 0, and otherwise copies
  exactly `t_outLength` bytes. `MidiJack.cpp:245-249` (`sendByte`) states the contract:
  "longer messages (SysEx) are not carried by this port".
- The encoder it calls, `MidiClientRaw::processOutEvent`
  (`src/core/midi/MidiClient.cpp:393-464`), emits at most three bytes for every event
  type it handles: three bytes at `MidiClient.cpp:398-403` (note on/off, key
  pressure), `:413-416` (control change), `:429-432` (pitch bend) and `:454-457`
  (song position); two bytes at `:419-426` (program change, channel pressure) and
  `:449-451` (time code); one byte at `:442-446` (sync/start/continue/stop). Every
  other type - including `MidiSysEx` (`include/Midi.h:44`) - falls into `default:` at
  `MidiClient.cpp:460-462`, which warns and emits zero bytes. So a SysEx event queues
  nothing at all; it is never sent as a malformed three-byte prefix.
- The only other entry into `sendByte` is the non-audio clock path
  (`MidiClient.cpp:68-81`), narrowed to the one-byte system real-time types.
- Siblings carry the same documented contract and were left consistent (unchanged):
  `src/core/midi/MidiAlsaRaw.cpp:78-79,246-251` ("Three bytes: the longest message
  this encoder produces ... a longer one (SysEx) is not produced here") and
  `src/core/midi/MidiSndio.cpp:57-60,276-284` (same staging bound).

## Regression/characterisation test

Added two slots to `tests/src/core/MidiJackOutScheduleTest.cpp` driving the real
encoder through a `CaptureRawClient` (a `MidiClientRaw` subclass recording
`sendByte` bytes - the exact seam `MidiJack::processOutEventAt` assembles from):

- `encoderEmitsAtMostThreeBytes`: note-on, control change, pitch bend and song
  position produce exactly 3 bytes with the expected status bytes; program change
  produces 2; sync produces 1.
- `sysExIsDroppedNotTruncatedToAPrefix`: a five-byte SysEx payload
  (`F0 01 02 03 F7`) produces zero bytes and the encoder's "unhandled MIDI-event 240"
  warning - dropped whole, not truncated to `F0 01 02`.

No product code changed: this is a claim-only (FALSE-POSITIVE) closure.

## Commands and EXIT codes (from this session's logs)

- `cmake --build build --target MidiJackOutScheduleTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?`
  -> EXIT=2 (test-only compile error: capturing lambda not convertible to
  `QtMessageHandler`; fixed by using a static handler pointer in the test).
- `cmake --build build --target MidiJackOutScheduleTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?`
  -> EXIT=0.
- From `build/tests`: `ctest -R MidiJackOutScheduleTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?`
  -> EXIT=0 (1/1 passed, MidiJackOutScheduleTest).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-130 > .../logs/feature-check-1.log 2>&1; echo EXIT=$?`
  -> EXIT=0; table: PASS fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length.

## Self-check

- Red/green: no product change exists to revert, so there is no red/green pair; the
  new test pins the pre-existing encoder contract that makes the finding unreachable
  and passes with EXIT=0 (`test-1.log`). Reverting the test-only change would simply
  remove the pinned contract, not resurrect a truncation path. Claim-only closure:
  independent QA can verify the cited code/contract above.
- Determinism: `CaptureRawClient` records bytes synchronously on the calling thread;
  no wall-clock, sleeps, races, JACK server, engine or threads. Warning capture uses
  a static `qInstallMessageHandler` pointer installed and restored inside the slot.
- Completeness/siblings: every caller of `MidiJack::sendByte` is the shared encoder
  (`MidiClient.cpp:393-464`) or the one-byte non-audio path (`MidiClient.cpp:68-81`);
  sibling staged raw clients `MidiAlsaRaw`/`MidiSndio` share the same three-byte
  encoder-bound contract (`MidiAlsaRaw.cpp:78-79`, `MidiSndio.cpp:57-59`) and are
  unchanged and consistent. `MidiOss` streams bytes individually and has no staging
  buffer to truncate.
- Collateral: no product, saved-data or project behaviour changes; test-only diff.
  No limit was added, so no legitimate caller can be newly rejected (every message
  the encoder can emit still fits, as the test shows).
- ALREADY-FIXED/FALSE-POSITIVE evidence: `MidiClient.cpp:398-462` (encoder emits at
  most 3 bytes, SysEx hits `default:` with zero bytes), `MidiJack.cpp:235` (length 0
  queues nothing), `MidiJackOutSchedule.h:43` (short-message contract).

## Other findings

- Latent only: `MidiJack::sendByte` itself silences bytes past its three-byte staging
  buffer, so a hypothetical future caller bypassing the encoder could still lose
  bytes. No current caller does this (encoder maximum is three bytes), and the
  sibling raw clients document the identical staging bound, so it was not changed
  on this claim-only closure.
