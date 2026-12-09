FIXED

# cluster testfix-ControlMidiReconnect — the delivery readings raced the MIDI receive thread

## Verdict: REAL (a defect in the test), fixed at the cause

`ControlMidiReconnect` (ctest #1011, `tests/control-midi-reconnect.py` +
`tests/midi_reconnect_flows.py`) plays four note-ons from an external
ALSA-sequencer probe, waits for the probe's burst file to say `done`, and
then reads `midi.retro_capture_status` once, immediately. That reading
races the engine:

- the probe's `done` means only that `snd_seq_event_output` +
  `snd_seq_drain_output` handed the notes to the kernel
  (`tests/midi_reconnect_probe.py:137-142` sends, `:164-168` writes `done`);
- the engine captures those notes on `MidiAlsaSeq::run()`, its own
  `QThread` started at `QThread::IdlePriority`
  (`src/core/midi/MidiAlsaSeq.cpp:223`), which polls the sequencer
  (`:908`), reads each event (`:949-952`) and only then captures it
  (`:1010-1014`);
- so under train load — the idle-priority thread not yet scheduled when
  the single post-burst reading was taken — a healthy delivery read as
  `+0`. Every other reading in the same flows already waits boundedly
  for its condition (`wait_for_binding`/`wait_for_port`, POLL/SHORT);
  the four delivery readings were the exception. The sibling proof
  `tests/control-retro-capture.py:253-260` (`wait_buffered`) already
  polls the same counter for exactly this reason.

The product is correct: capture is asynchronous by design
(`include/RetroMidiCapture.h:48-57`). The test was wrong, in four
places, plus two fixed `sleep(2.0)`s that only hoped a later port-list
poll had run. No product file changed.

## The fix (test files only)

`tests/midi_reconnect_flows.py`:

- `wait_for_captured(session, target, seconds)` (`:97`) — bounded poll
  of the capture count, mirroring `wait_for_binding` and the retro
  proof's `wait_buffered`; used at `:265` (initial delivery), `:408`
  (delivery after re-attach) and `:496` (re-armed delivery). The bound
  is the existing `POLL = 8.0` — no timeout was widened.
- The negative control in `check_delivery` (`:283`) is a *fence*: the
  unbound client's burst is followed by a bound burst, and the count is
  waited on until the fence has been captured. The receive thread
  captures in queue order, so an event the unbound client wrongly
  delivered (queued ahead of the fence) is already counted. Added to
  it: a kernel-table assert (`require_kernel_subscription`, `:157`)
  that the engine is not subscribed to the unbound client.
- `check_mode_switch`: the disarmed verdict is likewise deferred to
  the re-armed fence burst (`:496`), with kernel-table asserts in both
  directions (`:469` disarmed absence, `:491` re-armed presence) —
  subscriptions are created synchronously by `reconcile` on the main
  thread (`src/core/midi/MidiReconnect.cpp:242-251`), so those readings
  need no waiting.
- Both `time.sleep(2.0)`s are gone. `check_loss` now starts the address
  holder only after the loss was observed and waits for its port to be
  listed (`:329-337`): the listing is itself a later
  `updatePortList` poll (1 s timer, `MidiAlsaSeq.cpp:209-212`), and
  reconcile runs in that same pass (`:1190-1192`) on the thread that
  answers the commands, so the post-loss pass is witnessed, not hoped
  for. The holder still occupies the freed address before the recreated
  controller starts. `check_mode_switch` witnesses its post-appearance
  poll the same way, by the holder's disappearance
  (`witness_poll_by_holder_disappearance`, `:170`, called `:453`).

`tests/control-midi-reconnect.py`: `hold()` now returns the started
holder (or `None`), because the flows read `holder.full_name`, which
only a successful start sets (`:298-306`).

`tests/midi_reconnect_flows_test.py` (new, registered as
`MidiReconnectFlowsTest` in `tests/CMakeLists.txt`, listed in
`tests/fork-sources.txt`): the deterministic regression test. Its fake
session advances the captured count only after a fixed number of
status reads since a burst — the delayed receive thread modelled by
read count, with no sequencer, binary or wall-clock dependence on the
outcome. Cases: delayed delivery passes (fails on the old immediate
reads), immediate delivery passes, an unbound client that delivered is
caught by the fence, and a burst that never arrives fails within the
bound (`flows.POLL` temporarily set to 0.5 s in that one case).

## Honest limit of this session's evidence

This sandbox has no `/dev/snd/seq` (`ls /dev/snd` → No such file or
directory; creating the node in a user namespace failed with
`mknod: Operation not permitted`, `test-7-unshare-alsa.log`), so the
real `ControlMidiReconnect` proof cannot measure anything here: it
exits 77 *Skipped* (by its own declared contract) before and after the
fix (`test-11-real-after-fix.log`, `test-12-real-ctest-after-fix.log`).
The end-to-end pass therefore rests on the train's run of the same
ctest; what is proven here is the reading logic the flake lived in,
plus the unchanged C++ engine half (`MidiReconnectTest`,
`ControlMidiReconnectSharedTest`, both green below). Substitutions at
exactly the fence threshold are still theoretically possible in a
count-only channel; the kernel-table asserts close the subscription
side of that, and the fence closes the delivery side in queue order.

## Test matrix (procedure step 3)

| Path | Covered by | State |
| --- | --- | --- |
| normal: delayed capture arrives through the binding, then through the restored subscription | `MidiReconnectFlowsTest::delayed_delivery_passes`; real `check_delivery`/`check_delivery_again` | PASS (`test-15-4b-green-family-final.log`); real proof Skipped here (no sequencer device) |
| failure: immediate reading of a delayed delivery (the train flake) | same case with the fix reversed | RED EXIT 8 (`test-14-4b-red-final.log`) |
| failure: unbound client delivering; silent binding | `erroneous_bystander_is_caught`, `silent_binding_fails_within_the_bound` | PASS |
| exhaustion: count never reaches target | `wait_for_captured` deadline return; silent-binding case | PASS, bounded (0.5 s injected bound in the unit case) |
| reconfiguration: mode off/on, address holder as poll witness | real `check_loss`/`check_mode_switch` (main-thread poll + reconcile, `MidiAlsaSeq.cpp:1178-1192`) | Skipped here (77); logic unchanged in shape, sleeps replaced by witnesses |
| audio thread: no product code touched | `git diff -- src include plugins` | 0 bytes (`product-diff.patch`) |
| supported platforms: pure Python in the test tree, no new API | py_compile + ctest registration | EXIT 0 (`test-5-pycompile.log`) |

## Commands and EXIT codes (logs in `.../testfix-ControlMidiReconnect.r1/logs/`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| baseline, real test alone | `cd build/tests && ctest -R '^ControlMidiReconnect$' --output-on-failure` | 0 (Skipped: no `/dev/snd/seq`) | test-1-baseline-alone.log |
| baseline, manual | `QT_QPA_PLATFORM=offscreen python3 tests/control-midi-reconnect.py build/zene` | 77 | test-2-manual-baseline.log |
| RED: unit test written, flows untouched | `python3 tests/midi_reconnect_flows_test.py` | 1 | test-3-red-unit.log |
| GREEN: flows + entry fixed | `python3 tests/midi_reconnect_flows_test.py` | 0 | test-4-green-unit.log |
| syntax | `python3 -m py_compile tests/midi_reconnect_flows.py tests/midi_reconnect_flows_test.py tests/control-midi-reconnect.py` | 0 | test-5-pycompile.log |
| build family | `cmake --build build --target MidiReconnectTest ControlMidiReconnectSharedTest zene -j4` | 0 | build-1.log |
| family | `ctest -R '^(MidiReconnectFlowsTest\|ControlMidiReconnect\|MidiReconnectTest\|ControlMidiReconnectSharedTest)$' --output-on-failure` (from `build/tests`) | 0 (1 Skipped) | test-6-family-green.log |
| repeat | `ctest -R '^MidiReconnectFlowsTest$' --repeat until-fail:5` | 0 | test-10-repeat5.log |
| 4b reverse | `git diff -- tests/midi_reconnect_flows.py tests/control-midi-reconnect.py > logs/fix.patch && git apply -R logs/fix.patch` | 0 | apply-reverse-final.log |
| 4b RED | `ctest -R '^MidiReconnectFlowsTest$' --output-on-failure` | **8** | test-14-4b-red-final.log |
| 4b forward | `git apply logs/fix.patch` | 0 | apply-forward-final.log |
| 4b GREEN + family | `ctest -R '^(MidiReconnectFlowsTest\|MidiReconnectTest\|ControlMidiReconnectSharedTest)$' --output-on-failure` | 0 | test-15-4b-green-family-final.log |
| gates (1st) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 (complexity: `check_mode_switch` CCN 12) | gate-1-feature-check.log |
| gates (2nd, after extracting helpers) | same | 0 PASS | gate-2-feature-check.log |
| product diff | `git diff -- src include plugins` | 0 (0 bytes) | product-diff.patch |

An earlier identical 4b cycle on the pre-helper text ran first
(`test-8-4b-red.log` EXIT 8, `test-9-4b-green.log` EXIT 0); the cycle
recorded above is on the final text. The procedure's product patch is
empty by construction (test-only fix), so `logs/fix.patch` is the
test-side fix diff (flows + entry), with the regression test present
in both states.

## Self-check

1. **The regression test FAILS with the change reverted and PASSES
   with it.** `git apply -R logs/fix.patch` (EXIT 0,
   `apply-reverse-final.log`) restores the immediate reads;
   `ctest -R '^MidiReconnectFlowsTest$'` EXIT **8**
   (`test-14-4b-red-final.log`: "the engine received 0 of the 4 events
   the BOUND client played"); `git apply logs/fix.patch` (EXIT 0,
   `apply-forward-final.log`); same ctest EXIT **0**
   (`test-15-4b-green-family-final.log`).
2. **Deterministic: no wall-clock timing, sleeps or races.** The seam
   is the fake session in `tests/midi_reconnect_flows_test.py`: the
   captured count advances after a fixed *number of status reads*,
   so scheduling delay is injected as a latch, not measured. The real
   proof replaces instant reads with bounded condition polls (the
   existing `POLL`/`SHORT` bounds, unchanged) and both fixed sleeps
   with port-list poll witnesses (holder appearance/disappearance);
   `--repeat until-fail:5` passes 5/5 (`test-10-repeat5.log`).
3. **At the cause and complete.** Cause: four readings taken the
   instant the probe answered, before the `IdlePriority` receive
   thread could capture (`MidiAlsaSeq.cpp:223`, `:1010-1014`), and
   two sleeps standing in for a witnessed poll. Every sibling
   reading was checked: all `captured()` uses in the flows now go
   through `wait_for_captured` or a fence (`:265`, `:283`, `:408`,
   `:496`); the binding/port waits already polled and are untouched.
   The other caller of the changed `hold()` contract is `check_loss`
   only, updated with it.
4. **No collateral damage.** `git diff -- src include plugins` is
   empty (0 bytes, `product-diff.patch`): no product behaviour,
   project loading, saved data or command surface changed; no limit
   added; no timeout widened (`POLL`/`SHORT`/ctest `TIMEOUT 600`
   unchanged); no command or reversibility entry touched, so the
   `ControlCommandsSnapshot` canary does not move. The engine-half
   C++ tests pass (`test-15-4b-green-family-final.log`).
5. **ALREADY-FIXED / FALSE-POSITIVE not claimed.** Verdict is FIXED
   on evidence: the receive thread and its capture point
   (`MidiAlsaSeq.cpp:223`, `:878`, `:1010-1014`), the probe's
   kernel-handoff `done` (`midi_reconnect_probe.py:137-168`), and the
   red/green pair in (1).
6. **Registration and gates.** New test file listed in
   `tests/fork-sources.txt` and registered in `tests/CMakeLists.txt`
   in the same change; `feature_check.py` EXIT 0, all PASS
   (`gate-2-feature-check.log`), after extracting
   `require_kernel_subscription`/`witness_poll_by_holder_disappearance`
   to bring `check_mode_switch` within CCN 10 (first run EXIT 1,
   `gate-1-feature-check.log`).
7. **Realtime/undo.** Nothing on any audio/render path changed; the
   only product-adjacent behaviour is none. No undo step added;
   `check_inverse`'s one-`control.undo` reading is untouched.

## Other findings (not fixed here)

1. The real `ControlMidiReconnect` cannot run in this sandbox at all
   (no `/dev/snd/seq`, mknod refused) — on any sequencer-less host it
   reports Skipped, so the train is the only place measuring the real
   device path here. Nothing to fix in the product; noted because the
   end-to-end pass of this fix is verified by the train, not locally.
2. `check_loss`'s holder now starts after the loss is observed; if a
   future step needs the holder started earlier, `hold()`'s contract
   (returns the holder, `None` on failure) is the place to recheck.
