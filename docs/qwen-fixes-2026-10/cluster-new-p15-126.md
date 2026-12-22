FIXED

# cluster new-p15-126: WinMM sends SysEx through the short-message API

## Verdict

REAL. At the branch base (HEAD = `8e48d6bd35`) the WinMM output has one driver call and no
SysEx branch:

- `src/core/midi/MidiWinMM.cpp:63-72` `MidiWinMM::processOutEvent()` packs **every** event with
  `winmmShortMessage( event )` (`:65`) and hands the resulting `DWORD` to
  `m_output.processOutEvent( port, shortMsg )` (`:70`). No test of `event.type()`.
- `include/MidiWinMMShortMessage.h:40-50` is the packer: `:42` `status = event.type() + event.channel()`
  and `:48-49` the two data bytes come from `event.param(0)` / `event.param(1)`.
  For a `MidiSysEx` event the status is therefore `0xF0` and the two "data" bytes are the payload
  **length**: `include/MidiEvent.h:58-68` stores the SysEx length in the union that `param(0)` and
  `param(1)` read (`include/MidiEvent.h:203-215`).
- `include/MidiWinMM.h:149-157` `WinMMSink::send()` is the only place a device is spoken to:
  `midiOutShortMsg( ... )` (`:154`). In the product tree (`src/core`, `include`) there is no
  `midiOutLongMsg` and no `MIDIHDR` at all - the only hits next to my new comments are
  `src/3rdparty/jack2/windows/winmme/JackWinMMEOutputPort.cpp:219`,
  `plugins/CarlaBase/carla/source/modules/juce_audio_devices/native/juce_win32_Midi.cpp:586` and
  `plugins/CarlaBase/carla/source/modules/rtmidi/RtMidi.cpp:2491` (vendored code, not this client).
- Microsoft documents `midiOutShortMsg` as sending a *short* message - a status byte and two
  optional data bytes in a `DWORD`
  (`https://learn.microsoft.com/en-us/windows/win32/api/mmeapi/nf-mmeapi-midioutshortmsg`) - and
  `midiOutLongMsg` as the call that sends a *system-exclusive* message, from a buffer prepared with
  `midiOutPrepareHeader`
  (`https://learn.microsoft.com/en-us/windows/win32/api/mmeapi/nf-mmeapi-midioutlongmsg`).

So a `MidiSysEx` event becomes a truncated `0xF0` start whose two data bytes are the payload
length; the payload never leaves the process, and a receiver that sees the truncated start waits
for an EOX a short message cannot carry. The intended contract for an event a backend cannot carry
is visible in the sibling backend: `src/core/midi/MidiAlsaSeq.cpp:545-547` refuses an unhandled
output event explicitly (`default: qWarning( "MidiAlsaSeq: unhandled output event %d\n" ); return;`)
instead of sending something corrupted.

Reachability: no in-tree producer emits `MidiSysEx` on an output port today (grep: `MidiSysEx`
appears in `include/Midi.h:44`, the ALSA-seq *input* decoder `src/core/midi/MidiAlsaSeq.cpp:116`,
the retro-capture tests and the docs), so the defect is latent but real: any caller - a plug-in, a
future feature - that sends one through a `MidiPort` reaches the packing above.

## Decision and fix

The finding allows two fixes: the long-message path, or an explicit refusal. This run takes the
refusal, for a stated reason: `midiOutLongMsg` needs a `MIDIHDR` pipeline (prepare header, keep the
buffer alive until the header returns, unprepare), it lives entirely inside
`#ifdef LMMS_HAVE_WINMM`, and this machine has no Windows toolchain and cannot run a WinMM driver -
writing that would be unverified driver code. The refusal is the same contract `MidiAlsaSeq`
already implements, and it is placed in the platform-neutral class production and the regression
share, so it is executed and tested here.

What changed (smallest correct set; no new file, no new command, no API rename):

- `include/MidiWinMMShortMessage.h:75-80` - `winmmHasShortMessageForm( std::uint32_t message )`:
  a word whose status byte is `0xF0` (SysEx start) or `0xF7` (SysEx end) is not a short message.
  Documented at `:59-74` with the two Microsoft URLs and what the packed word used to contain.
- `include/MidiWinMMShortMessage.h:44-49` - the packer no longer adds a channel nibble to a
  *system* message's status. A `MidiSysEx` event defines no channel, so a stale channel field would
  have turned the start byte into the undefined `0xF5` and slipped a truncated start past the
  refusal. Channel-voice packing is byte-identical to before (`type + channel`).
- `include/MidiWinMMOutput.h:172-183` - `processOutEvent()` refuses such a word **before any queue
  work** and counts it in `overflowCount()` (one `fetch_add`, `memory_order_relaxed`). This is the
  choke point every message passes: the queue is the only route to `WinMMSink::send()`, and the
  same function serves the audio thread and the second producer path
  (`MidiClient::processNonAudioOutEvent` -> `processOutEvent`, `src/core/midi/MidiClient.cpp:61-65`).
- `include/MidiWinMMOutput.h:68-73` and `:213-214`, `include/MidiWinMM.h:126-132` - the docs say
  what the counter now counts. The refusal is therefore visible through the MIDI status the client
  already reports (`outputQueueOverflowCount()` -> `src/core/ControlCommandsMidi.cpp:276`), with no
  new control command and no snapshot change (`tools/mcp-zene-control/zene_control/commands_snapshot.json`
  is not in the diff).
- `src/core/midi/MidiWinMM.cpp:70-73` - comment only, at the call site; no behaviour change there.

Why the guard is on the packed word and not on the event: the word is what the queue carries and
what `midiOutShortMsg` consumes, it is the one path both producers use, and the packer fix above
makes `event -> word` total (every `MidiSysEx` event, whatever its channel field, packs to `0xF0`).
`MidiEOX` is refused with it because `0xF7` is likewise not a short-message status. No other status
byte is checked, so every family that does have a short form - channel voice, the clock bytes
`0xF8/0xFA/0xFB/0xFC`, tune request, active sensing - is untouched.

## Test matrix (`tests/src/core/MidiWinMMShortMessageTest.cpp`)

The target already existed and is registered (`tests/CMakeLists.txt:623`,
`tests/fork-sources.txt:2500`), so the regression went into it; its build tree is `build/`.

| Case | Slot |
|---|---|
| The bug: a SysEx word is not delivered, and the refusal is counted | `sysExIsRefusedInsteadOfSentAsATruncatedStart` (first block) |
| SysEx end delimiter (`0xF7`) is refused too | same slot |
| Normal path: messages with a short form still go out untouched, in order (note-on, pitch bend, the clock byte `0xF8`, a control change with a non-zero unused byte) | same slot, middle block |
| The refused word is a `0xF0` start, whatever the channel field says | same slot, last assertions |
| Exhaustion: full queue drops the newest, counts them, never blocks | `queueFullDropsNewestAndCounts` |
| Reconfiguration: unsubscribe / remove / port mode / re-subscribe | `subscriptionChangesTakeEffectImmediately` |
| Audio-thread constraint: submission allocates and frees nothing (operator-new probe, malloc watch, Qt-container control) | `submissionIsAllocationFree` |
| Driver call runs off the submitting thread | `workerSendsOffTheSubmittingThread` |
| Teardown: queued commands discarded, new submissions refused, reopen | `clearDevicesDiscardsQueuedCommandsAndStopsSends`, `clearDevicesWaitsForInFlightSink` |
| Supported-platform build | the changed headers are platform-neutral and are compiled into this target on Linux/macOS/Windows; the only Windows-guarded file touched (`src/core/midi/MidiWinMM.cpp`, `#ifdef LMMS_HAVE_WINMM`) changed by a comment |

Prerequisite check before editing: the target builds and passes at the base (build-1-baseline.log
EXIT=0, test-1-baseline.log EXIT=0, 1/1 passed); `MidiWinMMOutput` is included only by
`src/core/midi/MidiWinMM.cpp` (Windows TU) and this test, so no other Linux target compiles the
changed declarations (`zene` rebuilt anyway, build-10-zene.log EXIT=0).

Two pre-existing slots had to change their *data*: `queueFullDropsNewestAndCounts` and
`submissionIsAllocationFree` used bare sequential ids as command words, and id 240 is `0xF0`. They
now tag each id as a note-on (`shortMessageId()`, `tests/src/core/MidiWinMMShortMessageTest.cpp:69-76`)
so a generated id cannot collide with a status the queue must refuse. Every assertion, count and
order check in both slots is unchanged - nothing was weakened, and no test gained a skip.

## Commands and exit codes (logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-126.r1/logs/`)

```text
# base, before any edit
CCACHE_DISABLE=1 cmake --build build --target MidiWinMMShortMessageTest -j4      # EXIT 0  (build-1-baseline.log)
cd build/tests && ctest -R '^MidiWinMMShortMessageTest$' --output-on-failure     # EXIT 0  (test-1-baseline.log, 1/1 passed)

# RED: test added, product code untouched
CCACHE_DISABLE=1 cmake --build build --target MidiWinMMShortMessageTest -j4      # EXIT 0  (build-2-red.log)
cd build/tests && ctest -R '^MidiWinMMShortMessageTest$' --output-on-failure     # EXIT 8  (test-2-red.log)
#   FAIL! sysExIsRefusedInsteadOfSentAsATruncatedStart(): drainForTesting() Actual 1, Expected 0

# GREEN, and the first run of the whole slot set
CCACHE_DISABLE=1 cmake --build build --target MidiWinMMShortMessageTest -j4      # EXIT 0  (build-4-green.log)
cd build/tests && ctest -R '^MidiWinMMShortMessageTest$' --output-on-failure     # EXIT 0  (test-4-green.log)
cd build/tests && ./MidiWinMMShortMessageTest                                    # EXIT 0  (test-5-slots.log, 15 passed, 0 failed, 0 skipped)

# 4b: revert the product hunks, rebuild, the test must FAIL; restore, rebuild, it must PASS.
#     fix.patch is generated from the commit that holds the product code (HEAD~1..HEAD), so both
#     commands below are reproducible from the committed tree; they are the ones in logs/proof.json.
git diff HEAD~1..HEAD -- include/MidiWinMMShortMessage.h include/MidiWinMMOutput.h \
       include/MidiWinMM.h src/core/midi/MidiWinMM.cpp > <logs>/fix.patch        # PATCH_DIFF_EXIT=0
git apply --check -R <logs>/fix.patch                                            # REVERSE_CHECK_EXIT=0
git apply -R <logs>/fix.patch                                                    # REVERSE_APPLY_EXIT=0
CCACHE_DISABLE=1 cmake --build build --target MidiWinMMShortMessageTest -j4      # BUILD14_EXIT=0 (build-14-red.log)
cd build/tests && ctest -R '^MidiWinMMShortMessageTest$' --output-on-failure     # TEST14_EXIT=8  (test-14-red.log)
#   FAIL! sysExIsRefusedInsteadOfSentAsATruncatedStart(): drainForTesting() Actual 1, Expected 0
#   Totals: 14 passed, 1 failed, 0 skipped
git apply <logs>/fix.patch                                                       # FORWARD_APPLY_EXIT=0
CCACHE_DISABLE=1 cmake --build build --target MidiWinMMShortMessageTest -j4      # BUILD15_EXIT=0 (build-15-green.log)
cd build/tests && ctest -R '^MidiWinMMShortMessageTest$' --output-on-failure     # TEST15_EXIT=0  (test-15-green.log)
git status --porcelain                                                           # empty (status-after-cycle.txt)
(the nine codes above are the lines of redgreen-2-summary.txt)

An earlier 4b cycle ran the same steps with a patch taken before the last comment-only header edit
(build-8-red.log `BUILD8_EXIT=0` / test-8-red.log `TEST8_EXIT=8`, build-9-green.log
`BUILD9_EXIT=0` / test-9-green.log `TEST9_EXIT=0`, redgreen-summary.txt). Its patch no longer
reverse-applies to the committed tree, so the cycle above - against the commit itself - is the one
quoted as proof.

# final tree: build what includes the headers, then the test family
CCACHE_DISABLE=1 cmake --build build --target MidiWinMMShortMessageTest zene -j4 # BUILD12_EXIT=0 (build-12-final.log)
cd build/tests && ctest -R '^MidiWinMMShortMessageTest$' --output-on-failure     # TEST12_EXIT=0  (test-12-final.log)
./build/tests/MidiWinMMShortMessageTest                                          # RUN13_EXIT=0   (test-13-final-slots.log, 15 passed)
CCACHE_DISABLE=1 cmake --build build --target zene -j4                           # EXIT 0  (build-10-zene.log)

# neighbouring expectations that touch the same header still hold
for p in tests/mutations/new-p9-276/*.patch; do git apply --check "$p"; done     # OK for all seven patches
cd build/tests && ctest -R '^(MidiInputSupportDoc|MidiClockDocsGate|DocFiguresGate)$' --output-on-failure
                                                                                 # EXIT 0 (test-11-docgates.log, 3/3)
# gates
FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 \
  /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>    # FEATURE_CHECK_EXIT=0 (gate-1-feature-check.log)
```

`gate-1-feature-check.log` prints `PASS` on fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in
your files") and file-length ("no new item in your files"), then `RESULT: PASS`.

## Self-check

Answers to every ASK item of `submit_check.py`.

1. **The regression test fails with the product change reverted and passes with it.**
   Against the committed product code: reverted `REVERSE_APPLY_EXIT=0`, `BUILD14_EXIT=0`,
   `TEST14_EXIT=8` - `FAIL! sysExIsRefusedInsteadOfSentAsATruncatedStart() ... drainForTesting():
   Actual 1, Expected 0` (`test-14-red.log`, 14 passed / 1 failed); restored
   `FORWARD_APPLY_EXIT=0`, `BUILD15_EXIT=0`, `TEST15_EXIT=0` (`test-15-green.log`). The RED build
   succeeded, so the failure is a QCOMPARE failure, not a compile error - the test compiles against
   the unfixed product. The earlier cycle on the pre-final patch gave the same pair
   (`BUILD8_EXIT=0`/`TEST8_EXIT=8`, `BUILD9_EXIT=0`/`TEST9_EXIT=0`).
2. **The test is deterministic.** No clock, no sleep, no thread join in the new slot: it drives
   `MidiWinMMOutput( sink, /*threaded=*/false )`, the class's documented test pump, and calls
   `drainForTesting()` explicitly, with a `RecordingSink` that appends to a vector. The values are
   injected (the SysEx payload bytes and length are literals, the words are literals), and the only
   concurrency in the file is the unchanged `workerSendsOffTheSubmittingThread` /
   `clearDevicesWaitsForInFlightSink` pair, which use semaphores, not timeouts.
3. **The fix is at the cause and complete.** Callers: `winmmShortMessage` has exactly one product
   caller (`src/core/midi/MidiWinMM.cpp:65`), and its output has exactly one route to the driver
   (`MidiWinMMOutput::processOutEvent` -> the queue -> `WinMMSink::send`). Siblings checked:
   `MidiWinMM::processOutEventAt` is not overridden, so the base forwards to `processOutEvent`
   (`include/MidiClient.h:62-66`); the off-audio producer `MidiClient::sendFromNonAudioThread` ->
   `processNonAudioOutEvent` -> `processOutEvent` (`src/core/midi/MidiClient.cpp:50-65`) reaches the
   same guard; `MidiClientRaw` is a different client family and is not touched. The wider type: the
   packed word is `std::uint32_t` end to end (`Command::message`), so nothing widens or narrows it.
   The packer fix makes every `MidiSysEx` event pack to `0xF0`, so no channel field can bypass the
   refusal (asserted in the slot).
4. **No collateral damage.** Nothing in the tree emits `MidiSysEx`/`MidiEOX` on an output port
   (grep evidence above), so no session, project file or save format changes: no model, no
   serialisation, no control command, no snapshot; `commands_snapshot.json` is not in the diff. The
   check is narrow - only the two SysEx delimiters - and the slot asserts that a note-on, a pitch
   bend, the clock byte `0xF8` and a control change still reach the device with their exact words,
   so it does not reject other callers. Reconfiguration, exhaustion, teardown and the
   allocation-free property keep their own slots, which pass. The two pre-existing slots that used
   bare ids as words now use note-on-tagged ids; their assertions are unchanged. All seven
   `tests/mutations/new-p9-276/*.patch` still apply to the changed header.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and the code
   that proves the defect at the base is cited above (`src/core/midi/MidiWinMM.cpp:63-72`,
   `include/MidiWinMMShortMessage.h:40-50`, `include/MidiWinMM.h:149-157`).

Realtime: the new branch runs in `MidiWinMMOutput::processOutEvent` on the audio thread and is one
`std::uint32_t &` test plus one relaxed `fetch_add` - no allocation, free, lock, wait, log or Qt
call. Undo: no model, no journal entry, no command; one honest step is untouched.

## Other findings

- The packer still produces a word for a `MidiSysEx` event; the refusal happens downstream at the
  queue. That is deliberate (one choke point, tested layer), but a future caller that bypasses
  `MidiWinMMOutput` and calls `midiOutShortMsg` with `winmmShortMessage( sysExEvent )` would send
  the malformed word again. The real long-term fix is the `midiOutLongMsg`/`MIDIHDR` path, which
  needs a Windows build to verify - not available on this machine, so it is not attempted here.
- Pre-existing, not touched: `MidiClientRaw::processOutEvent`'s `default:` branch emits a `qWarning`
  from the audio path for an event it cannot encode (`src/core/midi/MidiClient.cpp`), which the
  realtime rule would not allow in new code.
- Pre-existing, not run: `tests/mutations/new-p9-276/run-mutations.py` (eight builds on a shared
  box). Its seven patches were verified to apply to the changed header, and its slot lists do not
  include the new slot.
