FIXED

# cluster testfix-ControlMidiReconnect-r2 — replug promotion now proves a different address, not hopes the holder wins it

## Verdict: REAL (a defect in the test fixture), fixed at the cause

The finding: `ControlMidiReconnect` failed in the promoting bar of
20261211T191302904Z (passed alone, tolerated as base-debt). This lane
re-proves that class of failure on this branch and removes it.

The previous round-2 fix (`2f3f165175`, ancestor of HEAD — verified with
`git merge-base --is-ancestor`) latched the delivery readings on stamped
fence content with no deadline (`tests/midi_reconnect_flows.py:136`
`await_stamp`, stamps `:46-51`). That removed the receive-thread race. It
did **not** remove the remaining bar failure, because this branch still
carries the old replug fixture:

- `check_reattach` asserts the recreated client came back at a NEW
  address (`tests/midi_reconnect_flows.py:410-413`):
  `second.address != context["first_address"]`.
- The old fixture only *hoped* for that: a single `Zene Address Holder`
  client grabbed the freed number first
  (`tests/control-midi-reconnect.py` `hold()`), after which the recreated
  controller was expected to land elsewhere. Nothing checked which number
  the recreated client actually got before using it.
- On a loaded bar, concurrent clients change which free number ALSA
  assigns, so the recreated controller can reclaim the old address
  (`130:0` in the train-63 report) despite the holder. The assert then
  fails — after every other step may have passed — which is exactly a
  "passes alone, fails in the bar" flake. The product keeps the loss and
  the assignment correctly; the fixture's premise was unproven.

This is the same defect the train lane repaired independently in
`4a7fab721a` (remote-only branch `remotes/product/ci/m0-train-63-4a7fab721a4c`,
**not** an ancestor of this branch — verified). The repair's own report
(`docs/reports/train-63-midi-reconnect-address.md` on that branch) records
the train failure reusing `130:0` despite the holder. Here the same
fixture is ported onto this branch, adapted so the probe's `serve()` stays
inside the complexity target (see below). No assertion is weakened: the
new-address assert, kernel-table asserts, stamped delivery asserts and
the one-undo inverse all remain at full strength.

## The fix: promote only a candidate that owns a different number (test files only)

- `start_distinct_replug` (`tests/control-midi-reconnect.py:286`, called
  from `restart()` at `:351`): starts candidates under a temporary name;
  a candidate that acquired the old client number is **retained alive as
  a holder** (never killed silently); the first candidate on a different
  number is promoted by renaming it to the controller name. Exhaustion
  (no distinct candidate after the bounded attempts) or a failed rename
  returns `None`, and the existing checks report that failure — the run
  never proceeds on an unproven address.
- `Controller.rename` (`tests/control-midi-reconnect.py:151`) drives the
  probe's `--rename-file` handshake atomically (`os.replace` of a pending
  file) and updates the client's own address/name only on `done`.
- `Probe.rename` (`tests/midi_reconnect_probe.py:152`) renames the real
  ALSA client via `snd_seq_set_client_name`; `serve_rename`
  (`:171`) / `serve_burst` (`:179`) split the probe loop so `serve()`
  stays at CCN ≤ 10 — the direct port put `serve` at CCN 12 and the
  complexity gate correctly refused it (`gate-1-feature-check.log`,
  EXIT 1; fixed by the split, `gate-3-feature-check-final.log` EXIT 0).
- `hold()` (`tests/control-midi-reconnect.py:326`) now starts a fresh
  holder each call; the flows comment (`tests/midi_reconnect_flows.py`
  `check_loss`) records that the replug fixture separately guarantees the
  new number.
- Regression coverage in `tests/midi_reconnect_flows_test.py`:
  `holder_allocation_handles_intervening_clients` (`:318`) models the
  allocator handing `130:0` to the first candidate and `132:0` to the
  second, plus exhaustion and rename-failure paths;
  `probe_renames_candidate` (`:348`) proves the probe promotes exactly
  once and answers `done`. Both are observation-count/latch driven — no
  wall-clock outcome, no sleeps deciding an assertion.

Honest limit of this session's evidence: this sandbox has no
`/dev/snd/seq` (`ls /dev/snd/` → No such file or directory), so the real
`ControlMidiReconnect` proof exits 77 *Skipped* here before and after,
per its declared contract. Proven here: the candidate-selection logic
(red/green below), the probe rename parse, and the unchanged C++ engine
half (`MidiReconnectTest`, `ControlMidiReconnectSharedTest`). The
end-to-end pass rests on the train's run of the same ctest.

## Test matrix

| Path | Covered by | State |
| --- | --- | --- |
| normal: candidate on a new number promoted by rename | `holder_allocation_handles_intervening_clients` immediate-distinct case; real `restart()` `:351` | PASS |
| failure (bar flake): first candidate reclaims the old number | allocator hands `130:0` then `132:0`; older code had no such selection | PASS with fix; RED below (no `start_distinct_replug`) |
| exhaustion: every candidate takes the old number / starts fail | bounded attempts → `None` → existing check reports it | PASS (unit) |
| rename failure: dll `done` never comes | `rename_failed is None` case | PASS (unit) |
| delivery latch (round 2, unchanged) | delayed/immediate/25-observation and staged forbidden cases | PASS |
| reconfiguration: mode off/on, holder poll witnesses | scripted mode cases; real `check_loss`/`check_mode_switch` | PASS (unit); real proof Skipped here |
| audio thread: no product code touched | `git diff -- src include plugins` | empty (0 bytes) |
| supported platforms: pure Python test-tree change | `py_compile` EXIT 0 | `test-18-pycompile-final.log` |

## Commands and EXIT codes (logs `.../testfix-ControlMidiReconnect-r2.r1/logs/`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| baseline unit (pre-fix tree, round-2 latch only) | `python3 tests/midi_reconnect_flows_test.py` | 0 | test-1-baseline-unit.log |
| RED unit (new regression, no fixture) | `python3 tests/midi_reconnect_flows_test.py` | 1 | test-2-red-unit.log |
| GREEN unit (fixture applied) | `python3 tests/midi_reconnect_flows_test.py` | 0 | test-14-green-unit-final.log |
| syntax | `python3 -m py_compile <4 test files>` (absolute paths) | 0 | test-18-pycompile-final.log |
| build family | `cmake --build build --target MidiReconnectTest ControlMidiReconnectSharedTest zene -j4` | 0 | build-1.log |
| 4b RED (final patch reversed) | `git apply -R logs/fix.patch && ctest -R '^MidiReconnectFlowsTest$' --output-on-failure` (from `build/tests`) | **8** | test-15-4b-red-final.log |
| 4b GREEN (final patch applied) | `git apply logs/fix.patch && ctest -R '^(MidiReconnectFlowsTest\|MidiReconnectTest\|ControlMidiReconnectSharedTest\|ControlMidiReconnect)$' --output-on-failure` | 0 | test-16-4b-green-final.log |
| repeat | `ctest -R '^MidiReconnectFlowsTest$' --repeat until-fail:3` | 0 | test-17-repeat3-final.log |
| gates (first) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 (complexity: `serve` CCN 12) | gate-1-feature-check.log |
| gates (final) | same | 0 PASS | gate-3-feature-check-final.log |

`logs/fix.patch` is the diff of the fixture files
(`control-midi-reconnect.py`, `midi_reconnect_flows.py`,
`midi_reconnect_probe.py`) between this branch's HEAD and the fix
(test-only fix, so the product diff is empty as in round 1); the
regression test file carries the new cases in both states.

Process note (honest record): two intermediate 4b attempts in this
session are superseded — `test-11-4b-red-final.log` (EXIT 0) and
`test-13-4b-green-final.log` (EXIT 8) came from a `git diff` run with
the wrong working directory producing an empty patch, and a stale
pre-split patch being re-applied. Both were diagnosed from the logs
(`apply-*-final.log`), the patch was regenerated from the worktree
root, and the final red/green pair above (`test-15`/`test-16`) is the
recorded proof. An earlier green attempt (`test-7-4b-green-final.log`,
EXIT 8) failed only because the C++ test binaries had not been built
yet; after `build-1.log` the same family passed (EXIT 0).

## Self-check

1. **Regression FAILS reverted / PASSES applied.** `git apply -R
   logs/fix.patch` (EXIT 0, `apply-reverse-final.log`); `ctest -R
   '^MidiReconnectFlowsTest$'` EXIT **8** (`test-15-4b-red-final.log`:
   `AttributeError: module 'control_midi_reconnect' has no attribute
   'start_distinct_replug'`); `git apply logs/fix.patch` (EXIT 0,
   `apply-forward-final.log`); family EXIT **0**
   (`test-16-4b-green-final.log`: flows + both C++ halves passed, real
   proof Skipped for want of `/dev/snd/seq`).
2. **Deterministic, no deadline decides an outcome.** Candidate
   selection is by the candidate's own reported address
   (`candidate.address.split(":",1)[0] != old_client`,
   `tests/control-midi-reconnect.py:286`); the unit fake injects the
   allocation order (`130:0` then `132:0`), not time. The delivery latch
   is round 2's content fence, unchanged.
3. **At the cause, complete.** The cause was an unproven premise — the
   recreated client *might* share the old address — feeding the
   new-address assert at `tests/midi_reconnect_flows.py:410`. The fixture
   now proves distinctness before the assert can run, on both replug
   paths (`check_reattach` and `check_mode_switch` both go through
   `restart()` → `start_distinct_replug`), and retains old-address
   candidates alive instead of killing them (which would free the number
   again). `hold()` is a fresh holder per call; probe rename is
   exactly-once (`serve_rename`, unit-proven).
4. **No collateral damage.** Only `tests/` files changed; no product
   behaviour, saved data, command or schema changes (the rename-file
   protocol is internal to this test pair; the probe's burst protocol is
   backward compatible). Original assertions preserved at full strength:
   new-address assert, kernel-table asserts both directions, stamped
   delivery counts, one-undo inverse.
5. **Not ALREADY-FIXED/FALSE-POSITIVE on this branch.** Round 2 fixed
   the receive-thread race (ancestor `2f3f165175`); the address-reuse
   fixture defect remained and was repaired only on a remote train
   branch (`4a7fab721a`, not an ancestor — verified). RED evidence in
   (1) reproduces the missing selection.
6. **Gates.** `feature_check.py` EXIT 0 all PASS
   (`gate-3-feature-check-final.log`); new functions CCN ≤ 10 (the
   `serve` split was required by gate 1 and is recorded above).

## Other findings (not fixed here)

1. The real `ControlMidiReconnect` still cannot run in this sandbox
   (no `/dev/snd/seq`); the train remains its only end-to-end measure.
2. `wait_for_port` / `wait_for_binding` still poll against wall-clock
   bounds (`POLL = 8.0`, `SHORT = 4.0`,
   `tests/midi_reconnect_flows.py:54-55`) for main-thread port-list
   state. Round 2 deliberately left these: they witness the engine's
   one-second poll, and converting them to observation-count latches
   would need a poll-count seam in the product or the fake. Noted for
   whoever next touches this proof; widening them is not proposed.
3. `stamped_notes` creates/deletes a scratch clip per content read
   (round-2 note, unchanged).
