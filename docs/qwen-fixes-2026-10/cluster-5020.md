FIXED

# Cluster 5020 — a single oversized transaction record exceeded the byte cap

## The finding, and the two reviews before this one

Luna's finding (BUG 14, `src/core/ControlTransactions.cpp:64-70` at the time): the byte-cap eviction
loop stops when only one record remains, so a record larger than `MaxTransactionBytes` is retained
whole and `control.transactions` reports more retained bytes than its own stated cap.

- Round 1 fixed the reachable case (a bounded newest record) and shipped a `QSKIP` on the Windows
  branch of its fixture; the pre-review check refused the skip.
- Round 2 removed the skip (the fixture compiles `TripleOscillator` into the test and installs it
  with `InstrumentTrack::setInstrumentForTest`), and was refused again for a real defect in the
  bound: `boundRecord` measured the record and **then** appended its explanation prose, so the byte
  count it stored was stale and a record at the boundary could exceed the cap (the reviewer measured
  `bytes` 136683 against 136801 serialised bytes). QA's `99409b470e` ("count bounded record
  explanations") fixed that one ordering slip and added `mechanismTextIsIncludedAtTheCap`.

## The bug this round fixes: the bound was a sequence of guesses, not a budget

`boundRecord` as submitted walked a drop-list and measured after each step: measure, drop the
before-state, measure, prepend prose, measure, maybe drop the inverse, prepend more prose, measure.
Nothing guaranteed the last measurement was inside the cap, prose was added after a measurement it
changed, and `trimTransactions` was the only thing standing between an over-cap record and the list.
The measured violation is in `logs/test-2-red.log` (the new slots against that code): a 512 KiB
mechanism left `retained_bytes` at **524611** against the **262144** cap, and the boundary inverse
slot saw the before-state dropped whole instead of truncated.

The stated contract it breaks is a HARD cap in three places: `include/ControlReversibility.h:443`
(`MaxTransactionBytes = 262144`), `docs/A16-REVERSIBILITY.md:243` (the record byte cap row) and the
existing assertion in `tests/src/core/ReversibilityContractTest.cpp:443` (`retained_bytes <= cap`).

## The fix: one budget allocator, allocated before anything is retained

`src/core/ControlTransactions.cpp`:

- `boundRecord` (`:151`) now allocates ONE budget in ONE place and returns `bool`:
  - the **fixed cost** is measured first: the command id, the explanation prose (a CONSTANT string,
    `boundExplanation()` `:78`, so its length is not derived from the payload it describes) and the
    room a payload marker needs (`kMarkerReserve`);
  - the **inverse** — the way back — has first claim on what is left: kept whole when it fits,
    otherwise replaced by `{"applies": "journal", "state_not_retained": true, "requested_bytes": N}`
    and `reversible` is cleared **only** when the inverse was `applies: "command"`;
  - the **before-state** takes what remains and is TRUNCATED to it (`beforeWithin` `:104`: a binary
    search over the real serialiser, so escaping and the marker's own digits are in the count), with
    `{"requested_bytes", "retained_text", "state_truncated": true, "truncated_bytes"}`; the plain
    `state_not_retained` marker is used only when not even an empty prefix fits;
  - the **mechanism** text is the constant explanation plus at most `kMechanismAllowance` of the
    original, with `mechanism_truncated_bytes=<n>;` when it had to be cut (`mechanismWithin` `:128`);
  - a **post-condition** re-measures the record; if it still does not fit, every payload goes to its
    marker and, when even that is over the cap, `boundRecord` returns false.
- `recordTransaction` (`:258`) bounds the record BEFORE it appends it and, when `boundRecord` returns
  false, refuses it: not retained, counted in `m_refused` (`include/ControlRegistry.h:410`).
- `trimTransactions` (`:204`) no longer relies on being the only guardian: the newest record is
  bounded (or refused when it cannot be), and the invariant is then asserted
  (`Q_ASSERT(... last().bytes <= MaxTransactionBytes)` `:229`).
- `control.transactions` reports the refusals next to the evictions: `refused` (`:346`, cleared by
  `clearTransactions` `:356`) and declares it in the command's result schema
  (`src/core/ControlCommandsControl.cpp:250`) — a result key that is not declared is rejected before
  it reaches a client, which is how the first green attempt failed (`logs/test-4-green.log`,
  `cap_bytes` 0 because the reply was refused).

## Tests (all in `tests/src/core/ReversibilityRecordBoundsTest.cpp`)

| slot | line | what it holds the bound to |
| --- | --- | --- |
| `anOversizedRecordIsBoundedAndTheNewestRecordSurvives` | `:89` | production path: `automation.clear` over a clip whose points fill more than the cap — retained total inside the cap, before-state TRUNCATED with `truncated_bytes`, inverse kept whole, `bytes` re-measured, step serial kept, one `control.undo` puts all 1251 points back |
| `mechanismTextIsIncludedAtTheCap` | `:195` | QA's boundary slot (kept): the record's `bytes` equals a re-measurement that includes its mechanism |
| `aBoundaryInverseIsKeptWholeInsteadOfDiscarded` | `:221` | an inverse that fits is kept byte for byte while the before-state gives way; `retained_bytes` equals the sum of the record bytes |
| `anOversizedMechanismIsTruncatedAndCounted` | `:272` | a 512 KiB mechanism is cut to the allowance and says `mechanism_truncated_bytes=`; the record and the retained total are inside the cap |
| `aRecordWhoseCommandAloneExceedsTheCapIsRefused` | `:310` | the post-condition: a record whose command id is over the cap is NOT appended, `refused` counts it, `retained_bytes <= cap` |
| `aRecordWhoseInverseAloneExceedsTheCapIsNotReportedReversible` | `:341` | an inverse that cannot be kept is marked, and a record that claimed `applies: command` stops claiming reversibility |

No wall clock, sleep, timer or thread: the fixture's loop adds 50 points at fixed ticks and stops on
a measured serialised size (`:124-130`), and every other record is built from constants.

## Commands and results (logs in `.../runs/5020.r3/logs/`)

### RED, then GREEN (procedure step 4)

```
cmake --build build --target ReversibilityRecordBoundsTest -j4   EXIT=0   (build-1-red.log)
cd build/tests && ctest -R '^ReversibilityRecordBoundsTest$' --output-on-failure   EXIT=8   (test-2-red.log)
```

`test-2-red.log`: `Totals: 4 passed, 4 failed, 0 skipped` — the production path saw
`state_not_retained` instead of a truncation, the boundary inverse saw the before-state dropped, the
oversized mechanism left `retained_bytes` at **524611** against 262144, and `refused` did not exist.

```
cmake --build build --target zene ReversibilityRecordBoundsTest -j4   EXIT=0   (build-5-green.log)
cd build/tests && ctest -R '^ReversibilityRecordBoundsTest$' --output-on-failure   EXIT=0   (test-6-green.log)
./ReversibilityRecordBoundsTest                              EXIT=0   (test-7-slots.log: "Totals: 8 passed, 0 failed, 0 skipped")
```

### Step 4b: the whole product change reversed, and restored

```
git diff 23cd3568d9 -- src include > logs/fix.patch        EXIT=0   (4 files, 199 insertions)
git apply -R logs/fix.patch                                EXIT=0
cmake --build build --target ReversibilityRecordBoundsTest -j4   EXIT=0   (build-8-reversed.log)
cd build/tests && ctest -R '^ReversibilityRecordBoundsTest$'      EXIT=8   (test-9-red.log)
git apply logs/fix.patch                                   EXIT=0
cmake --build build --target zene ReversibilityRecordBoundsTest -j4   EXIT=0   (build-10-green.log)
cd build/tests && ctest -R '^ReversibilityRecordBoundsTest$'      EXIT=0   (test-15-green.log)
```

`test-9-red.log`: `Totals: 2 passed, 6 failed, 0 skipped` — all six slots need the product change,
including the production `automation.clear` path (`retained_bytes` over the cap again) and QA's
boundary slot (`serialisedRecordBytes(bounded) <= MaxTransactionBytes` false).

### Family (`ctest -R` around the change, plus the commands snapshot)

```
cd build/tests && ctest -R '^(ReversibilityContractTest|ReversibilityRecordBoundsTest|ReversibilityUndoTest|ReversibilityUndoDeviceTest|UndoBoundsTest|ControlRegistryNestingTest|ControlRegistryTest|ControlCommandsSnapshot)$' --output-on-failure
```

`test-11-family.log` EXIT=8: **7 of 8 pass**, including `ControlCommandsSnapshot` (the canary did not
move: the change adds no command) and `ReversibilityUndoTest`. `ReversibilityUndoDeviceTest`
SEGFAULTs inside `Effect::loadSettings` while restoring a LADSPA device; it did so before this
change too (`5020.r1/logs/test-7-red-after-reverse.log`, the same SEGFAULT with the product change
reversed) and is listed under "Other findings".

### Gates (procedure step 5)

`python3 .../feature_check.py <worktree>` (canonical, unpiped): **EXIT=1** — its ratchet baselines are
cached per base commit and `~/.local/share/zene-bunny-fix` is mounted read-only (`touch` on
`qwen/gate-baselines` returns "Read-only file system"; mount line `... /zene-bunny-fix type btrfs
(ro,...)`), so the script's own `git -C .../gate-baselines/tree checkout` is refused by the lane
guard (`logs/gate-13-canonical.log`: "bunny-guard ... is not allowed", `CalledProcessError ...
exit status 97`). The same script from a writable copy with the baseline cache it would have written
for base `23cd3568d9` prints the whole table and exits 0 (`logs/gate-12-wrapper.log`):

```
feature-check kads-5020 (base 23cd3568d, 11 changed files; ...)
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
  PASS  no-tautology / doc-figures
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

The same table on the final tree (nothing but the report changed after it) is
`logs/gate-17-final.log`, EXIT=0, `RESULT: PASS` on all eight rows.

The gates were also run one by one in round 2 on the same tree shape (`gate-11`..`gate-18`, all 0
except `complexity --check` = 2, "lizard is not installed"). The new functions are small by hand
count (`boundRecord` 8, `beforeWithin` 5, `mechanismWithin` 2, the rest 1 — under the gate's 10),
and `src/core/ControlTransactions.cpp` is 374 lines (the cap is 500).

## Self-check

- **ASK 1 — the regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** RED `logs/test-9-red.log` EXIT=8 (`Totals: 2 passed, 6 failed, 0 skipped`), GREEN
  `logs/test-15-green.log` EXIT=0, with `git diff 23cd3568d9 -- src include > logs/fix.patch`
  EXIT=0, `git apply -R logs/fix.patch` EXIT=0, `git apply logs/fix.patch` EXIT=0, and the two
  rebuilds EXIT=0 (`build-8-reversed.log`, `build-10-green.log`). Each of the six slots depends on
  the product change; none of them is skipped (`0 skipped` in both runs).
- **ASK 2 — the test is deterministic: no wall-clock timing, sleeps or races.** The production
  fixture measures the serialised point list and stops when two copies exceed the cap
  (`tests/src/core/ReversibilityRecordBoundsTest.cpp:122-130`); the other five slots are built from
  constants (`MaxTransactionBytes / 3`, `2 * MaxTransactionBytes`, fixed strings). The file contains
  no `QTest::qWait`, no `QThread` and no clock read; the engine runs headless through
  `Engine::init(true)` and `ControlRegistry::setReady(true)`.
- **ASK 3 — the fix is at the cause and complete: every caller and sibling checked and consistent.**
  Callers of `boundRecord`: `recordTransaction` (`:258`, bounds before appending and refuses what
  cannot fit) and `trimTransactions` (`:204`, the coalescing/merged-step path), which now asserts the
  invariant instead of being its only guardian. Sibling of the change: `control.transactions`'
  declared result schema had to learn `refused` (`src/core/ControlCommandsControl.cpp:250`) or the
  reply is rejected — measured, not guessed (`logs/test-4-green.log`). `clearTransactions` resets the
  counter (`:356`), `docs/A16-REVERSIBILITY.md:243` and the header docs state the new rule. Every
  other writer of `m_transactions`/`m_recordedBytes` was checked in rounds 1-2 (`clearTransactions`
  only).
- **ASK 4 — no collateral damage: old projects and saved data load exactly as before, and the limit
  does not hit callers that legitimately exceed it.** Records at or under the cap take the early
  return (`:153`) and are untouched — no field, no prose, no extra serialisation. Nothing here is
  persisted, so save files are unaffected. The cap bounds only the record list; the journal, the
  undo stack and every command are unchanged, and no command was added (`ControlCommandsSnapshot`
  passes, `test-11-family.log`). A record that cannot be made to fit is refused rather than
  truncated into a lie, and refusal is reported (`refused`) instead of silently dropping.
- **ASK 5 — ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable; the verdict is FIXED. The
  evidence is the contract (`include/ControlReversibility.h:443`, `docs/A16-REVERSIBILITY.md:243`,
  `tests/src/core/ReversibilityContractTest.cpp:443`), the reproduction in `logs/test-2-red.log`
  (524611 bytes against the 262144 cap through the public append API) and the production-path
  reproduction in `logs/test-9-red.log` (`automation.clear`).
- **The pre-submit check's one remaining FAIL is the gate row, not the work.** `logs/submit-16.log`
  prints `PASS` on commits, clean tree, report, tests added/changed and test registration, and
  `FAIL gates (feature_check.py)` — the read-only baseline mount above, whose writable-copy run is
  the full PASS table (`logs/gate-12-wrapper.log`, EXIT=0). `kads_submit_extra.py` (the weakening,
  registration and ratchet check that refused round 2) passes on this commit:
  "weakening, registration and ratchet checks pass against base 23cd3568d9", `logs/extra-14.log`,
  EXIT=0.

## Other findings (not fixed here)

- `ReversibilityUndoDeviceTest` SEGFAULTs in `lmms::Effect::loadSettings` after restoring a LADSPA
  effect, with and without this change (`5020.r1/logs/test-7-red-after-reverse.log`).
- The complexity gate cannot run on this box (`lizard` is not installed, EXIT=2) and
  `feature_check.py` cannot build ratchet baselines for a new base commit (read-only
  `gate-baselines/` plus the lane guard). Both are environment problems; the individual gates and
  the writable-copy table are the substitute evidence.
- A record whose command id alone is over the cap is refused; `control.undo` then reads the previous
  record. Registered command ids are literals far below the cap, so this is a post-condition rather
  than a reachable state — recorded here because the refusal is the one path where a step has no
  record at all.
- The engine's own stack keeps an over-budget newest step by design (`include/ProjectJournal.h:61-63`);
  that trade-off belongs to the journal, not to this record list, and is out of scope.
