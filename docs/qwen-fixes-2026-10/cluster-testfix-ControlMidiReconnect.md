FIXED

# cluster testfix-ControlMidiReconnect — delivery readings raced the receive thread; now latched on stamped content, no deadline

## Verdict: REAL (a defect in the test), fixed at the cause (round 2)

Round 1 poll­ed the capture *count* against an 8 s deadline and fenced
the negative controls by count. The reviewer sent that back, correctly,
on two points, both now fixed:

1. A deadline is still a race: under sufficient load a healthy delivery
   arrives after 8 s and fails.
2. A count fence is ambiguous: a forbidden burst of `BURST` events
   reaches the fence's count target entirely by itself, before any
   fence event is captured, so the deliberate-delivery assertions were
   no longer established (reproduced below: both staged cases returned
   **no problems** on the round-1 code).

The cause, unchanged from round 1: the probe's `done` means only that
`snd_seq_drain_output` handed the notes to the kernel
(`tests/midi_reconnect_probe.py` send path), while the engine captures
them on `MidiAlsaSeq::run()`, an IdlePriority QThread
(`src/core/midi/MidiAlsaSeq.cpp:223`, capture `:1010-1014`). The product
is correct — capture is asynchronous by design
(`include/RetroMidiCapture.h:48-57`). No product file changed.

## The fix: a content latch with no deadline (test files only)

Every burst now carries its own **velocity stamp** (101–106, defined
`tests/midi_reconnect_flows.py:40-51`): bound, bystander, fence,
reattached, disarmed, rearmed. The probe answers `go:<n>:<velocity>`
(`tests/control-midi-reconnect.py:119`, `tests/midi_reconnect_probe.py`
`send_notes(count, velocity)` / `serve` parse; legacy `go:<n>` defaults
to velocity 100).

`await_stamp(session, track, velocity, count, before)`
(`tests/midi_reconnect_flows.py:136`) is the synchronisation seam:

- it waits until the **fence stamp's full burst is present in the
  captured window's contents**, read through the retro proof's own
  path — `midi.retro_capture_to_clip` + `roll.get_state`
  (`stamped_notes`, `:111`; unmatched note-ons are written as notes,
  `include/RetroMidiClipWriter.h:48-51`). The count poll inside is only
  a wake-up hint; reaching it proves nothing, so on an incomplete
  stamp the target rises by one and the content is re-read.
- presence of the fence stamp proves the receive thread processed
  everything queued ahead of it (sequencer queue order on the one
  receive thread), so a forbidden burst sent before the fence is
  already in that same snapshot, countable by its own stamp.
- there is **no deadline in the test logic**: termination is the
  condition itself. A burst that never arrives hangs until the ctest
  `TIMEOUT 600` — the harness's hang guard, not an assertion a
  healthy-but-slow delivery can fail. (The pre-existing
  `wait_for_binding`/`wait_for_port` polls for main-thread
  poll/reconcile state are unchanged from the original test.)

The three delivery readings use it (`:318` bound, `:463` reattached,
`:554` rearmed-after-disarmed), each asserting exactly `BURST` notes
with its stamp — the original assertion, preserved. The negative
controls now assert by stamp in the fence snapshot: bystander stamp
102 must count 0 after fence stamp 103 completes (`:337-344`), and
disarmed stamp 105 must count 0 after rearmed stamp 106 completes,
with the kernel-table asserts retained in both directions. Round 1's
poll witnesses replacing the two `sleep(2.0)`s (address-holder
appearance in `check_loss`, disappearance in `check_mode_switch`) are
kept; they witness main-thread polls and were not part of the send-back.

`tests/midi_reconnect_flows_test.py` (registered `MidiReconnectFlowsTest`)
models the delayed receive thread by observation count, not time, and
now includes the reviewer's staged cases: forbidden events captured
while the fence is still pending (delay 5), on both the delivery path
and the disarmed/rearmed path, a 25-observation delay proving no
deadline, and a probe-parse case for the stamp protocol.

## Honest limit of this session's evidence

This sandbox has no `/dev/snd/seq`, so the real `ControlMidiReconnect`
proof exits 77 *Skipped* here (its declared contract) before and after;
the end-to-end pass rests on the train's run of the same ctest. Proven
here: the latched reading logic (red/green below), the probe stamp
parse, and the unchanged C++ engine half (`MidiReconnectTest`,
`ControlMidiReconnectSharedTest`).

## Test matrix

| Path | Covered by | State |
| --- | --- | --- |
| normal: delayed capture through binding, fence, reattached, rearmed | `MidiReconnectFlowsTest` delayed/immediate/mode-clean cases; real checks `:318/:337/:463/:554` | PASS |
| failure (flake): delivery slower than any fixed deadline | 25-observation delay case (no deadline exists to expire) | PASS |
| failure (weakened fence): forbidden burst captured, fence pending | staged cases, both paths | PASS with fix; **no problems on round-1 code** (RED below) |
| exhaustion: burst never arrives | latch hangs to ctest TIMEOUT (600 s, unchanged registration); pre-existing binding/port waits unchanged | by construction; real proof Skipped here (77) |
| reconfiguration: mode off/on, holder poll witnesses | real `check_loss`/`check_mode_switch`; scripted mode cases in unit test | PASS (unit); real proof Skipped here |
| audio thread: no product code touched | `git diff -- src include plugins` (round 1; this round touches only `tests/`) | empty |
| supported platforms: pure Python test-tree change | py_compile EXIT 0 | `test-2-pycompile.log` |

## Commands and EXIT codes (logs `.../testfix-ControlMidiReconnect.r2/logs/`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| GREEN unit, first run | `python3 tests/midi_reconnect_flows_test.py` | 0 | test-1-green-unit.log |
| syntax | `python3 -m py_compile tests/midi_reconnect_flows.py tests/midi_reconnect_flows_test.py tests/control-midi-reconnect.py tests/midi_reconnect_probe.py` | 0 | test-2-pycompile.log |
| RED vs round-1 code (staged cases return `[]` problems) | `git apply -R logs/fix.patch && python3 tests/midi_reconnect_flows_test.py` | 1 | test-4-red-unit-clean.log |
| GREEN ctest | `git apply logs/fix.patch && ctest -R '^MidiReconnectFlowsTest$'` (from `build/tests`) | 0 | test-5-green-ctest.log |
| build family | `cmake --build build --target MidiReconnectTest ControlMidiReconnectSharedTest zene -j4` | 0 | build-1.log |
| family | `ctest -R '^(MidiReconnectFlowsTest\|ControlMidiReconnect\|MidiReconnectTest\|ControlMidiReconnectSharedTest)$' --output-on-failure` | 0 (real proof Skipped) | test-6-family.log |
| 4b RED (final text) | `git apply -R logs/fix.patch && ctest -R '^MidiReconnectFlowsTest$' --output-on-failure` | **8** | test-8-4b-red-final.log |
| 4b GREEN (final text) | `git apply logs/fix.patch && ctest -R '^(MidiReconnectFlowsTest\|MidiReconnectTest\|ControlMidiReconnectSharedTest)$' --output-on-failure` | 0 | test-9-4b-green-final.log |
| repeat | `ctest -R '^MidiReconnectFlowsTest$' --repeat until-fail:3` | 0 | test-10-repeat3.log |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 PASS | gate-1-feature-check.log |

`logs/fix.patch` is the diff of the fix files (`midi_reconnect_flows.py`,
`control-midi-reconnect.py`, `midi_reconnect_probe.py`) between the
round-1 commit and this one; the regression test file is present in
both states (test-only fix, so the product diff is empty as in round 1).

## Self-check

1. **Regression FAILS reverted / PASSES applied.** `git apply -R
   logs/fix.patch` (EXIT 0, `apply-reverse-final.log`); `ctest -R
   '^MidiReconnectFlowsTest$'` EXIT **8** (`test-8-4b-red-final.log`:
   both staged forbidden cases return `[]`, and the round-1 probe
   raises `ValueError` on a stamped burst); `git apply
   logs/fix.patch` (EXIT 0, `apply-forward-final.log`); same family
   EXIT **0** (`test-9-4b-green-final.log`).
2. **Deterministic, no deadline.** The seam is `await_stamp`
   (`tests/midi_reconnect_flows.py:136`): termination is the fence
   stamp's presence in the captured window — a content condition
   proved by the product's own snapshot path — not time. No
   `time.time()` deadline remains in the delivery path; the only
   sleeps are 0.1 s poll intervals (outcome-independent). The unit
   fake injects delay as observation counts (incl. the reviewer's
   staged forbidden-before-fence case, both paths).
3. **At the cause, complete.** Cause was reading capture before the
   IdlePriority receive thread could run, then (round 1) substituting
   a count+deadline. All four delivery readings now latch on stamped
   content (`:318`, `:337`, `:463`, `:554`); every `burst()` caller
   passes a stamp; the probe protocol is backward-compatible
   (legacy `go:<n>` → velocity 100, unit-tested). Kernel-table
   asserts retained both directions.
4. **No collateral damage.** Only `tests/` files changed this round;
   no product behaviour, saved data, command or schema changes (the
   probe burst-file protocol is internal to this test pair). Original
   assertions preserved at full strength: exactly `BURST` stamped
   events per positive check, forbidden stamps must count exactly 0
   *after* the fence stamp completes — strictly stronger than round 1.
5. **Not ALREADY-FIXED/FALSE-POSITIVE.** REAL defect in the test:
   receive thread `MidiAlsaSeq.cpp:223/:1010-1014`, probe handoff-only
   `done`, red evidence in (1) reproducing the reviewer's staging.
6. **Gates.** `feature_check.py` EXIT 0 all PASS
   (`gate-1-feature-check.log`); new functions CCN ≤ 10.

## Other findings (not fixed here)

1. The real `ControlMidiReconnect` still cannot run in this sandbox
   (no `/dev/snd/seq`); the train remains its only end-to-end measure.
2. `stamped_notes` creates/deletes a scratch clip per content read;
   reads are count-gated so this is normally one or two per burst,
   but a heavily loaded train could create more. Harmless to the
   assertions (clips are deleted; undo focus is later commands), noted
   for whoever next touches this proof.
