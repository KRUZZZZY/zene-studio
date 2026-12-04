FIXED

# Cluster 980 - `track.remove` reports an inverse that lacks the data needed to replay it

## Verdict: REAL

`track.remove`'s transaction recorded `inverse.op = "recreate the track from its captured XML"` with empty
`args` (src/core/ControlCommandsArrangement.cpp, `trackRemovalTransaction`, two reversible branches). That string
is not a registered command, so a client that reads `control.transactions` and replays `inverse` as
`{op, args}` (the shape `control.undo` itself dispatches for `applies: "command"` records,
src/core/ControlCommandsControl.cpp:384-402, and the shape `docs/A16-REVERSIBILITY.md` section 3 documents) gets
nothing runnable. The earlier SKIPPED-SCOPE attempt argued the mechanism string is honest; it is, but the
machine-readable `inverse` was not. The registry does record the undo step the call left
(`step`, src/core/ControlTransactions.cpp:161), so the data to replay exists; only the descriptor named no command.

## Fix

`src/core/ControlCommandsArrangement.cpp`: new helper `trackRestoreByUndo()` builds the transaction with
`inverse.op = "control.undo"` and empty `args` (what `control.undo` accepts; same shape as
src/core/ControlCommandsAudioSlice.cpp:275). The old prose moves to a new `inverse.describes` field, so the text is
kept. The two reversible `track.remove` branches (plain track, track + child automation lanes) use it. The
`reversible:false` branches (track too large to capture) are unchanged: they claim no inverse, and their `op` stays
the `none: ...` text. `before`, `mechanism`, `reversible` and `step` are unchanged. No control command was added
(ControlCommandsSnapshot passed), nothing runs on the audio thread, saved projects are unaffected.

I chose "reference the undo checkpoint" over embedding the captured XML: the XML can be 64 KB per record and
records feed the append-only provenance journal that is saved into projects.

One existing assertion was retargeted, not weakened: `AutomationLaneChildrenTest::deletingTheOwnerRemovesLanesAndUndoRestoresThem`
(tests/src/core/AutomationLaneChildrenTest.cpp:235) required the lane text in `inverse.op`; it now requires the same
text in `inverse.describes`.

## Regression test

`TrackRemoveInverseTest::theReportedInverseIsACommandThatRestoresTheTrack` (new file
tests/src/core/TrackRemoveInverseTest.cpp, registered in tests/CMakeLists.txt, tests/fork-sources.txt,
tests/all-sources.txt). It removes an instrument track holding a clip, reads the recorded transaction, asserts
`step > 0` and that `inverse.op` is a registered command, replays `op`/`args` and asserts the track and its clip
are back. It uses only code present on the base (no helper the fix adds); with the fix reversed it builds and fails on
that assertion. Deterministic: in-process registry, no timers.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/980.r1/logs/)

- RED build `cmake --build build --target TrackRemoveInverseTest -j4` (build-2.log) EXIT=0 (build-1.log, a combined
  `zene TrackRemoveInverseTest` call, hit `No rule to make target` only because the tree was reconfiguring; rerun fine).
- RED test `cd build/tests && ctest -R '^TrackRemoveInverseTest$' --output-on-failure` (test-2.log) EXIT=8:
  `hasCommand(op)' returned FALSE. (inverse op is no command: recreate the track from its captured XML)`, TrackRemoveInverseTest.cpp:106.
- GREEN build `cmake --build build --target zene TrackRemoveInverseTest AutomationLaneChildrenTest UndoHonestyTest ReversibilityContractTest ControlArmReversibilityTest -j4` (build-3.log) EXIT=0.
- GREEN family `ctest -R '^(TrackRemoveInverseTest|AutomationLaneChildrenTest|UndoHonestyTest|ReversibilityContractTest|ControlArmReversibilityTest|ControlCommandsSnapshot)$'` (test-3.log) EXIT=0, 6/6 passed.
  (ControlCommandsSnapshot has no make target; it ran against the rebuilt `zene`.)
- Proof 4b: `git diff -- src/core/ControlCommandsArrangement.cpp > .../fix.patch && git apply -R .../fix.patch` EXIT=0;
  `cmake --build build --target TrackRemoveInverseTest -j4` (build-4.log) EXIT=0; `ctest -R '^TrackRemoveInverseTest$'`
  (test-4.log) EXIT=8, same failure as RED. `git apply .../fix.patch` EXIT=0; `cmake --build build --target zene TrackRemoveInverseTest -j4`
  (build-5.log) EXIT=0; `ctest -R '^TrackRemoveInverseTest$'` (test-5.log) EXIT=0, passed.
- Gates `python3 .../feature_check.py <worktree>`: first run (gates-1.log) EXIT=1 only because the new test file was
  untracked (fork-sources / all-sources-reproduce); after `git add` of it (gates-2.log) EXIT=0, all 8 gates PASS.

## Not changed on purpose / Other findings

- `track.add` records the same kind of prose inverse (`op: "remove the created track"`,
  src/core/ControlCommandsArrangement.cpp, `registerTrackAdd`), asserted by HybridTrackRoundTripTest.cpp:169;
  likewise src/core/ControlCommandsBrowserMedia.cpp:339. Out of this finding's scope; same fix shape would apply.
- track.remove is not `ControlCommandsSnapshot`-visible as a new command; no table row changed.

Delegation: Haiku ran the first RED build/test attempt (it surfaced the "No rule" build problem) and the GREEN build and ctest family; I ran the 4b proof, the gates, wrote the fix, test and this report.

## Self-check

- **Red without the fix, green with it:** test-4.log EXIT=8 (fix reversed) vs test-5.log EXIT=0 (fix applied).
- **Deterministic:** no sleeps, threads or clocks in the test.
- **Cause and completeness:** the only writer of this transaction is `trackRemovalTransaction`; both reversible branches use the helper. Siblings listed above.
- **Collateral:** only the recorded descriptor changes (`inverse.op`, new `inverse.describes`); `control.undo` ignores `op` for `applies` != "command", so undo/redo behaviour is unchanged (AutomationLaneChildrenTest undo/redo case and UndoHonestyTest passed). No serialized project data changes.
- **Realtime/undo/commands:** control-thread only; still one undo step; no command added.
