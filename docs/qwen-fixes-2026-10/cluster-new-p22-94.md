FIXED

# Cluster new-p22-94 — `ControlDeviceMoves::recordRecreation` ignores `addStructuralUndoStep`'s refusal

## Verdict evidence

REAL. `recordRecreation` (`src/core/ControlDeviceMoves.cpp:69`, historical line 67) discarded the bool from
`addStructuralUndoStep` (`src/core/ControlReversibility.cpp:170`), whose contract (`include/ControlReversibility.h:511`
and `ControlReversibility.cpp:166-169`) is "TRUE only when the step was really pushed ... a step that was refused is
not an inverse, and the caller has to be able to say so (new-p14-81)." The devices were created BEFORE the record
attempt (`recreateDevices` loop, `ControlDeviceMoves.cpp:105-116`, record at `:117`), so on refusal they stayed on
the chain with no recorded inverse while callers reported success. The siblings in the same file already honour the
answer: `removeDevicesRecorded` breaks and keeps the device (`ControlDeviceMoves.cpp:149-157`, new-p22-93) and
`journalChainRemoval` returns it (`:174`).

## Fix (smallest at the cause)

- `recordRecreation` now returns the bool; `recreateDevices` honours it: on refusal it takes the just-created
  devices back off (new `removeMadeDevices`, the recorded undo's own removal via `removeRecordedEffect`), sets a
  Refused error ("the undo journal is not recording, so the devices were not recreated") and returns no ids.
  Header contract updated (`include/ControlDeviceMoves.h:48-53`).
- Callers checked (all four `recreateDevices` call sites): `plugin.copy` (`ControlCommandsDeviceCopy.cpp:174`)
  already surfaces an empty result as refusal; `chain.copy` (`:230`) only stopped when its error was non-empty, so
  the stopped reason now falls back to "the devices were not all copied" when the recreate reported none.
  `rack.wrap` (`ControlCommandsRackWrap.cpp:179`) claimed success with `stopped`/`not_wrapped` over a wholesale
  refusal; it now drops the new chain, restores the selection and refuses — via the shared `unwrapped()` helper
  its new-p22-93 path already used, extracted also to keep `wrap()` under the complexity gate.
  `mixer.console_apply` (`ControlCommandsDeviceTools.cpp:308`) counts only non-empty ids, so a refused placement
  is simply not counted; no change needed (and its failure channel is the known headless-unreachable one,
  docs/bunny-fixes-2026-10-05/cmds1/batch-10.md cluster 5642).

Undo stays one honest step (nothing pushed on refusal; the registry's failed-command rollback is untouched).
No audio-thread code is touched: `recreateDevices`/undo run on the control thread, and the rollback reuses the
existing recorded-removal helper (deleteLater, exactly as the recorded undo does). No command added or changed.

## Regression tests (`tests/src/core/DeviceMovesUndoTest.cpp`)

- `recreateDevicesRollsBackWhenTheJournalRefusesTheStep` — non-journalling journal: empty ids, error set, chain
  unchanged, nothing queued for deletion.
- `recreateDevicesRecordsItsUndoStep` — normal path still lands, undoes and redoes.
- `copyLeavesTheDestinationWhenTheRecreationCannotBeRecorded` — `plugin.copy` refuses, destination stays empty.
- `rackWrapReportsRefusalWhenTheRecreationCannotBeRecorded` — `rack.wrap` refuses, no extra chain kept.

4b proof (final product patch): `git diff -- <4 product files> > fix.patch` EXIT=0; `git apply -R fix.patch`
EXIT=0 → rebuild EXIT=0 → `ctest -R DeviceMovesUndoTest` EXIT=8 (2 FAILs as listed in test-4b-final-red.log:
`ids.isEmpty()` / `!copied.ok`); `git apply fix.patch` EXIT=0 → rebuild EXIT=0 → same ctest EXIT=0.
(The intermediate 4b run with the pre-refactor patch: test-4b-red.log EXIT=8, test-4b-green.log EXIT=0.)

Note on an intermediate failure: the first DeviceCopy fallback edit put the message in the wrong ternary branch,
marking every successful `chain.copy` stopped; `UndoHonestyTest::copyingAChainToSeveralChannelsIsOneStep` caught
it (ch-3 never copied). Corrected to the shrinking branch; the whole family then passes (below). The baseline
(fix reversed) passed that test, confirming the failure was mine, not pre-existing.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-94.r1/logs/)

- `cmake --build build --target zene DeviceMovesUndoTest -j4` EXIT=0 (build-2.log; build-1.log EXIT=2 was a
  compile error in the new test — `controlEffectStateXml` is in `lmms::`, not `lmms::control::` — fixed in test)
- RED `ctest -R DeviceMovesUndoTest --output-on-failure` EXIT=8 (test-red-2.log: `ids.isEmpty()` FALSE; the
  earlier test-red-1.log EXIT=8 failed on the `balancer` fixture, which this build does not ship — switched to
  `amplifier`)
- GREEN `ctest -R DeviceMovesUndoTest --output-on-failure` EXIT=0 (test-green-1.log)
- Family `ctest -R "DeviceMovesUndoTest|DeviceDspTest|DeviceToolsTest|UndoHonestyTest|ScriptDawRemovalUndoTest"`
  EXIT=0 (test-final-family.log; earlier test-family-2.log EXIT=8 was the ternary slip above, baseline
  test-undo-baseline.log EXIT=0 proves it)
- Gates `python3 .../feature_check.py <worktree>` EXIT=0 (gates-final.log): all 8 PASS, RESULT: PASS
  (gates-1.log EXIT=1 was `wrap` CCN 13 before the `unwrapped()`/`recreationRefused()` extraction)

## Self-check

1. REAL, evidence above (`ControlDeviceMoves.cpp:69` discards; contract at `ControlReversibility.cpp:166-177`).
2. Deterministic tests, no timing/sleeps: journal journalling flag is forced off (`setJournalling(false)`), the
   same seam the new-p22-93 tests use; round 2's case uses the audio-engine registration-failure seam plus a
   held deferred-registration scope, toggled synchronously on the test thread; round 3's case uses the one-shot
   structural-refusal seam (`setStructuralRefusalForTest(1)`), armed and disarmed on the test thread. RED EXIT=8 /
   GREEN EXIT=0 demonstrated in 4b (r1 final logs; r2 test-4b-red.log EXIT=8 with only the new case failing,
   test-4b-green.log EXIT=0; r3 neutralise-branch RED and base-state RED above).
3. Every caller and sibling checked: `plugin.copy`, `chain.copy`, `rack.wrap`, `console_apply` (above);
   `removeDevicesRecorded`/`journalChainRemoval` already consistent.
4. No collateral: no format/limit change; refusal only when the journal is not journalling (load/replay paths
   that run unjournalled and already could not record — and previously lied about it); normal path unchanged
   (`recreateDevicesRecordsItsUndoStep`, UndoHonestyTest multi-copy cases pass).
5. Realtime/undo: control-thread only, no allocation/lock/log added on the audio thread; no step pushed on
   refusal, so undo remains one honest step; no control command added (snapshot canary untouched).
6. Registration/gates: no new product file, header+definition changed together, family + gates pass (above).

Sibling commands named by the submit check, each checked against the three helpers in `ControlDeviceMoves`:

- `chain.copy` — changed (above): stopped reason now falls back when the refusal carries none.
- `chain.clean` (`ControlCommandsMixerTools.cpp:491`) — uses `removeDevicesRecorded`, which already refuses
  per-device and returns the count actually removed; it reports that count, so a refused removal is already
  honest here. Unaffected by this fix.
- `chain.bypass_all` (`:463`) — records via `addUndoStep` (action step), never recreates a device. Unaffected.
- `chain.apply`, `chain.get_state`, `chain.list`, `chain.receive`, `chain.remove`, `chain.rename`,
  `chain.save` — none is registered in the two files this cluster touched
  (`ControlCommandsDeviceCopy.cpp`, `ControlCommandsRackWrap.cpp`) and none calls `recreateDevices`,
  `removeDevicesRecorded` or `journalChainRemoval` (verified by a targeted multi-pattern search over
  `src/core/ControlCommands*.cpp`): state reporting, rename and preset save/read paths. Unaffected.
- `rack.add_chain`, `rack.get_state`, `rack.layer_add`, `rack.layer_remove`, `rack.layer_set`
  (`src/core/ControlCommandsRack.cpp`) — the only helper among them reached is `journalChainRemoval` (for
  `rack.remove_chain`, `:230`), which already returns `addStructuralUndoStep`'s answer (new-p14-81 lineage);
  the layer commands build chains through `Rack` directly and record no device recreation. Unaffected.
- `rack.wrap` (in `ControlCommandsRackWrap.cpp`) — the second caller changed (above).

## Round 2 (reviewer sendback): rack.wrap conflated ordinary recreation failure with journal refusal

The round-1 `recreationRefused()` treated ANY empty recreation (`ids.isEmpty() && !error.ok`) as journal
refusal. An ordinary failure — e.g. the audio engine refusing the recreated device's model registration
(`src/core/ControlStructuralSupport.cpp:519`, a Refused error with its own message) — was therefore answered
with the false "the undo journal is not recording" refusal. The registry then rolled the command's step back
and discarded it (`ControlRegistry.cpp:419`, `ProjectJournalStructural.cpp:102`); with the same failure still
preventing restoration, the rollback's own undo could not rebuild the removed device either, and the only
recorded inverse was gone. The round-1 wrap test could not see this: it disables journalling before the
removal, so it never reaches the recreation-refusal branch.

Fix: the distinction is now made at the source. `recreateDevices`' refusal message is named once
(`kJournalRefusalMessage`, `src/core/ControlDeviceMoves.cpp`) and exported through the new predicate
`control::isJournalRefusal(const ControlResult&)` (`include/ControlDeviceMoves.h` +
`src/core/ControlDeviceMoves.cpp`). `rack.wrap`'s `recreationRefused()` requires that predicate; every other
empty recreation falls through to the documented partial result (`wrapResult`'s `stopped`/`not_wrapped` +
transaction), whose recorded removal step stays for `control.undo`. `plugin.copy`/`chain.copy` never
conflated (they propagate the recreate's own reason); `mixer.console_apply` counts ids only.

New test `rackWrapKeepsThePartialResultWhenRecreationFailsOrdinary` drives the real command with the
registration-failure seam ON (the same seam as `ScriptDawModelRegistrationTest`), journalling ON, and asserts
the partial result, the kept step, and honest recovery by `control.undo` after the seam is switched off. Two
fixture details matter and are documented in the test: a `DeferredModelRegistrationScope` is held across the
call because with the seam on, a non-deferred model construction THROWS (`AutomatableModel.cpp:170`) — and
`rack.wrap` constructs the new chain's models before recreating — and the engine's failure counter is checked
to prove the failure actually reached the recreation's attach. Logs in r2: test-single-red2.log EXIT=1
(`'wrapped.ok' returned FALSE. (the undo journal is not recording, ...)` — the false refusal itself);
test-single-green.log EXIT=0. Formal 4b (r2 fix.patch, reverse → rebuild → test EXIT=8 with ONLY this case
failing; reapply → rebuild → family EXIT=0): test-4b-red.log / test-4b-green.log.

## Round 3 (diagnostic checkpoint): typed outcome + one-shot structural-refusal seam

Round 2 distinguished refusal by matching the error's message text (`isJournalRefusal` vs
`kJournalRefusalMessage`) — brittle, and its rack.wrap refusal test still ran whole-journal-off, so the
recreation-refusal branch was never exercised with journalling on. Round 3 replaces both:

- **Typed outcome.** `recreateDevices` now reports a `RecreationOutcome` (`Recorded` / `PartialFailure` /
  `JournalRefused`, `include/ControlDeviceMoves.h`, out-param defaulting to nullptr so existing callers are
  untouched). `JournalRefused` means devices were made, the journal refused their step, and they were rolled
  back — nothing returned, no inverse exists. `PartialFailure` means a device could not be built and what was
  made IS recorded. `rack.wrap` branches on `outcome == JournalRefused` only; `isJournalRefusal` and the
  named message are gone (the message remains the user-facing error text inside `recreateDevices`).
- **One-shot structural-refusal seam.** `control::setStructuralRefusalForTest(int allowSuccessfulSteps)`
  (`src/core/ControlReversibility.cpp`, checked at the top of `addStructuralUndoStep`): after that many
  successful structural records, the next one returns false and the seam disarms. `allowSuccessfulSteps < 0`
  disarms. Precedent: `AudioEngine::setAutomatableModelRegistrationFailureForTest`.
- **Rewritten test** `rackWrapReportsRefusalWhenTheRecreationCannotBeRecorded`: journalling ON, seam armed
  with allow=1 (the removal records, the recreation step is refused). Asserts the failure reply, the original
  device's `QPointer` null (removed) yet `names(target)=={amplifier}` (recreated by the registry's rollback),
  chainCount and selection restored, and `undoDepth` unchanged (no stranded step). The whole-journal-off
  removal-path proof (`rackWrapLeavesTheChannelWhenTheRemovalCannotBeRecorded`) is kept unchanged.

RED proofs (r2 logs):
- Neutralise ONLY `rack.wrap`'s refusal branch: new seam test FAILS
  (`'!wrapped.ok' ... reported success over a recreation with no recorded inverse`), whole-journal-off test
  PASSES (test-neutral-red2.log EXIT=1) — twice, before and after the CCN refactor.
- Behavioural files at base (seam kept): new test FAILS the same way, plus the two round-1 rollback tests
  (test-4b-redbase.log EXIT=8).
- GREEN: family `ctest -R "DeviceMovesUndoTest|DeviceDspTest|DeviceToolsTest|UndoHonestyTest|ScriptDawRemovalUndoTest"`
  EXIT=0 (test-final-green.log); gates EXIT=0 all PASS (gates-final.log; gates-1.log EXIT=1 was recreateDevices
  CCN 12 before the `setOutcome` extraction).

## Other findings

- During the investigation, the second `chain.copy` destination's device instantiation printed JO-ID
  "already in use" refusals (`JournallingObject.cpp:171`) — pre-existing behaviour when one device's saved
  document (with its models' ids) is restored onto a second live instance; the ids simply stay fresh. Not this
  cluster; left alone.
