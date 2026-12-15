FIXED

# cluster new-p18-52 — MCU bank buttons moved from a bank the track list had outgrown

## Verdict

**REAL — the Mackie Control surface's bank and channel buttons computed their next bank from the raw
`m_bank`, while every read of the bank (strips, `bank()`, `state()`) clamps it to the tracks that
exist now.** The defect was still on this branch at base `34b5e30a2`.

### Evidence (the code this worktree had, before the fix)

- `src/core/McuSurface.cpp:127-132` — `setBank()` is the only writer of `m_bank`, and it clamps what
  it stores to `[0, bankable().size() - 1]` only *at the moment of the write*.
- `src/core/McuSurface.cpp:139-145` — `bankedFirst()` re-clamps `m_bank` for **reads**, because the
  track list can shrink under it ("tracks deleted, a folder unlinked"). `bank()` (`:134-137`),
  `stripTrack()` (`:147-153`) and `state()` (`:323`) all read through it.
- `include/McuSurface.h:75-76` states the contract: `bank()` is "the first strip's index among the
  bankable tracks, **as clamped to the tracks that exist now**".
- `src/core/McuSurface.cpp:209-225` — the buttons did not use that number. `applyBank()` computed
  `setBank(std::clamp(m_bank + offset, 0, lastPage))` at `:218` and `setBank(m_bank ± 1)` at
  `:221-222` from the **raw** `m_bank`.

Reproduction by arithmetic, exactly the finding's `when`: 10 tracks, `setBank(9)` stores 9. Delete 8
tracks: `bankable().size()` is 2, so `bank()` reports 1 while `m_bank` stays 9. Channel Left then runs
`setBank(8)`, which `setBank` clamps to 1 — the bank the strips already show — so the press visibly
does nothing. Bank Left had the same cause with a wider track list (the second new test's setup): 20
tracks, `setBank(19)`, delete 10, so `bank()` is 9 and `lastPage` is 8; Bank Left ran
`setBank(clamp(19 - 8, 0, 8)) = 8`, one track back instead of a page to 1.

The earlier cluster-5123 fix (`docs/bunny-fixes-2026-10-05/core/batch-19.md`, commit `df86a54db`)
clamped the read path only (`bankedFirst()`), which is why the buttons still used the stale value
here. That is the residue this fix closes; it is not an already-fixed defect.

## Fix

`src/core/McuSurface.cpp:209-228`: `applyBank()` resolves the starting point once —

```cpp
const int first = bank();          // src/core/McuSurface.cpp:214
```

— and every button of the family moves from it: Bank Left/Right (`:222`) and Channel
Left/Right (`:225-226`). All four are the same cause (a step computed from a bank the deleted tracks
left behind), so all four are fixed together; the finding names the family ("bank-button movement"),
and leaving half of it on `m_bank` would leave the sibling inconsistent.

Nothing outside the stale case changes: while `m_bank` is inside the track list, `bank()` *is*
`m_bank`, so every in-range press behaves exactly as before (the existing page-boundary, undo,
master-fader and rec-routing tests all still pass). `m_bank` is still what the user set, `setBank` is
still its only writer, and `bankedFirst()` still leaves it alone for reads.

No new control command, no undo step (the bank is device state:
`src/core/ControlReversibilityTableCustomisation.cpp:142` documents `surface.mcu_bank` as
not-mutating), no change to the save format, and no new work on the MIDI/audio thread: `apply()` runs
only from `sendFeedback()` on the UI thread, while `processInEvent()` (`src/core/McuSurface.cpp:155-165`)
still just decodes and pushes into the lock-free `m_inbox`.

## Test matrix

| path | case | where | result |
| --- | --- | --- | --- |
| normal | pages stay on 8-track boundaries with 10 tracks; `surface.mcu_bank` still pages | existing `bankButtonsStayOnEightTrackPageBoundaries`, `aSurfaceDrivesTheSongsTracks` | pass before and after |
| failure (the bug) | bank 9 with 10 tracks, delete 8, Channel Left must move to 0 and show the first remaining track | new `bankButtonsMoveFromTheBankTheStripsShow` (`tests/src/core/McuSurfaceTest.cpp:200`) | FAIL without the fix, pass with it |
| failure (sibling) | bank 19 with 20 tracks, delete 10, Bank Left must land on 1 (nine minus a page), not 8 | new `bankPageButtonsMoveFromTheBankTheStripsShow` (`tests/src/core/McuSurfaceTest.cpp:228`) | FAIL without the fix, pass with it |
| exhaustion | two Channel Right presses at the last track cannot walk past it | new test 1 (`bank() == 1` after both) | pass |
| exhaustion | no bankable tracks: `bank()` is 0 and a fader-touch input cannot corrupt it | existing `invalidFaderTouchDoesNotCorruptTheBank` | pass |
| reconfiguration | the bank follows the track list after a deletion without moving by itself | existing `theBankFollowsTheTrackList` | pass |
| audio thread | `apply()` runs only on the UI thread (`sendFeedback()` drains `m_inbox`); `processInEvent()` still only decodes and pushes | code read, path untouched | no allocation/free/lock added |
| build/platforms | `std::clamp` and `int` only, no Qt-6-only API; the file is a fork source (`tests/fork-sources.txt:2168`) | gates `fork-sources`, `no-upstream-regression` | PASS |

The tests drive the surface through `McuSurface::apply()`, the same entry the UI-thread feedback timer
uses, and create/delete real instrument tracks; they use no wait, sleep or timer.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-52.r1/logs`. Builds ran with the
target names shown, `-j4`; tests ran from `build/tests` with `ctest`.

Baseline (before any edit; the test binary had to be built first):

```
cmake --build build --target McuSurfaceTest -j4            -> build-1.log   EXIT=0
ctest -R '^McuSurface' --output-on-failure                -> test-1.log    EXIT=8   (McuSurfaceFeedbackTest "Not Run": its binary was not built)
cmake --build build --target McuSurfaceFeedbackTest -j4    -> build-2.log   EXIT=0
ctest -R '^McuSurface' --output-on-failure                -> test-2.log    EXIT=8   (baseline: McuSurfaceTest passed; McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute FAILed — pre-existing, see Other findings)
```

RED (new tests, product code unchanged):

```
cmake --build build --target McuSurfaceTest -j4           -> build-3.log   EXIT=0
ctest -R '^McuSurfaceTest$' --output-on-failure           -> test-3.log    EXIT=8
   FAIL! McuSurfaceTest::bankButtonsMoveFromTheBankTheStripsShow()  Actual (surface->bank()): 1  Expected (0): 0   [McuSurfaceTest.cpp:217]
   FAIL! McuSurfaceTest::bankPageButtonsMoveFromTheBankTheStripsShow()  Actual (surface->bank()): 8  Expected (1): 1  [McuSurfaceTest.cpp:242]
   Totals: 11 passed, 2 failed, 0 skipped, 0 blacklisted
```

GREEN (with the fix):

```
cmake --build build --target McuSurfaceTest zene -j4      -> build-4.log   EXIT=0
ctest -R '^McuSurfaceTest$' --output-on-failure           -> test-4.log    EXIT=0   (1/1 passed)
ctest -R '^McuSurface' --output-on-failure                -> test-5.log    EXIT=8   (McuSurfaceTest passed; the only FAIL is the pre-existing McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute, identical to test-2.log)
```

Step 4b — the same tests against the product change removed:

```
git diff -- src/core/McuSurface.cpp > .../logs/fix.patch                 EXIT=0   (30 lines)
git apply -R .../logs/fix.patch                                          EXIT=0   (reverse-apply.log)
cmake --build build --target McuSurfaceTest -j4            -> build-5.log   EXIT=0
ctest -R '^McuSurfaceTest$' --output-on-failure           -> test-6.log    EXIT=8   (both new tests FAIL; same two messages)
git apply .../logs/fix.patch                                             EXIT=0   (reapply.log)
cmake --build build --target McuSurfaceTest zene -j4       -> build-6.log   EXIT=0
ctest -R '^McuSurfaceTest$' --output-on-failure           -> test-7.log    EXIT=0   (1/1 passed)
```

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   -> feature-check.log
fork-sources            PASS  exit 0
all-sources-reproduce   PASS  exit 0
no-upstream-regression  PASS  exit 0
check-namespace         PASS  exit 0
no-tautology            PASS  exit 0
doc-figures             PASS  exit 0
complexity              PASS  no new item in your files
file-length             PASS  no new item in your files
RESULT: PASS   EXIT=0  (unpiped)
```

Re-run on the final tree, after this report's last edit (`feature-check-2.log`): the same eight gates
PASS, `RESULT: PASS`, unpiped EXIT=0.

## Self-check

Answers, in the order `submit_check.py` asks them.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Reverted: `git apply -R .../logs/fix.patch` EXIT=0, rebuild EXIT=0, `ctest -R '^McuSurfaceTest$'`
   **EXIT=8** (`test-6.log`: `bankButtonsMoveFromTheBankTheStripsShow` actual bank 1, expected 0;
   `bankPageButtonsMoveFromTheBankTheStripsShow` actual 8, expected 1). Restored:
   `git apply .../logs/fix.patch` EXIT=0, rebuild EXIT=0, same command **EXIT=0** (`test-7.log`).
   The same RED was seen before any product edit (`test-3.log` EXIT=8) and GREEN after the fix
   (`test-4.log` EXIT=0). The assertions are on the values the bug produced, and the tests drive the
   same `McuSurface::apply()` entry the surface's UI-thread feedback timer uses.
2. **"Deterministic: no wall-clock timing, sleeps or races (name the seam or injected values)."**
   The seam is the public `McuSurface::apply(const mcu::Input&)` (`include/McuSurface.h:85`), fed
   with constructed `mcu::Input{kind, strip, value, pressed}` values
   (`{mcu::Kind::ChannelLeft, -1, 0, true}`, `{mcu::Kind::BankLeft, -1, 0, true}`, …), plus an
   injected track list built with `Track::create` and shrunk with `delete made.takeLast()`. There is
   no `qWait`, `QTest::qWait`, timer, deadline, sleep or clock read in either test, no event-loop
   spin, and no threading: the surface is created with `McuSurface::connect(QString(), QString())`
   (no MIDI ports) and the feedback timer never runs because the test functions do not spin an event
   loop. Every expectation is an exact integer comparison.
3. **"The fix is at the cause and complete: every caller and sibling checked and consistent."**
   Cause: the button's next bank was computed from the unclamped `m_bank`. `applyBank()` now resolves
   `const int first = bank()` (`src/core/McuSurface.cpp:214`) and all four of its cases move from it:
   Bank Left/Right (`:222`) and Channel Left/Right (`:225-226`) — the whole family, each covered by a
   test. Callers/writers: `setBank()` (`:127-132`) is the only writer of `m_bank`, `bankedFirst()`
   (`:139-145`) and `applyBank()` the only readers; `bank()`, `stripTrack()`, `state()` already read
   through `bankedFirst()`. The other entry into the bank, the `surface.mcu_bank` command
   (`src/core/ControlCommandsMcu.cpp:120-122`), already goes through the clamping `setBank()` and is
   re-tested unchanged by `aSurfaceDrivesTheSongsTracks`. No header change, so no extra rebuild
   targets; `zene` and `McuSurfaceTest` were both rebuilt (`build-4.log`, `build-6.log`).
4. **"No collateral damage: old projects and saved data load as before; any limit or check you added
   does not hit other callers that legitimately exceed it."**
   No limit or check was added or tightened: `setBank()`'s clamp, the `lastPage` computation and every
   range are untouched, so no other caller can be newly rejected. Nothing is serialised: the bank is
   device state, not project state (`src/core/ControlReversibilityTableCustomisation.cpp:142`), and no
   save/load, undo-journal or command-schema code is touched, so old projects load exactly as before.
   For any `m_bank` inside the current track list `bank() == m_bank`, so the fix changes nothing
   outside the stale case — the six pre-existing tests in the same binary pass before and after
   (`test-2.log` vs `test-5.log`), including the 8-track page-boundary test, the undo test and the
   rec-routing test.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it."** Not applicable:
   the verdict is FIXED. For completeness, the residue that made it real is
   `src/core/McuSurface.cpp:209-225` at base `34b5e30a2` (raw `m_bank` in the three `setBank` calls)
   while the read path was already clamped at `:139-145`.

Further checks:

- **No skip and no weakened check:** no `QSKIP`, `QEXPECT_FAIL` or disabled case was added; no
  existing assertion was changed. `git diff -- tests/` is additions only (50 lines, 0 deletions).
- **Realtime / undo / commands:** no control command was added or changed; no undo step is created
  (the bank is device state); the MIDI-thread path (`processInEvent`, `:155-165`) is untouched and
  `applyBank()` runs only on the UI thread, so nothing new allocates, frees, locks, waits or logs on
  a realtime thread.
- **Registration:** `tests/fork-sources.txt:2168` already lists `src/core/McuSurface.cpp`; the gate
  reports `fork-sources PASS` and `no-upstream-regression PASS`. `tests/CMakeLists.txt:1018` already
  registers `McuSurfaceTest.cpp`.
- **Family baseline:** `McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute` fails on this machine
  **before** this change too (`test-2.log`, taken on the untouched tree) with
  `'recorder.track(route).isArmed()' returned FALSE` at `tests/src/core/McuSurfaceFeedbackTest.cpp:135`.
  The failure is identical after the fix (`test-5.log`), so it is not caused or masked by this change;
  it is left alone (see Other findings).
- **Verification stated honestly:** `git status` is clean after the commit; nothing was pushed or
  merged. Local TSan does not run on this box; the change adds no shared state, so there is no race to
  reason about beyond the existing UI-thread-only `apply()`.

## Other findings

- `McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute` fails on the untouched tree
  (`test-2.log`) and identically after the fix (`test-5.log`):
  `'recorder.track(route).isArmed()' returned FALSE` at `tests/src/core/McuSurfaceFeedbackTest.cpp:135`.
  A pre-existing, unrelated arm-route failure on this machine; not touched here.
- `McuSurfaceFeedbackTest` had never been built in this build tree, so the first family run reported
  it "Not Run" (`test-1.log`); `build-2.log` built it and `test-2.log` is the real baseline.
