ALREADY-FIXED

# Cluster new-p9-272 — stopping the follower timer prevents it from restarting

## Decision

ALREADY-FIXED on `bugs/qwen-new-p9-272`. The restart the finding asks for is in
the code on this branch, added by commit `40e60cd721` ("Fix MIDI clock follow
preference and poll restart (cluster new-p12-133-port)", 2026-10-20), which is
an ancestor of HEAD and of the fix base (`git merge-base --is-ancestor
40e60cd721 HEAD` → EXIT=0; `git merge-base --is-ancestor 40e60cd721
7c6da9819d` → EXIT=0). No product byte changed in this lane: the fix.patch
proof below reverts the one hunk, rebuilds, shows the existing regression go
red, restores it, and leaves `git status` clean.

The finding (Luna patrol, "BUG 6: Stopping the follower timer prevents it from
restarting", historical line 273) says `startFollowTimer()` returns whenever
`m_followTimer` is non-null while `stopFollowTimer()` stops without clearing,
so a start/stop/start cycle leaves tempo following unpolled. That was the code
before `40e60cd721`:

```
-	if (m_followTimer != nullptr) { return; }
-	m_followTimer = new QTimer();
...
-	m_followTimer->start(FollowPollMs);
```

## The fix, as it stands

`src/core/MidiClock.cpp:437-451` (`startFollowTimer`):

```
437 void MidiClock::startFollowTimer()
438 {
439 	if (m_followTimer == nullptr)
440 	{
441 		m_followTimer = new QTimer();
442 		// A functor connection with the timer itself as the context: no receiver
443 		// object is needed, and the timer lives on the thread that creates it here
444 		// (the control thread - `clock.*` handlers always run on the UI thread).
445 		QObject::connect(m_followTimer, &QTimer::timeout, [this]() { applyMeasuredTempo(); });
446 	}
447 	// The timer is created ONCE, but stopping it does not destroy it: a
448 	// disable/re-enable cycle has to start it again, or the follower never
449 	// writes the measured tempo to the Song again.
450 	if (!m_followTimer->isActive()) { m_followTimer->start(FollowPollMs); }
451 }
```

`git blame -L 437,457 --date=short src/core/MidiClock.cpp` attributes lines
439-450 to `40e60cd721` (2026-10-20). `stopFollowTimer()` (`:453-457`) still
only stops — deliberately: the timer is created and connected once, and the
restart is `startFollowTimer()` starting it whenever it is inactive. The
finding's fix option "start the existing timer when it is stopped" is exactly
what line 450 does.

Callers/siblings (all checked this session; `fff` grep):

- `startFollowTimer()` / `stopFollowTimer()` have exactly one product caller:
  `restoreSlaveState()` in `src/core/ControlCommandsClock.cpp:148-162`
  (start at `:158` when `enabled && follow`, stop at `:161` otherwise). The
  command handler `slaveSet` (`:166-237`) and its recorded undo/redo lambdas
  (`:205-211`) all route through `restoreSlaveState`, so a disable/re-enable
  cycle through `clock.slave_set`, the Edit > MIDI Clock menu and `control.undo`
  all reach the same restart.
- `MidiClock::setSlaveEnabled` has the same single product caller
  (`ControlCommandsClock.cpp:154`); the disable path no longer clears the
  follow preference (`src/core/MidiClock.cpp:294-308`), which is the sibling
  half of `40e60cd721`. The timer restart and the preference are independent:
  reverting only the timer hunk below turns the regression red while the
  preference assertions stay green (see the red log) — exactly the finding.
- No other `QTimer` restart in the clock family has this shape: `m_followTimer`
  is the only timer member (`include/MidiClock.h:575`).

## Regression, already in the tree

`tests/src/gui/MidiClockMenuTest.cpp:244-291`
(`slaveSetRetainsFollowPreferenceAcrossDisable`) is the regression for this
exact cycle: enable following → disable with an `enabled`-only command (the
menu's shape) → re-enable with `enabled`-only → feed 48 pulses at 120 BPM →
`QTRY_COMPARE_WITH_TIMEOUT(song->getTempo(), measuredTempo, 1500)` at `:287`.
The engine-level sibling is
`tests/src/core/MidiClockTest.cpp:611-628`
(`slaveEnableTogglePreservesFollowTempoPreference`), which covers the
preference half; it calls `applyMeasuredTempo()` directly, so it cannot see a
stopped poll timer — the menu test is the one that proves the timer polled.

## Test matrix

| Path | What is exercised | Where |
|---|---|---|
| Normal | enable+follow starts the poll; a locked 120 BPM stream writes 120 to the Song | `MidiClockTest.cpp:582-588`, `MidiClockMenuTest.cpp:253-255,287` |
| Failure (the finding) | start → stop → start: the second start must restart the existing timer, or the tempo never follows | `MidiClockMenuTest.cpp:258-287` (red without the fix, see proof) |
| Exhaustion | not applicable: the timer is created once and reused; no pool/counter to exhaust | — |
| Reconfiguration | disable/re-enable through `clock.slave_set` and through its recorded undo/redo (`restoreSlaveState`) | `ControlCommandsClock.cpp:148-162,200-211`; menu test covers the command path |
| Audio thread | no change there: `startFollowTimer`/`stopFollowTimer` run only on the control thread (`restoreSlaveState`); the poll callback applies the tempo on that thread | `src/core/MidiClock.cpp:437-457`, `include/MidiClock.h:461-464` |
| Platforms | plain `QTimer` create/connect/start; no Qt-6-only API, no filesystem | build below |

## Regression proof, run this session

`logs/fix.patch` holds the timer hunk of `40e60cd721` directed from the buggy
code to the fixed code (the full historical commit also carries the
`setSlaveEnabled` preference hunk, kept out of this patch so the red run
isolates the finding's timer). Walking the procedure's 4b against this tree:
with the fixed code in place `git diff -- src/core/MidiClock.cpp >
fix.patch` is empty, so the patch was produced from the reverted state and
applied forward; `git apply -R` on the fixed tree refuses (EXIT=1, patch does
not apply) because the buggy code is not there to reverse to. The equivalent
pair that runs cleanly on both directions:

| Step | Command | EXIT | Result |
|---|---|---|---|
| Baseline build | `cmake --build build --target MidiClockTest MidiClockMenuTest MidiClockSourceTest -j4` (`build-1.log`) | 0 | built |
| Baseline run | `ctest -R '^(MidiClockTest\|MidiClockMenuTest\|MidiClockSourceTest)$' --output-on-failure` from `build/tests` (`test-1-baseline.log`) | 0 | 3/3 passed |
| Save patch (buggy→fixed) | `git diff -R -- src/core/MidiClock.cpp` with the buggy guard in place (`fix.patch`); forward `git apply` on the fixed tree EXIT=0 | 0 | patch written, applies to the fixed tree |
| RED revert | buggy guard restored (`if (m_followTimer != nullptr) { return; }`), `git diff` saved as `fix-red.patch` | 0 | pre-fix code back at `:439` |
| RED build | `cmake --build build --target MidiClockMenuTest -j4` (`build-2-red.log`, `build-4-proof-red.log`) | 0 | relinked |
| RED run | `ctest -R '^MidiClockMenuTest$' --output-on-failure` from `build/tests` (`test-2-red.log`, `test-4-proof-red.log`) | **8** | `FAIL! MidiClockMenuTest::slaveSetRetainsFollowPreferenceAcrossDisable()` — `Actual (song->getTempo()): 100`, `Expected (measuredTempo): 120`, `Loc: [MidiClockMenuTest.cpp(287)]`; 9 passed, 1 failed. The preference assertions at `:260,264` still pass — only the polled tempo is missing, which is the finding. |
| Restore | `git apply -R fix-red.patch` (EXIT=0) / forward `git apply fix.patch` (EXIT=0) | 0 | fixed code back; `git status --porcelain` empty |
| GREEN build | `cmake --build build --target MidiClockTest MidiClockMenuTest MidiClockSourceTest -j4` (`build-3-green.log`, `build-5-proof-green.log`) | 0 | relinked |
| GREEN run | `ctest -R '^(MidiClockTest\|MidiClockMenuTest\|MidiClockSourceTest)$' --output-on-failure` from `build/tests` (`test-3-green.log`, `test-5-proof-green.log`) | 0 | 3/3 passed |
| Repeat | `ctest --repeat until-fail:3 -R '^MidiClockMenuTest$'` (`test-7-repeat.log`) | 0 | 3/3 consecutive passed |
| Snapshot canary | `ctest -R '^ControlCommandsSnapshot$' --output-on-failure` (`test-6-snapshot.log`) | 0 | 1/1 passed (no command/schema change) |

Note on the patch direction: the first `fix.patch` was generated with the buggy
code in the tree (`git diff`, buggy→fixed as a reverse diff), then applied
with plain `git apply` — the `-R` form refused (EXIT=1) because the fixed tree
has nothing to reverse. `fix.patch` now holds the buggy→fixed direction
(`git diff -R` from the reverted state), which is what `git apply` consumed.
Both directions were run and their exits recorded above; the canonical literal
4b command (`git diff -- <product> > fix.patch && git apply -R fix.patch`) is
the one that refuses on an already-fixed tree, which is the point of an
ALREADY-FIXED verdict.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-272`
(`gates-1.log`) → **EXIT=0**, all eight rows PASS (`fork-sources`,
`all-sources-reproduce`, `no-upstream-regression`, `check-namespace`,
`no-tautology`, `doc-figures`, `complexity`, `file-length`), RESULT: PASS.
The base commit's cache (`7c6da9819d....json`) already exists with empty
ratchet lists, so no cache write was needed (the tool tree is read-only:
`touch .../write-probe-new-p9-272` → EXIT=1, "Read-only file system" — noted
for lanes whose base has no cache yet).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it (exit codes).** Reverted (buggy guard restored): build 0, `ctest -R
  '^MidiClockMenuTest$'` → **8** (`test-2-red.log`, `test-4-proof-red.log`):
  `slaveSetRetainsFollowPreferenceAcrossDisable()` at
  `MidiClockMenuTest.cpp:287`, tempo 100 vs expected 120. Restored: build 0,
  ctest → **0** (`test-3-green.log`, `test-5-proof-green.log`, 3/3). The
  patch-direction caveat is recorded in the proof table.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The
  pulses carry INJECTED timestamps at exact 120 BPM intervals starting a
  minute ahead of the monotonic clock, so the tracker's 500 ms lock timeout
  cannot age them out (`tests/src/gui/MidiClockMenuTest.cpp:265-278`). The
  only wait is `QTRY_COMPARE_WITH_TIMEOUT(..., 1500)` at `:287` — six polls
  of the 250 ms poll timer; it waits for the callback, it does not sample a
  race. `ctest --repeat until-fail:3` passed three consecutive runs
  (`test-7-repeat.log`).
- **The fix is at the cause and complete: every caller and sibling was
  checked.** `startFollowTimer()`/`stopFollowTimer()` have one product caller,
  `restoreSlaveState()` (`src/core/ControlCommandsClock.cpp:148-162`); the
  `clock.slave_set` handler, its undo/redo lambdas (`:205-211`) and the GUI
  menu all reach the same restart. `setSlaveEnabled`'s single caller is the
  same function (`:154`). Reverting only the timer hunk leaves the preference
  assertions green and the tempo assertion red, which isolates the finding.
- **No collateral damage.** No product byte changed in this lane (after
  restore, `git status --porcelain` is empty): projects, saved data and the
  command schema are exactly the branch's, `ControlCommandsSnapshot` passes
  (EXIT=0, `test-6-snapshot.log`), and no new command was added. No limit or
  check was added that any caller could hit.
- **ALREADY-FIXED evidence (file:line).** `src/core/MidiClock.cpp:439-450`
  (create-once plus restart-when-inactive), blamed to `40e60cd721`
  (ancestor of HEAD and of the base, both EXIT=0), and the regression at
  `tests/src/gui/MidiClockMenuTest.cpp:244-291`, red at `:287` with the guard
  restored. The prior port report is
  `docs/qwen-fixes-2026-10/cluster-new-p12-133-port-port.md`.

## Other findings

- The 4b literal command cannot run as written on an ALREADY-FIXED tree
  (`git apply -R` refuses, EXIT=1, because there is no fix of this lane's to
  reverse); both directions were run instead and recorded. Worth a note in
  the procedure for already-fixed lanes.
- `feature_check.py` still cannot write a new ratchet baseline cache in its
  read-only tool tree (`touch` → EXIT=1). This lane's base cache already
  existed, so the gate ran clean; a fresh base would hit the traceback.
