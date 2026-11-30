FALSE-POSITIVE

new-p22-65: "range.set does not reject an inverted range" (`src/core/ControlCommandsRange.cpp:147`)

## Decision

The stated effect cannot happen. `ArrangerRange::set` orders the two ends, so an inverted `range.set`
is stored as the ordered range; `start == end` is stored inactive, and every range edit refuses an
inactive range. Ordering - not a rejection - is the contract here: the arranger's own range drag sends
`start > end` on purpose when the user drags right to left. Adding the finding's `start < end` refusal
would break that drag and an existing test. No product code changed.

## Evidence (file:line, read this session)

- **`set()` orders the ends; no inverted range is ever stored.**
  `src/core/ArrangementEdits.cpp:531-539`:
  `m_start = std::max<tick_t>(0, std::min(start, end));` (:533) and
  `m_end = std::max<tick_t>(0, std::max(start, end));` (:534).
  The only other writer of the ends is `clear()` (:542-543, both 0); the header declares
  `m_start`/`m_end` private with `set`/`clear` as the only mutators (`include/ArrangementEdits.h:216-217`,
  members at :224-225).
- **The finding's line is `setRange`'s call, and it is the only route into `set` from the command.**
  `src/core/ControlCommandsRange.cpp:137-150`; the call is at :147-148. Whatever it passes, `set()`
  stores an ordered range, so `range.get` reports ordered ends immediately afterwards.
- **An empty range is refused by every edit.** `active()` is `m_end > m_start`
  (`include/ArrangementEdits.h:208`). `beginEdit` refuses an inactive range
  (`src/core/ControlCommandsRange.cpp:105-113`) and `range.split`, `delete`, `crop`, `fade`,
  `insert_time`, `paste` and `duplicate` all enter through it; `range.copy` (:299) and
  `range.consolidate` (:367) check `active()` themselves and refuse. So `start == end` reaches no edit.
- **Negative ticks cannot reach `set`.** `range.set`'s schema uses `tickProperty()` for both ends
  (`src/core/ControlCommandsRange.cpp:545-547`), which is `integerProperty(0, 0x7fffffff)`
  (`src/core/ControlVocabulary.cpp:117-120`), and arguments are validated before the handler
  (`src/core/ControlRegistry.cpp:255-256`). Both ends are in `[0, INT_MAX]`, so the min/max above is
  exact - no clamp or overflow path.
- **Ordering is the intended contract, not a missing rejection.** The arranger's range drag invokes
  `range.set` in drag order, `start = tickAt(m_from.x())` and `end = tickAt(to.x())`
  (`src/gui/ArrangerOverlays.cpp:250-251`), so a right-to-left drag sends `start > end` and relies on
  the normalisation. `tests/src/core/RangeEditsTest.cpp:206-220` asserts it: `range.set` 2 bars -> 1 bar
  returns ok, `range.get` reports start 1 bar / end 2 bars (:210-211), the default `range.insert_time`
  length is one bar (:214), and `range.set` with equal ends leaves `range.insert_time` Refused (:219-221).
- **The other internal re-set is ordered too:** `range.duplicate` calls
  `ArrangerRange::instance().set(range.end(), range.end() + length, ...)`
  (`src/core/ControlCommandsRange.cpp:359`).
- **The range is interface state, not saved data** (`include/ArrangementEdits.h:199-201`), so no saved
  project can carry an inverted range either.

The adjacent cluster `new-p22-63` reached the same conclusion about the same normalisation from
`range.insert_time`'s side (`docs/qwen-fixes-2026-10/cluster-new-p22-63.md`).

## The existing test does catch the ordering's removal

`tests/src/core/RangeEditsTest.cpp:206` `insertTimeDefaultLengthIsNeverNegative` already pins the
behaviour, so no duplicate test was added. To prove it is not vacuous I removed the ordering from
`ArrangerRange::set` (mutation only, reverted below): the test FAILS, and restoring the two lines makes
it PASS.

- RED: `FAIL! : RangeEditsTest::insertTimeDefaultLengthIsNeverNegative() Compared values are not the
  same. Actual: 384, Expected (Bar): 192. Loc: [../../tests/src/core/RangeEditsTest.cpp(210)]`,
  `Totals: 2 passed, 1 failed` (`logs/test-3-red-mutation.log`, EXIT 1).
- GREEN after restore: `PASS : RangeEditsTest::insertTimeDefaultLengthIsNeverNegative()`,
  `Totals: 3 passed, 0 failed` (`logs/test-4-green-restored.log`, EXIT 0).

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-65.r1/logs/`. All commands run in the
worktree unless the row says `build/tests`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Baseline build | `cmake --build build --target RangeEditsTest -j4` | 0 | build-1-baseline.log |
| Baseline ctest family | `cd build/tests && ctest -R RangeEditsTest --output-on-failure` | 0 (1 test passed) | test-1-baseline.log |
| Baseline function | `./RangeEditsTest insertTimeDefaultLengthIsNeverNegative` (in build/tests) | 0 (3 passed, 0 failed) | test-2-baseline-function.log |
| Mutation | edit `src/core/ArrangementEdits.cpp:533-534` to `m_start = start; m_end = end;`, `git diff -- src/core/ArrangementEdits.cpp > logs/mutation-drop-ordering.patch` | 0 | mutation-drop-ordering.patch |
| Mutation build | `cmake --build build --target RangeEditsTest -j4` | 0 | build-2-mutation.log |
| RED | `./RangeEditsTest insertTimeDefaultLengthIsNeverNegative` (in build/tests) | 1 | test-3-red-mutation.log |
| Restore | `git apply -R .../logs/mutation-drop-ordering.patch` | 0 | restore-mutation.log |
| Restore build | `cmake --build build --target RangeEditsTest -j4` | 0 | build-3-restored.log |
| GREEN | `./RangeEditsTest insertTimeDefaultLengthIsNeverNegative` (in build/tests) | 0 | test-4-green-restored.log |
| GREEN ctest family | `cd build/tests && ctest -R RangeEditsTest --output-on-failure` | 0 (1 test passed) | test-5-ctest-restored.log |
| Gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (8 rows PASS) | gate-1-feature-check.log |
| Gates after the report commit | same command | 0 (8 rows PASS) | gate-2-feature-check.log |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-65` | 0 (`RESULT: PASS - submit`, no FAIL) | submit-check-1.log |

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  There is no product change to revert: this verdict is FALSE-POSITIVE and no `src/`, `include/` or
  `plugins/` file is touched. The equivalent proof is the mutation: removing the ordering in
  `ArrangerRange::set` makes the existing test FAIL (test-3-red-mutation.log, EXIT 1,
  `RangeEditsTest.cpp(210)`, actual 384 vs expected 192), and restoring it makes the test PASS
  (test-4-green-restored.log, EXIT 0, 3 passed). A new test would have duplicated
  `insertTimeDefaultLengthIsNeverNegative`, so none was added.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses fixed ticks
  (`Bar = 192`) and the existing fixture (`init()` clears the project, creates one 3-bar clip and sets
  the range 1..2 bars), then drives `ControlRegistry::invoke` synchronously. No timers, threads or
  audio thread are involved.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and
  stays consistent.** No fix. Every writer of the range ends was checked: `ArrangerRange::set`
  (ArrangementEdits.cpp:531-539), `clear()` (:542), `range.duplicate` (ControlCommandsRange.cpp:359,
  ordered ends), and the arranger drag (ArrangerOverlays.cpp:250-251, drag order, normalised by `set`).
  Every reader that acts on the range checks `active()` or goes through `beginEdit`
  (ControlCommandsRange.cpp:105-113, :299, :367). They are consistent because the single writer
  `set()` orders the ends.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers that legitimately exceed it.** No product file changed. The range is
  interface state and is not saved with the project (ArrangementEdits.h:199-201), so no project file
  behaviour changes. The check the finding proposes would have rejected the arranger's right-to-left
  drag (ArrangerOverlays.cpp:250-251) and failed the asserted normalisation
  (RangeEditsTest.cpp:206-220) - which is why it was not added.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it.** `src/core/ArrangementEdits.cpp:533-534` (ends ordered), `include/ArrangementEdits.h:208`
  (`active()` is `m_end > m_start`), `src/core/ControlCommandsRange.cpp:105-113` (inactive range refused),
  `src/gui/ArrangerOverlays.cpp:250-251` (drag order is intentional),
  `tests/src/core/RangeEditsTest.cpp:206-220` (asserted contract).

## Other findings

- `range.set` keeps duplicate track ids (`ids.append` at `src/core/ControlCommandsRange.cpp:145`, no
  dedup); already reported as cluster `new-p10-59`. Not touched here.
- No other problems were noticed in the files this job read.
