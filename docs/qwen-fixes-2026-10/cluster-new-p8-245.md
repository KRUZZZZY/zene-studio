FIXED

# new-p8-245 (BUG 1): "Negative punch ranges are not persisted or cleared" — round 2

The verdict stays FIXED. Round 1 fixed the cause of the finding (the persist/clear predicate); round 2 closes the
reviewer's finding on top of it: **the newly legal clear of a loaded negative range recorded an inverse that
could not restore it.** That is now fixed at its cause, and the record named by `transport.punch_clear` puts
back the exact prior range and arm flag. Both the round-1 persistence/reset coverage and the new command-level
coverage are in `tests/src/core/TimelineTest.cpp` and pass.

## 1. The reviewer's finding, confirmed in the code and by a failing test

The mechanism the reviewer named is exactly what the code did, and what the new tests caught:

- `transport.punch_clear` refuses only when the region is not worth persisting —
  `src/core/ControlCommandsPunch.cpp:250` (was `:217`). With round 1's predicate a loaded `[-10, 0)` passes, so
  the clear succeeds and removes a real region.
- The inverse was chosen by `punch_end <= 0` — `punchInverseFor`, round-1 tree line `:159`. That condition
  covers every region that lies at or before the origin, and an armed region of no ticks, and answered
  `transport.punch_clear` for all of them.
- `withPunchTransaction` records it with `reversible: true` — `src/core/ControlCommandsPunch.cpp:204-210`
  (the reviewer's `:175`).
- But `transport.punch_clear` is **the op that was just performed**: the cleared timeline answers it with
  `refused / "there is no punch region to clear"` (`src/core/ControlCommandsPunch.cpp:250-254`). A reader or
  agent that applies the recorded inverse therefore restores nothing, while the record claims the clear is
  reversible.
- `transport.punch_set` cannot express the prior state either: `parsePunchRange` refuses a start before the
  origin (`src/core/ControlCommandsPunch.cpp:147`) and refuses an empty range (`:148-152`). So neither punch
  command can state `[-10, 0)`, and the only mechanism that can put it back is the Timeline checkpoint the
  journal holds.

Evidence from this session, with the round-2 product change reverted and everything else in place — the two
new slots fail at assertions about exactly this behaviour (`test-5-red-exact.log`, `EXIT=8`):

```
FAIL!  : TimelineTest::ClearingALoadedNegativePunchRangeRecordsAnInverseThatRestoresIt() 'inverseOp != QStringLiteral("transport.punch_clear")' returned FALSE. (the clear recorded itself as its own inverse, which the cleared timeline refuses)
   Loc: [../../tests/src/core/TimelineTest.cpp(353)]
FAIL!  : TimelineTest::ClearingAnEmptyArmedRegionRestoresTheArmFlag() 'replayed.ok' returned FALSE. (there is no punch region to clear)
   Loc: [../../tests/src/core/TimelineTest.cpp(390)]
```

The round-1 work this builds on is unchanged: `shouldPersistPunch()` tests `!= 0` rather than `> 0`
(`include/Timeline.h:121-124`), so a region at or before the origin is written by `saveSettings`
(`src/core/Timeline.cpp:122-127`) and cleared by `clearPunch()` (`src/core/Timeline.cpp:97-104`), and the
reset-on-absence path in `loadSettings` (`src/core/Timeline.cpp:144`) takes it back off. Those three slots
(`NegativePunchRangeIsPersisted`, `RestoringACheckpointDropsANegativePunchRange`,
`PristineTimelineWritesNoPunchAttributes`) are retained and pass (`test-9-final.log`).

## 2. The fix (`src/core/ControlCommandsPunch.cpp`)

`punchInverseFor` now answers the question the record is supposed to answer — *what op puts the prior state
back?* — for every state the model can hold, and it decides with the writer's own validation rather than with
the sign of one endpoint (`src/core/ControlCommandsPunch.cpp:157-201`):

```cpp
//! True when `transport.punch_set` can state the range exactly: its own
//! validation (parsePunchRange) accepts [begin, end) only inside the timeline's
//! span, 0 <= begin < end <= MaxSongLength.
bool punchSetExpresses(tick_t begin, tick_t end)
{
	return begin >= 0 && end > begin && end <= MaxSongLength;
}

PunchInverse punchInverseFor(const QJsonObject& before)
{
	...
	if (!armed && begin == 0 && end == 0)      // the pristine default: the inverse of the FIRST punch call
		return PunchInverse{QStringLiteral("transport.punch_clear"), QJsonObject{}};
	if (punchSetExpresses(begin, end))         // the family's writer can state it exactly
		return PunchInverse{QStringLiteral("transport.punch_set"), args};   // start/end/enabled
	return PunchInverse{QStringLiteral("control.undo"), QJsonObject{}};    // the Timeline checkpoint
}
```

Why `control.undo` is the honest and effective inverse for the other states:

- `transactionPayload` leaves `inverse.applies` at its default `journal` (`ControlEditSupport.cpp:519-531`), and
  `control.undo` dispatches a command only when `applies == "command"` (`ControlCommandsControl.cpp:384-402`).
  So the record names the mechanism that is actually used: the ProjectJournal step the writers take
  (`addJournalCheckPoint`, `src/core/ControlCommandsPunch.cpp:235` and `:257`).
- The Timeline checkpoint is a serialized `<timeline>` element, which carries `punch0pos`/`punch1pos`/
  `punchstate`; `loadSettings` installs them verbatim, so the unwind restores the range **and** the arm flag
  exactly, including a range `punch_set` must refuse.
- `control.undo` is the established marker for a checkpoint inverse in this codebase, not an invention here:
  `ControlChordSupport.cpp:116`, `ControlCommandsAudioSlice.cpp:172`, `ControlCommandsClipArrange.cpp:88`,
  `ControlCommandsBusFreeze.cpp:163`, `ControlCommandsBrowserMedia.cpp:338`, and the registry's own
  asynchronous-completion record `ControlTransactions.cpp:119-120` — all record `control.undo` with empty args.
- Its schema takes no arguments (`objectSchema({})`, and `ControlVocabulary.cpp:66` sets
  `additionalProperties: false`), so the record carries `{}` and stays dispatchable — no schema change, no new
  command id, the ControlCommandsSnapshot canary's id list does not move.

Two descriptions that stated the old, now-false contract were corrected with it: `ClausePunchRegion`
(`src/core/ControlCommandsPunch.cpp:66-79`) now says the checkpoint removes a region **and** reinstates one
(the transcript's "Timeline checkpoint" assertion still holds), the `transport.punch_clear` description
(`:306-312`) names both forms of the recorded inverse, and the reversibility table's mechanism text for that row
(`src/core/ControlReversibilityTableLive.cpp:527-534`) does the same.

## 3. The command-level regression (`tests/src/core/TimelineTest.cpp`)

Four slots, each driving the real registry (`ControlRegistry::setReady(true)` + `instance()`, the readiness
`main.cpp` gives it), reading the A16 record the command left (`ControlRegistry::lastTransaction()`,
`src/core/ControlTransactions.cpp:126`) and then **applying the op and args the record names** and checking the
state it leaves:

| slot (line) | prior state → clear → replayed record → state |
| --- | --- |
| `ClearingALoadedNegativePunchRangeRecordsAnInverseThatRestoresIt` (330) | `disarmed [-10, 0)` (loaded from the finding's `<timeline>` element) → `punch_clear` → `disarmed [0, 0)` → record `control.undo` → `disarmed [-10, 0)` |
| `ClearingAnEmptyArmedRegionRestoresTheArmFlag` (369) | `armed [0, 0)` → clear → `disarmed [0, 0)` → record `control.undo` → `armed [0, 0)` (the arm flag, which the old record could not restore at all) |
| `ClearingAnExpressiblePunchRangeRecordsPunchSetAsItsInverse` (398) | `armed [96, 192)` → clear → record `transport.punch_set{96, 192, enabled:true}` → replaying it → `armed [96, 192)` |
| `TheFirstPunchCallStillRecordsPunchClear` (430) | pristine → `punch_set` → record `transport.punch_clear` → replaying it → pristine |

The first two are the detecting slots (they fail on the round-2 product change reverted, section 5); the last two
are guards that the documented behaviour outside the bug did not move — a region `punch_set` can express keeps
its exact `transport.punch_set` inverse, and the first punch call still records `punch_clear`.

Determinism: no timer, no thread, no sleep, no file, no clock. The seams are the public command registry
(`ControlRegistry::invoke`), the public transaction accessor, and the timeline's own accessors; the values are
the literals `-10`, `0`, `96`, `192` and the arm flag. The state is restored synchronously by the journal unwind
inside the `control.undo` call, so there is nothing to wait for.

The round-1 slots remain in the same file (`:246`, `:284`, `:303`), unchanged.

## 4. Commands and EXIT codes (round 2; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-245.r2/logs`)

| step | command | exit | log |
| --- | --- | --- | --- |
| RED build (test only, product unchanged) | `cmake --build build --target TimelineTest -j4` | 0 | `build-1-red.log` |
| RED run | `cd build/tests && ctest -R '^TimelineTest$' --output-on-failure` | **8** | `test-1-red.log` |
| GREEN build (`zene` + test) | `cmake --build build --target zene TimelineTest -j4` | 0 | `build-2-green.log` |
| GREEN run | `cd build/tests && ctest -R '^TimelineTest$' --output-on-failure` | **0** | `test-2-green.log` |
| family (first pass) | `ctest -R '^(TimelineTest\|PunchWindowTest\|ArrangerTakePunchTest\|RecordingLatencyTest\|PianoRollRecordTest\|ReversibilityContractTest\|ReversibilityUndoTest\|ControlReversibilityTranscript\|ControlPunchTranscript\|ControlCommandsSnapshot)$' --output-on-failure` | 8 (7/10; two not built, one pre-existing, see 6) | `test-3-family.log` |
| build the two reversibility tests | `cmake --build build --target ReversibilityContractTest ReversibilityUndoTest ControlReversibilityTranscript -j4` | 2 (only the third name, a script, is not a make target; both executables linked) | `build-3-rev.log` |
| run them | `ctest -R '^(ReversibilityContractTest\|ReversibilityUndoTest)$' --output-on-failure` | **0** (2/2) | `test-4-rev.log` |
| 4b: capture the product patch | `git diff -- src/core/ControlCommandsPunch.cpp src/core/ControlReversibilityTableLive.cpp > .../logs/fix.patch` | 0 (`EXIT_GIT_DIFF`) | `git-1-diff-and-revert.log` |
| 4b: remove the fix | `git apply -R .../logs/fix.patch` | 0 (`EXIT_GIT_APPLY_REVERSE`) | `git-1-diff-and-revert.log` |
| 4b: RED rebuild | `cmake --build build --target zene TimelineTest -j4` | 0 | `build-4-red-exact.log` |
| 4b: RED run | `cd build/tests && ctest -R '^TimelineTest$' --output-on-failure` | **8** (14 passed, 2 failed) | `test-5-red-exact.log` |
| 4b: restore the fix | `git apply .../logs/fix.patch` | 0 (`EXIT_GIT_APPLY`) | `git-2-apply.log` |
| 4b: rebuild with the fix | `cmake --build build --target zene TimelineTest -j4` | 0 | `build-5-green-exact.log` |
| 4b: GREEN run | `cd build/tests && ctest -R '^TimelineTest$' --output-on-failure` | **0** | `test-6-green-exact.log` |
| family with the fix (same selection as above) | `ctest -R '^(...)$' --output-on-failure` | 8 (9/10; `ControlReversibilityTranscript` only) | `test-7-family-exact.log` |
| pre-existing proof: revert again | `git apply -R .../logs/fix.patch` | 0 (`EXIT_GIT_APPLY_REVERSE_2`) | `git-3-revert-for-preexisting.log` |
| rebuild without the change, run that one test | `cmake --build build --target zene -j4`; `ctest -R '^ControlReversibilityTranscript$' --output-on-failure` | 0 / **8** (same failure) | `build-6-nochange.log`, `test-8-preexisting.log` |
| restore the fix | `git apply .../logs/fix.patch` | 0 (`EXIT_GIT_APPLY_2`) | `git-4-apply-final.log` |
| final rebuild + run | `cmake --build build --target zene TimelineTest -j4`; `ctest -R '^TimelineTest$' --output-on-failure` | 0 / **0** | `build-7-final.log`, `test-9-final.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS`, every row PASS | `gates-1.log` |

Round 1's own red/green cycle (predicate fix) is recorded in the round-1 log folder
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-245.r1/logs` (`test-6-red-exact.log` `EXIT=8`,
`test-7-green-exact.log` `EXIT=0`, 13/13) and its tests are re-run green here (`test-9-final.log`).

## 5. Why the fix is at the cause and complete

- **One producer.** `punchInverseFor` is the only place an inverse is built for either writer
  (`withPunchTransaction`, `src/core/ControlCommandsPunch.cpp:204-210`, used by `punchSet` `:239` and
  `punchClear` `:260`). Both now get an inverse that can express the prior state.
- **The classification matches the writer's own rule.** `punchSetExpresses()` mirrors `parsePunchRange`
  (`:138-155`) instead of guessing from the sign of `end`, so "what `punch_set` accepts" and "when the record
  names `punch_set`" cannot drift apart.
- **The dispatcher agrees.** `undoByCommand` (`ControlCommandsControl.cpp:384-402`) only invokes the recorded
  op when `applies == "command"`; the punch records keep the `journal` default, so naming `control.undo` is
  consistent with the path `control.undo` actually takes, and replaying the record by hand (what the tests do)
  does the same thing.
- **Siblings checked.** `transport.punch_set` still refuses a negative start and an empty range, and the
  transcript's refusal cases still pass (`ControlPunchTranscript`, `test-7-family-exact.log`) — the fix did not
  widen the command surface. The pristine-default case still records `punch_clear` (`TheFirstPunchCallStill…`),
  and an expressible prior region still records `punch_set` with the exact range and flag
  (`ClearingAnExpressible…`). The reversibility class for both commands is unchanged (`TrueInverse`, `true`,
  `ControlReversibilityTableLive.cpp:519-534`), so `control.undo`, the table and the transcripts keep agreeing.
- **Undo is still one step.** The writers take exactly one Timeline checkpoint each; the recorded inverse is
  the name of that one step, and no command was added or changed (`ControlCommandsSnapshot` passes, ids
  unchanged).
- **Realtime.** Nothing here runs on the audio thread: the changed code is a command handler on the control
  thread plus one table string. No allocation, lock, wait, logging or I/O was added anywhere in the diff.

## 6. No collateral damage

- **The command surface is unchanged.** Same ids, same args schemas, same refusals: `transport.punch_set` still
  refuses a negative start (`:147`) and an empty range (`:148-152`), and `ControlPunchTranscript` — which
  asserts those refusals, the round trip, the undo and the "mechanism names a Timeline checkpoint" rule —
  passes unchanged.
- **Only the recorded inverse changes**, and only for prior states `transport.punch_set` cannot express
  (`begin < 0`, or `end <= begin`). Everything a positive-range or pristine state recorded before, it records
  now.
- **Persistence and loading are untouched** by round 2: `saveSettings`/`loadSettings`/`shouldPersistPunch` are as
  round 1 left them, and the round-1 slots still pass.
- **The family.** `TimelineTest`, `PunchWindowTest`, `RecordingLatencyTest`, `ArrangerTakePunchTest`,
  `PianoRollRecordTest`, `ReversibilityContractTest`, `ReversibilityUndoTest`, `ControlPunchTranscript` and
  `ControlCommandsSnapshot` all pass (`test-7-family-exact.log`; the two C++ reversibility tests were built for
  the first time in this tree — `build-3-rev.log` — and pass).
- `ControlReversibilityTranscript` fails on this box, and **fails identically with the product change reverted**
  (`test-8-preexisting.log`, `EXIT=8`, same assertion): `plugin.load` answers
  `not_found: "the LADSPA host plugin 'ladspaeffect' is not in this build"`, a build-configuration fact in the
  coalescing section of that transcript (`tests/control-reversibility-transcript.py:452`), not this change.

## 7. Files changed

- `src/core/ControlCommandsPunch.cpp` — `punchInverseFor` + `punchSetExpresses`, `ClausePunchRegion`, the
  `transport.punch_clear` description. Fork-authored (listed in `tests/fork-sources.txt`), so no divergence
  ledger entry is needed.
- `src/core/ControlReversibilityTableLive.cpp` — the `transport.punch_clear` mechanism text only. Fork-authored.
- `tests/src/core/TimelineTest.cpp` — the four command-level slots and `commandsReady()`. Inherited file:
  registered in `tests/upstream-modifications.txt`.
- `tests/upstream-modifications.txt` — the round-2 reason line for it.
- this report.

## Other findings

- The committed offline bundle `tools/mcp-zene-control/zene_control/commands_snapshot.json` copies each
  command's description, so `transport.punch_clear`'s text there is now one edit behind the live registry. Its
  freshness ratchet compares ids, not text, and passes (`ControlCommandsSnapshot`, `test-7-family-exact.log`);
  regenerating the bundle from a live instance is the documented follow-up if the owner wants the text in sync.
- `ControlReversibilityTranscript` is red on this machine on a missing LADSPA host plugin, with and without this
  change (section 6). Out of scope here.
- The reviewer noted an untracked `Testing/` directory in the initial worktree. It is not in `git status` now
  (the tree is clean at the end of this round) and was never touched by this work; it is ctest's own output
  under the build tree.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Reverted: `git diff -- src/core/ControlCommandsPunch.cpp src/core/ControlReversibilityTableLive.cpp > fix.patch`
   (`EXIT_GIT_DIFF=0`) then `git apply -R .../logs/fix.patch` (`EXIT_GIT_APPLY_REVERSE=0`,
   `git-1-diff-and-revert.log`) → `cmake --build build --target zene TimelineTest -j4` (`EXIT=0`,
   `build-4-red-exact.log`) → `ctest -R '^TimelineTest$' --output-on-failure` → **`EXIT=8`**, 14 passed / 2
   failed, the two failures quoted in section 1 (`test-5-red-exact.log`). Restored: `git apply .../logs/fix.patch`
   (`EXIT_GIT_APPLY=0`, `git-2-apply.log`) → rebuild (`EXIT=0`, `build-5-green-exact.log`) → same ctest
   selection → **`EXIT=0`** (`test-6-green-exact.log`), and the final rebuild/run after the last revert cycle is
   `EXIT=0`/`EXIT=0` (`build-7-final.log`, `test-9-final.log`).
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
   uses)."** No timer, sleep, thread, file or clock. Seams: `ControlRegistry::invoke` (the same entry the control
   socket and the GUI actions use) with `ControlRegistry::setReady(true)`, the public
   `ControlRegistry::lastTransaction()` (`src/core/ControlTransactions.cpp:126`), and `Timeline`'s accessors.
   Injected values: the literals `-10`, `0`, `96`, `192` and the arm flag. The restore happens synchronously in
   the `control.undo` call (journal unwind), so there is nothing to wait for.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
   consistent."** Section 5. `punchInverseFor` is the single inverse builder for both writers; its
   expressibility test now mirrors `parsePunchRange` instead of the sign of `end`; the `applies: journal`
   default is what `undoByCommand` reads; the two documented descriptions and the reversibility table row that
   repeated the old claim were corrected with it; the pristine and expressible cases keep their documented
   inverses (guard slots); `punch_set`'s own validation is unchanged, so the transcript's refusal cases still
   pass.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added
   does not hit other callers that legitimately exceed it."** No limit or check was added; the command surface
   is unchanged (same ids, schemas, refusals — `ControlPunchTranscript` passes); persistence/loading untouched by
   round 2; nine of the ten family tests pass and the tenth fails identically without the change
   (`test-8-preexisting.log`).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
   shows it."** Not applicable: the verdict is FIXED.
6. **"Sibling commands in the command files you changed - confirm each is consistent with your fix (or say why it
   is not affected): automation.add_point, automation.add_trim, automation.clear, automation.draw_shape,
   automation.editor_mode, automation.get_state, automation.lane_add, automation.lanes_set_collapsed,
   automation.last_touched, automation.latency_compensation, automation.mode_set, automation.move_point,
   automation.ramp_get, automation.ramp_set, automation.record_mode_set."** None of them is affected.
   `src/core/ControlReversibilityTableLive.cpp` changed only the mechanism *text* of the `transport.punch_clear`
   row (`:527-534`); every row's class and reversible flag, `automation.*` rows included, is untouched, and the
   two tests that walk that table pass (`ReversibilityContractTest`, `ReversibilityUndoTest`,
   `test-4-rev.log`, 2/2). In `src/core/ControlCommandsPunch.cpp` the changed code is the punch group's own
   handler pair and its shared inverse builder — `punchInverseFor`, `punchSetExpresses` and `ClausePunchRegion`
   live in that file's anonymous namespace and have no caller outside it (the only callers are `punchSet` and
   `punchClear`), so no `automation.*` command reaches them. The registry's command set is unchanged:
   `ControlCommandsSnapshot` passes (`test-7-family-exact.log`).
 The reviewer's defect was real and is documented above with
   the code that did it (`src/core/ControlCommandsPunch.cpp:250`, round-1 `punchInverseFor:159`,
   `withPunchTransaction:208`) and the failing assertions it produced (`test-5-red-exact.log`).
