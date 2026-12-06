FIXED

# new-p8-245 (BUG 1): "Negative punch ranges are not persisted or cleared"

Verdict: REAL and FIXED at HEAD `8e48d6bd35` of `bugs/qwen-new-p8-245`. The finding's mechanism is exact: the
persist/clear decision for the transport's punch region asked `> 0` of each endpoint of a **signed** tick type,
so a region that lies at or before the origin was classified as "never punched" — the save omitted it and the
reset skipped it, leaving a range that neither round-tripped nor could be taken back off.

## 1. Decision, with the code that shows it

The region is project state. `include/Timeline.h:89-90` says the range "is written with the timeline and
survives a save/load"; the three members and their pristine default are `include/Timeline.h:157-161`
(`m_punchBegin = 0`, `m_punchEnd = 0`, `m_punchEnabled = false`).

Before the fix, the one predicate that both the writer and the reset consult was
(`include/Timeline.h:107-109` at the time, now `include/Timeline.h:121-124`):

```cpp
	bool shouldPersistPunch() const
	{
		return m_punchEnabled || m_punchBegin > 0 || m_punchEnd > 0;
	}
```

Its own doc comment states the contract it must implement: "True when the region is worth writing: armed, or
holding a **non-empty range**. False for a timeline that has never punched" (`include/Timeline.h:107-109`).
`[-10, 0)` is a non-empty range and is **not** the never-punched default, so the predicate contradicted its
documented contract on every state with a negative endpoint.

`tick_t` is signed: `include/LmmsTypes.h:35` `using tick_t = std::int32_t;`. Nothing in the model rejects a
negative range:

- `Timeline::setPunchRange` (`src/core/Timeline.cpp:81-88`) only swaps an inverted pair; it installs the
  endpoints it is given.
- `Timeline::loadSettings` (`src/core/Timeline.cpp:130-152`) reads `punch0pos`/`punch1pos` with
  `attribute(...).toInt()` at `src/core/Timeline.cpp:148-149` — no sign check, no clamp — so a project file
  carrying `punch0pos="-10" punch1pos="0"` installs `[-10, 0)` verbatim. That is the finding's "when".
  (`transport.punch_set` is *not* a producer: `src/core/ControlCommandsPunch.cpp:144` refuses a negative
  start. The file is, and `setPunchRange` is a public model API with an unconstrained signed parameter. The
  GUI drag path is not a producer either — `TimeLineWidget::getClickedTime` clamps the pixel delta at
  `src/gui/editors/TimeLineWidget.cpp:372` — which is precisely why the model, not one producer, has to be
  right about the state a file can create.)

The three consequences, all from that one predicate:

1. **Save drops it.** `Timeline::saveSettings` writes the three attributes only inside
   `if (shouldPersistPunch())` (`src/core/Timeline.cpp:122-127`). For `[-10, 0)` the branch was not taken, so a
   project that held the range re-saved without `punch0pos`, `punch1pos` or `punchstate`: the region was lost
   from the file.
2. **The reset skips it.** `Timeline::loadSettings` resets the region *before* reading the attributes, through
   `clearPunch()` (`src/core/Timeline.cpp:144`), and `clearPunch()` early-returns on the same predicate
   (`src/core/Timeline.cpp:99`). Restoring a checkpoint that predates the first punch call — an element with
   no punch attribute — therefore left `[-10, 0)` in place. That is the finding's "the stale range survives the
   restore". The same mechanism is what makes `transport.punch_set` reversible
   (`src/core/ControlCommandsPunch.cpp:66-70` and `src/core/Timeline.cpp:138-144`): "a value serialised only
   when non-default cannot be taken back unless the loader resets it".
3. **A project reset kept it.** `Song::clearProject()` drops the region through the same call
   (`src/core/Song.cpp:1804-1807`) and then publishes the result to the render thread with
   `AudioEngine::setPunchWindow`. With a negative region `clearPunch()` cleared nothing, so for
   `punchstate=1` + `[-10, 0)` the engine kept an armed window after a project replacement.

So the finding is REAL: the state is reachable from a file the product itself writes attributes for, it has
one cause, and the two symptoms the finding names are that cause seen from the writer and the reader.

## 2. The fix (`include/Timeline.h:121-124`)

```cpp
	bool shouldPersistPunch() const
	{
		return m_punchEnabled || m_punchBegin != 0 || m_punchEnd != 0;
	}
```

Why this is the cause and not a symptom patch: the invariant the two other functions rely on is
"`shouldPersistPunch()` is true **exactly** when the region is not the pristine default (disarmed, `0..0`)".
Over the signed domain `> 0` fails that identity; `!= 0` is the identity, because a state is non-default iff
it is enabled or an endpoint is off the origin. With it:

- `saveSettings` writes iff non-default — what its comment claims;
- `clearPunch()`'s early return is correct by construction: it is entered only when the state already **is** the
  default, so the reset-on-absence path in `loadSettings` takes any real region back off.

Why not the finding's other option ("reject negative punch positions when loading"): rejecting at the loader
would sanitise one producer while leaving the model's predicate wrong for the public `setPunchRange` path, and
it would change how an existing file loads (a held region would silently disappear, and the next save would
strip its attributes — the same data loss, moved). The `!= 0` form changes no behaviour outside the bug and
keeps every old file loading exactly as before.

**Strict-superset argument (this is the collateral-damage proof, not an assertion):** for any endpoint `x`,
`x > 0 ⇒ x ≠ 0`. So every state for which the old predicate was true is still true, and every state it cleared
is still cleared. The only states whose classification changes are the ones the finding is about:
`!enabled && begin <= 0 && end <= 0 && (begin < 0 || end < 0)`. A state with both endpoints `>= 0` — every
state the product can produce through `transport.punch_set` (`src/core/ControlCommandsPunch.cpp:144-150`) and
every state in an existing project file written by this build — is classified exactly as before.

## 3. Callers and siblings checked

| site | what it does with the predicate | after the fix |
| --- | --- | --- |
| `src/core/Timeline.cpp:122` `saveSettings` | writes the three attributes iff true | a negative region is now written (the fix) |
| `src/core/Timeline.cpp:99` `clearPunch` | early-returns when false | a negative region is now cleared (the fix) |
| `src/core/Timeline.cpp:144` `loadSettings` reset | calls `clearPunch()` before reading | a punch-free checkpoint now removes it (the fix) |
| `src/core/Song.cpp:1805` `clearProject` | `clearPunch()` then publishes the window | a project reset now drops it too |
| `src/core/ControlCommandsPunch.cpp:217` `transport.punch_clear` | refuses when false | clears a negative region instead of refusing; same command, same schema, no new ids |
| `src/gui/editors/SongEditor.cpp:1212`, `src/gui/editors/TimeLineWidget.cpp:761` | enable the Clear action | correctly enabled for a negative region (it now does something) |
| `include/Timeline.h:102` `punchArmed()` | `enabled && end > begin` | untouched — already correct for signed ranges |
| `src/gui/editors/TimeLineWidget.cpp:321,333-365,419` punch band drawing | `end > begin`, `abs()` | untouched, geometric and sign-agnostic |
| `src/core/ControlCommandsPunch.cpp:157-168` `punchInverseFor` | `punch_end <= 0` ⇒ "there was no region" ⇒ inverse `punch_clear` | deliberately **unchanged**, see below |

`punchInverseFor` is the one sibling I left alone on purpose. Correcting its "no region" test for a negative
before-state would make the inverse `transport.punch_set` with `start=-10`, which the same command family
refuses (`src/core/ControlCommandsPunch.cpp:144`) — undo would then replay a refused command and change
nothing. Degrading to `punch_clear` restores the pristine default, which is what it did before this change and
is strictly better than a refused undo. Making a pre-origin region a first-class, undoable, command-creatable
state is a feature (it needs `punch_set`'s validation, its schema and the commands snapshot to move together),
not this bug fix. Recorded under Other findings.

Realtime: the predicate runs on save/load, in the command handler and in two GUI action enablements — never on
the audio thread. `AudioEngine` only reads the window it was given (`Song::punchChanged` →
`setPunchWindow`, `src/core/Song.cpp:254`). The change adds no allocation, lock, wait, I/O or logging. The only
new work is that `clearPunch()` now emits `punchChanged()` in the case where it used to return early; that
emission is on the control thread and is the same one the non-negative path has always made.

Undo: no command added or changed, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched
and the ControlCommandsSnapshot canary does not move. `transport.punch_set` / `punch_clear` keep their one
Timeline checkpoint each; a checkpoint restore is one step, and it is now honest for a negative region too.

## 4. Regression tests (`tests/src/core/TimelineTest.cpp`)

Three new slots in the existing file for the area, plus two private fixtures
(`negativePunchTimelineElement`, `emptyTimelineElement`):

- `NegativePunchRangeIsPersisted` — loads the finding's element (`punch0pos="-10"`, `punch1pos="0"`, no
  `punchstate`), requires `shouldPersistPunch()`, requires the saved `<timeline>` to carry
  `punch0pos=-10`/`punch1pos=0`/`punchstate=0`, then feeds those three attributes to a fresh `Timeline` and
  requires `[-10, 0)` back, disarmed.
- `RestoringACheckpointDropsANegativePunchRange` — installs the same range, then restores a `<timeline>`
  element with no punch attribute at all (the checkpoint taken before the first punch call) and requires
  `0..0`, disarmed and no longer worth writing.
- `PristineTimelineWritesNoPunchAttributes` — the boundary in the other direction: a fresh timeline writes
  none of the three attributes. It passes before and after the fix; it is there to pin the byte-identity
  contract the fix must not move, not to detect the bug.

Determinism: no timer, no sleep, no thread, no file, no clock. The seam is the public
`SerializingObject::saveState` / `SerializingObject::restoreState` pair
(`include/SerializingObject.h:48-50`) — the same two calls the project writer and the journal checkpoint use —
with the values injected as the literals `-10` and `0`. The observable is the attribute set of the produced
element plus the timeline's own accessors, so the result is identical on every run and every platform.

**State sequence the tests drive**

`NegativePunchRangeIsPersisted`: `disarmed 0..0` → restore(`punch0pos=-10, punch1pos=0`) →
`disarmed -10..0`, `shouldPersistPunch()` true → `saveState` → element carries `-10/0/0` → fresh `Timeline`
restore → `disarmed -10..0`.

`RestoringACheckpointDropsANegativePunchRange`: `disarmed 0..0` → restore(file shape) → `disarmed -10..0` →
restore(element with no punch attribute) → `disarmed 0..0`, `shouldPersistPunch()` false.

## 5. Commands and EXIT codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-245.r1/logs`. No command below was piped.

| step | command | exit | log |
| --- | --- | --- | --- |
| RED build (test only, product unchanged) | `cmake --build build --target TimelineTest -j4` | 0 | `build-1-red.log` |
| RED run | `cd build/tests && ctest -R '^TimelineTest$' --output-on-failure` | **8** | `test-1-red.log` |
| GREEN build (`zene` + the punch family) | `cmake --build build --target zene TimelineTest PunchWindowTest RecordingLatencyTest ArrangerTakePunchTest PianoRollRecordTest -j4` | 0 | `build-2-green.log` |
| GREEN run | `cd build/tests && ctest -R '^TimelineTest$' --output-on-failure` | **0** | `test-2-green.log` |
| family run | `cd build/tests && ctest -R '^(PunchWindowTest\|RecordingLatencyTest\|ArrangerTakePunchTest\|PianoRollRecordTest\|ControlPunchTranscript)$' --output-on-failure` | 0 (5/5) | `test-3-punch-family.log` |
| 4b: capture the product patch | `git diff -- include/Timeline.h > .../logs/fix.patch` | 0 (`EXIT_GIT_DIFF`) | `git-1-diff-and-revert.log` |
| 4b: remove the fix | `git apply -R .../logs/fix.patch` | 0 (`EXIT_GIT_APPLY_REVERSE`) | `git-1-diff-and-revert.log` |
| 4b: RED rebuild (fix reverted) | `cmake --build build --target zene TimelineTest FreezeRegionRepairTest FrozenTakeRoundTwoTest MidiTakeRecordTest MidiTakeReplaceCostTest RecordingLatencyTest SongEmptyLoopRangeTest ArrangerKeysNavigatorTest ArrangerTakePunchTest NStateButtonActivationTest PianoRollRecordTest PunchWindowTest -j4` | 0 | `build-5-red-exact.log` |
| 4b: RED run (fix reverted) | `cd build/tests && ctest -R '^TimelineTest$' --output-on-failure` | **8** | `test-6-red-exact.log` |
| 4b: restore the fix | `git apply .../logs/fix.patch` | 0 (`EXIT_GIT_APPLY`) | `git-2-apply.log` |
| 4b: rebuild with the fix | same 13-target `cmake --build` as above | 0 | `build-6-green-exact.log` |
| 4b: GREEN run (fix restored), 13 tests | `cd build/tests && ctest -R '^(TimelineTest\|PunchWindowTest\|RecordingLatencyTest\|ArrangerTakePunchTest\|PianoRollRecordTest\|FreezeRegionRepairTest\|FrozenTakeRoundTwoTest\|MidiTakeRecordTest\|MidiTakeReplaceCostTest\|SongEmptyLoopRangeTest\|ArrangerKeysNavigatorTest\|NStateButtonActivationTest\|ControlPunchTranscript)$' --output-on-failure` | **0** (13/13) | `test-7-green-exact.log` |
| early gate run | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS` | `gates-1.log` |
| final gate run | same | 0, `RESULT: PASS` | `gates-2-final.log` |

The two runs that carry the 4b proof (`test-6-red-exact.log`, fix reverted):

```
FAIL!  : TimelineTest::NegativePunchRangeIsPersisted() 'timeline.shouldPersistPunch()' returned FALSE. (a region before the origin was treated as the never-punched default)
FAIL!  : TimelineTest::RestoringACheckpointDropsANegativePunchRange() Compared values are not the same
   Actual   (timeline.punchBegin()): -10
   Expected (tick_t{0})            : 0
Totals: 10 passed, 2 failed, 0 skipped, 0 blacklisted, 585ms
EXIT=8
```

Both failures are assertions about the reported behaviour, and the reversed build itself succeeded
(`build-5-red-exact.log`, `EXIT=0`, `[100%] Built target PunchWindowTest`), so the red run is not a build
failure. With the fix restored the same binary selection is `13/13` green, `TimelineTest` included:

```
 6/13 Test #471: TimelineTest .....................   Passed    0.70 sec
100% tests passed out of 13
EXIT=0
```

The final gate table (`gates-2-final.log`):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

The completion check re-runs the same gate script after the commit: `python3 .../submit_check.py <worktree>
new-p8-245` prints `PASS gates (feature_check.py)` and `RESULT: PASS - submit` (`submit-check-2.log`,
`EXIT=0`), with every mechanical row PASS: commits on the branch, working tree clean, the report present,
tests added, gates green.

## 6. No collateral damage

- **Saved data.** The new predicate is a strict superset of the old one (`x > 0 ⇒ x ≠ 0`), so no project state
  that used to be written stops being written, and no state that used to be cleared stops being cleared. A
  project that never punched still writes none of the three attributes — pinned by
  `PristineTimelineWritesNoPunchAttributes` — so its saved bytes are unchanged.
- **Loading.** `loadSettings` is untouched: no new validation, no clamping, no new refusal. Every existing file
  loads exactly as before; the only files whose *next* save differs are the ones that hold a negative region,
  which is the data the bug used to lose.
- **No new limit or check**, so no other caller can be newly refused. `transport.punch_set` still refuses
  `start < 0` (`src/core/ControlCommandsPunch.cpp:144`); its schema and `commands_snapshot.json` are untouched.
- **Wider rebuild.** `include/Timeline.h` is a header, so every target whose sources include it was rebuilt and
  run: `TimelineTest`, `FreezeRegionRepairTest`, `FrozenTakeRoundTwoTest`, `MidiTakeRecordTest`,
  `MidiTakeReplaceCostTest`, `RecordingLatencyTest`, `SongEmptyLoopRangeTest`, `ArrangerKeysNavigatorTest`,
  `ArrangerTakePunchTest`, `NStateButtonActivationTest`, `PianoRollRecordTest`, `PunchWindowTest`, plus the
  `zene` application and `ControlPunchTranscript` (the command-surface driver) — 13/13 pass,
  `test-7-green-exact.log`, `EXIT=0`.

## 7. Files changed

- `include/Timeline.h` — the predicate and a comment that states the invariant (the fix). Registered in
  `tests/upstream-modifications.txt` with its reason.
- `tests/src/core/TimelineTest.cpp` — three regression slots and two fixtures. Registered likewise.
- `tests/upstream-modifications.txt` — the two reason lines for cluster new-p8-245.
- this report.

## Other findings

- `ControlCommandsPunch::punchInverseFor` (`src/core/ControlCommandsPunch.cpp:157-168`) decides "there was no
  region" with `punch_end <= 0`, so the inverse of a `punch_set` performed while the transport held a
  pre-origin region is `punch_clear` rather than a restore of that region. Deliberate here (see section 3): the
  alternative would replay a `punch_set` the same family refuses. If a later unit makes pre-origin regions
  authorable, `punch_set`'s validation, this predicate and the command's schema have to move together.
- No other defect was observed in the punch paths while checking the siblings above.

## Self-check

Answers to `submit_check.py`'s ASK items for this unit, each with the run that shows it.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Reverted: `git diff -- include/Timeline.h > .../logs/fix.patch` (`EXIT_GIT_DIFF=0`) then
   `git apply -R .../logs/fix.patch` (`EXIT_GIT_APPLY_REVERSE=0`, `git-1-diff-and-revert.log`) → rebuild
   (`build-5-red-exact.log`, `EXIT=0`) → `ctest -R '^TimelineTest$' --output-on-failure` →
   **`EXIT=8`**, both new slots fail at assertions about the reported behaviour (`test-6-red-exact.log`).
   Restored: `git apply .../logs/fix.patch` (`EXIT_GIT_APPLY=0`, `git-2-apply.log`) → rebuild
   (`build-6-green-exact.log`, `EXIT=0`) → the same selection plus the 12 related binaries → **`EXIT=0`**,
   `13/13` passed (`test-7-green-exact.log`).
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
   uses)."** No timer, sleep, thread or file. The seam is `SerializingObject::saveState` /
   `SerializingObject::restoreState` (`include/SerializingObject.h:48-50`), the same calls the project writer
   and the journal checkpoint use; the injected values are the literals `-10`, `0` and the arm flag `false`.
   The observables are the serialized attributes and `punchBegin()/punchEnd()/punchEnabled()/punchArmed()`.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
   consistent."** Section 3 lists every reader of `shouldPersistPunch()` (`src/core/Timeline.cpp:122`,
   `src/core/Timeline.cpp:99`, `src/core/ControlCommandsPunch.cpp:217`, `src/gui/editors/SongEditor.cpp:1212`,
   `src/gui/editors/TimeLineWidget.cpp:761`) and the caller that depends on `clearPunch()`'s early return
   (`src/core/Song.cpp:1805`). All of them want "non-default", which is now exactly what the predicate means.
   The one sibling that does not follow automatically, `punchInverseFor`, is explained and left unchanged with
   its reason. `punchArmed()` and the band geometry already handle signed ranges and are untouched.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added
   does not hit other callers that legitimately exceed it."** Section 6: the predicate is a strict superset, so
   every previously-written state is still written and every previously-cleared state is still cleared; the
   loader is untouched; no limit or check was added. `PristineTimelineWritesNoPunchAttributes` pins the
   never-punched byte-identity contract, and `ControlPunchTranscript` (which asserts that a punched session
   saves the three attributes and a never-punched one writes none) passes unchanged.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
   shows it."** Not applicable: the verdict is FIXED. The evidence it is not already fixed is the reverted run
   in item 1 — at the branch HEAD the predicate was `> 0` (`include/Timeline.h:107-109` as it stood) and the
   two slots failed; the evidence it is not a false positive is that the loader installs the range verbatim
   (`src/core/Timeline.cpp:148-149`) and the writer/reset gate on the predicate
   (`src/core/Timeline.cpp:122`, `:99`).
