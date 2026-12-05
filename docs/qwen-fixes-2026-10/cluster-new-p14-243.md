FIXED

# Cluster new-p14-243: MIDI sources with the same port number closed each other's notes

**Verdict: FIXED** (the finding is REAL; the verdict word is repeated here for readers who start below the first line).

## The defect, as it was on this branch

The retrospective-capture snapshot stored an ALSA **port** and nothing else. An ALSA source is a
(client, port) address and ports are numbered *per client* — every client may open port 0 — so the
note matcher could not tell two clients apart when both played the same channel and key.

| Location (before the fix) | Evidence |
| --- | --- |
| `include/RetroMidiRing.h:60` | `std::uint16_t source;  //!< ALSA source port; 0 for the raw clients` — the only source field in the 16-byte slot. |
| `/usr/include/alsa/seq_event.h` | `typedef struct snd_seq_addr { unsigned char client; unsigned char port; } snd_seq_addr_t;` — an address is a pair; the client is the namespace the port number lives in. |
| `src/core/midi/MidiAlsaSeq.cpp:1012-1013` | `m_retroCapture.capture( retroCaptureEvent( ev, source ), ev->time.tick, ev->source.port );` — `ev->source.client` was available and dropped. |
| `src/core/RetroMidiClipWriter.cpp:84-94` | `matchOpenNote()` matched on `open[j].source == release.source` (a port), `channel` and `key` only. |
| `src/core/midi/MidiClient.cpp:322` | every raw client captured with the default source `0`. |

Reproduced in `tests/src/core/RetroMidiCaptureCommandsTest.cpp::twoClientsOnTheSamePortDoNotCrossMatch`:
two clients (20 and 24), both on port 0, both playing channel 0 key 60, releases in reverse order. With
the port-only key the matcher measured three notes of **20, 20 and 15 ticks**. The correct notes are
**40, 10 and 5**. No release was left unmatched in this window: one merged port still pairs every
release with *some* open note by FIFO, so the damage is in the note lengths and the note boundaries,
not in the counters (the finding's "later release is counted as unmatched" did not reproduce; the
counter assertions in the test are invariants that hold in both worlds and are documented as such).

## The fix

`include/RetroMidiRing.h` gains the source identity the slot needs, still in 16 bytes
(`static_assert(sizeof(RetroMidiEvent) == 16)` unchanged; the old `reserved` half-word is now the
client id):

```cpp
enum class RetroMidiBackend : std::uint8_t { Raw = 0, AlsaSequencer = 1 };
struct RetroMidiSource { RetroMidiBackend backend; std::uint16_t client; std::uint16_t port;
                         bool operator==(const RetroMidiSource&) const noexcept = default; };
struct RetroMidiEvent { tick_t tick; RetroMidiSource source; /* type..flags, pad */ };
```

The identity is carried and compared as one value, at the cause and at every caller:

| File | Change |
| --- | --- |
| `include/RetroMidiRing.h` | `RetroMidiBackend`, `RetroMidiSource`; `RetroMidiEvent::source` is that struct; slot stays 16 bytes. |
| `include/RetroMidiCapture.h`, `src/core/RetroMidiCapture.cpp` | `capture(..., RetroMidiSource source = {})`; the element stores it whole. The default is the raw clients' identity (backend `Raw`, client 0, port 0). |
| `src/core/midi/MidiAlsaSeq.cpp` | stamps `ev->time.tick` with `{AlsaSequencer, ev->source.client, ev->source.port}`. |
| `src/core/midi/MidiClient.cpp` | raw path unchanged in behaviour; the comment now records that its identity is the default one, which no sequencer address can equal. |
| `src/core/RetroMidiClipWriter.cpp` | `OpenNote::source` is a `RetroMidiSource`; `matchOpenNote()` compares the whole identity, so the key is (backend, client, port, channel, key). |
| `docs/MIDI-RETRO-CAPTURE.md` | §1 and the §3.1 element snippet describe the identity instead of "a port, or 0 for raw clients". |
| `tests/upstream-modifications.txt` | one ledger line per inherited file touched (both were already registered). |

Realtime: nothing new allocates, locks, waits or logs on the MIDI or audio thread. `capture()` is
unchanged apart from assigning a 6-byte POD; `push()` and the ring are untouched; `RetroMidiSource` is
trivially copyable and the slot is still 16 bytes. Undo and commands: no command changed, no control
command was added, no transaction is involved (the capture is mode state, not project state).

## Tests

- `tests/src/core/RetroMidiCaptureCommandsTest.cpp` — new `twoClientsOnTheSamePortDoNotCrossMatch()`
  (the regression) with helper `verifyTwoClientsNotes()`, plus `fromSource()`; the existing
  `twoPortsSameKeyDoNotCrossMatch()`, single-source, FIFO, window-edge and release-without-on cases
  are unchanged and still pass. Its `tagSource()` helper writes the identity through whichever shape
  the snapshot has, so the same test source builds against the reverted product and *fails there on
  its assertions* rather than on a compile error (proved below).
- `tests/src/core/MidiRetroCaptureTest.cpp` — new `Mapping_CarriesTheFullSourceIdentity()` (identity
  carried whole; same port, different client are different; the default is the raw identity); the
  existing mapping/arming/allocation tests now pass a source and still assert the port survives.
- `tests/src/core/RetroMidiRingTest.cpp` — the copy test tags the whole identity, so a copy that loses
  the client or backend cannot compare equal; `Element_IsSixteenBytes()` still pins 16 bytes.

## Commands and results

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-243.r1/logs`. Every row below is a run from
this session; the exit code is the one appended to its log.

| Stage | Command | Exit |
| --- | --- | ---: |
| RED, first attempt | `cmake --build build --target RetroMidiCaptureCommandsTest -j4 > .../logs/build-1-red.log 2>&1` | 2 |
| RED build | `cmake --build build --target RetroMidiCaptureCommandsTest -j4 > .../logs/build-2-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R RetroMidiCaptureCommandsTest --output-on-failure > .../logs/test-1-red.log 2>&1` | 8 |
| GREEN build | `cmake --build build --target zene RetroMidiCaptureCommandsTest RetroMidiRingTest MidiRetroCaptureTest MidiAlsaRawShutdownTest MidiClockTest -j4 > .../logs/build-3-green.log 2>&1` | 0 |
| GREEN family run (3 clock tests not yet built) | `ctest -R 'RetroMidi\|MidiRetro\|MidiAlsaRawShutdown\|MidiClock' --output-on-failure > .../logs/test-2-green.log 2>&1` | 8 |
| Build the three missing family targets | `cmake --build build --target MidiClockCaptureOutputTest MidiClockSourceTest MidiClockMenuTest -j4 > .../logs/build-4-family.log 2>&1` | 0 |
| GREEN family run, 10/10 | same ctest as above `> .../logs/test-3-green.log 2>&1` | 0 |
| 4b: save production patch | `git diff -- include/RetroMidiRing.h include/RetroMidiCapture.h src/core/RetroMidiCapture.cpp src/core/RetroMidiClipWriter.cpp src/core/midi/MidiAlsaSeq.cpp src/core/midi/MidiClient.cpp > .../logs/fix.patch` | 0 |
| 4b: revert it | `git apply -R .../logs/fix.patch` | 0 |
| 4b: rebuild without the fix | `cmake --build build --target RetroMidiCaptureCommandsTest -j4 > .../logs/build-5-reverted.log 2>&1` | 0 |
| 4b: run without the fix | `ctest -R RetroMidiCaptureCommandsTest --output-on-failure > .../logs/test-4-reverted.log 2>&1` | 8 |
| 4b: restore it | `git apply .../logs/fix.patch` | 0 |
| 4b: rebuild with it | `cmake --build build --target zene RetroMidiCaptureCommandsTest RetroMidiRingTest MidiRetroCaptureTest -j4 > .../logs/build-6-restored.log 2>&1` | 0 |
| 4b: run with it | `ctest -R RetroMidiCaptureCommandsTest --output-on-failure > .../logs/test-5-restored.log 2>&1` | 0 |
| Final family run, 10/10 | `ctest -R 'RetroMidi\|MidiRetro\|MidiAlsaRawShutdown\|MidiClock' --output-on-failure > .../logs/test-6-family-final.log 2>&1` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-243 > .../logs/gates-1.log 2>&1` | 0 |
| Gates, re-run on the committed tree | same command `> .../logs/gates-2-final.log 2>&1` | 0 |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-243 > .../logs/submit-1.log 2>&1` | 0 |

The first RED build failed in the test file, not in the product: moc rejected the template helper
inside the QObject (`Template function as signal or slot`); the helper moved to file scope, and the
second build was clean. The RED run before any product change and the run with the product patch
reverted both report the same assertion:

```
FAIL!  : RetroMidiCaptureCommandsTest::twoClientsOnTheSamePortDoNotCrossMatch() Compared values are not the same
   Actual   (notes[0].length): 20
   Expected (40)             : 40
   Loc: [../../tests/src/core/RetroMidiCaptureCommandsTest.cpp(323)]
```

Gate table (`.../logs/gates-1.log`): fork-sources, all-sources-reproduce, no-upstream-regression,
check-namespace, no-tautology, doc-figures, complexity ("no new item in your files"), file-length
("no new item in your files") — **RESULT: PASS**, exit 0. Re-run after the commit over the 12 changed
files (`gates-2-final.log`): same table, **RESULT: PASS**, exit 0. The completion check
(`submit-1.log`) reports every item PASS and **RESULT: PASS - submit**, exit 0; its five ASK items are
answered in the Self-check section below.

## Files committed

- `docs/MIDI-RETRO-CAPTURE.md`
- `docs/qwen-fixes-2026-10/cluster-new-p14-243.md`
- `include/RetroMidiCapture.h`
- `include/RetroMidiRing.h`
- `src/core/RetroMidiCapture.cpp`
- `src/core/RetroMidiClipWriter.cpp`
- `src/core/midi/MidiAlsaSeq.cpp`
- `src/core/midi/MidiClient.cpp`
- `tests/src/core/MidiRetroCaptureTest.cpp`
- `tests/src/core/RetroMidiCaptureCommandsTest.cpp`
- `tests/src/core/RetroMidiRingTest.cpp`
- `tests/upstream-modifications.txt`

## Self-check

- **The regression test fails with the product change reverted and passes with it.** Reverted:
  `test-4-reverted.log`, exit 8, `notes[0].length` 20 vs 40. Restored: `test-5-restored.log`, exit 0,
  1/1 passed. Both builds in between exited 0, so the failure is the assertion, not a compile error.
- **The test is deterministic.** It injects everything: the window is a fixed six-element array of
  `RetroMidiEvent`s with explicit ticks (0/10/20/25/30/40), the two source identities are literals
  (client 20 and 24, port 0), and `writeWindowToClip` is called directly on a clip created through
  `clip.add`. No sleeps, no clock, no threads, no audio device, no ALSA sequencer needed.
- **The fix is at the cause and complete.** Every caller of `capture()` was checked: the ALSA
  sequencer (`MidiAlsaSeq.cpp:1012`, now passes the client) and the raw path (`MidiClient.cpp:322`,
  which has no address and keeps the documented default). Every reader of the field was checked:
  `matchOpenNote()` (the only matcher), `closeOpenNotes()` (reads key/velocity only) and the command
  surface (`ControlCommandsMidi.cpp` reads ticks, never the source), so no wire format changed. The
  sibling test that pinned the old key (`twoPortsSameKeyDoNotCrossMatch`) is unchanged and passes; the
  ring, capture-mapping and raw-client-shutdown tests all pass.
- **No collateral damage.** Nothing is saved: the ring is runtime state, not project state (the class
  comment and `RetroMidiCaptureSettings.cpp` document that), so no project or saved data changes
  format. The slot is still 16 bytes, so the capacity budget and the 128 KiB per client are unchanged.
  No limit or rejection was added.
- **ALREADY-FIXED / FALSE-POSITIVE is not the verdict**, so there is no code reference to argue: the
  defect was reproduced in a failing test on this branch before the product change.

## Other findings

- `src/core/midi/MidiAlsaSeq.cpp:995-999` resolves the *source* for `MidiPort` routing the same
  port-only way (`it.value()[1] == ev->source.port || it.value()[0] == ev->source.port`), so the
  `MidiEvent` handed to ports carries a source address chosen by port number. That affects routing
  and clock filtering, not note matching, so it is outside this cluster and was not changed.
- `tests/src/core/RetroMidiRingTest.cpp` and `include/RetroMidiRing.h` are both registered in
  `tests/upstream-modifications.txt` and `tests/fork-sources.txt`. Pre-existing, gates pass; not
  touched.
