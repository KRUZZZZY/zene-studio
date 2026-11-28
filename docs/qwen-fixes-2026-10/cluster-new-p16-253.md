FIXED

# Cluster new-p16-253 - malformed automation ids aliased the valid saved id 0

## Verdict evidence (REAL)

The finding is real, and both directions it describes are observable.

- Before this fix, `src/core/UpgradeExtendedNoteRange.cpp` read every id with an unchecked
  `attribute("id").toUInt()`: `:67` (`analyzeAutomationPattern`), `:165` (the base-note id
  collected by `fixInstrumentBaseNoteAndCollectIds`), `:363` and `:393` (the two object
  removal loops in `fixAutomationTracks`). `QString::toUInt()` returns 0 when the text is not
  a number, and 0 is a valid id in the saved form: `AutomatableModel::saveSettings` writes
  `ProjectJournal::idToWrite(id())` (`src/core/AutomatableModel.cpp:260`), `idToSave()` only
  clears the top bit (`src/core/ProjectJournal.cpp:354-357`), and an automation pattern writes
  its object ids the same way (`src/core/AutomationClip.cpp:1259`). A malformed id therefore
  aliases a real object saved with id 0 - in both directions.
- RED run `test-2.log` (same binary, product not yet changed) shows the aliasing:
  - base note `id="bad"` plus an unrelated automation object `id="0"`: that object's value was
    shifted 10 -> 22 (`UpgradeExtendedNoteRangeTest.cpp:480`) - the finding's exact scenario;
  - base note `id="4294967296"` (above `uint`) plus object `id="0"`: shifted 10 -> 22 (`:491`);
  - base note `id="0"` plus object `id="bad"`: the malformed object was read as the base note,
    so the mixed pattern was not split (1 automation track, expected 2, `:503`), its value was
    shifted and the object travelled into the base-note copy.
- Not "by design": none of the AGENTS.md verified facts covers this upgrade; the upgrade is
  supposed to rewrite only values, never to move an unrelated automation to a base note.

## Fix (at the cause, every sibling site)

`src/core/UpgradeExtendedNoteRange.cpp`:

- `readSavedId()` (`:60`) is the one checked conversion (`toUInt(&converted)`); it leaves the id
  untouched when the text is not a number.
- `addAutomatedBaseNoteId()` (`:78`, called at `:212`) records a base note's id only when it
  parses, so a malformed id is never inserted.
- `isAutomatedBaseNoteId()` (`:93`) is used by all three object-id sites - `analyzeAutomationPattern`
  (`:117`) and both removal loops (`:409`, `:437`) - so a malformed object id is consistently
  "not a base note": it is counted as a non-base-note target, left in the original track and
  removed from the base-note copy, never shifted.
- A real numeric id 0 still matches (test `baseNoteIdZeroStillMatchesItsAutomationObject`), so the
  check rejects malformed text only, not the valid id 0.

The upgrade only edits a `QDomDocument` at load time: no audio-thread code, no command, no undo
step, no new allocation on any realtime path.

## Regression test

`tests/src/core/UpgradeExtendedNoteRangeTest.cpp` (existing file for this area):

- `upgradeAutomationSong()` (`:243`) builds a song with an automated base note saved with a given
  id and an automation track whose patterns carry given object ids, then returns every automation
  track's patterns (object ids and first time value) in document order after the upgrade.
- `malformedBaseNoteIdDoesNotClaimAnAutomationObjectWithIdZero` (`:469`) - finding's scenario.
- `overflowingBaseNoteIdDoesNotClaimAnAutomationObjectWithIdZero` (`:483`) - an id above `uint`.
- `malformedAutomationObjectIdDoesNotTargetABaseNoteWithIdZero` (`:494`) - malformed object id
  against a real base note id 0; also covers the split and both removal loops (the original keeps
  the malformed object unshifted, the copy keeps the real target shifted).
- `baseNoteIdZeroStillMatchesItsAutomationObject` (`:512`) - control: the valid id 0 still matches.

No timing, sleeps or races: the test drives the upgrade on a fixed in-memory document.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-253.r1/logs/)

| Stage | Exact command (cwd) | Exit | Result |
|---|---|---:|---|
| Baseline before editing the test; cwd worktree | `cmake --build build --target UpgradeExtendedNoteRangeTest -j2` | 0 | `build-1.log` |
| Baseline; cwd `build/tests` | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure` | 0 | `test-1.log`: 1/1 passed |
| RED, test added, product unchanged; cwd worktree | `cmake --build build --target UpgradeExtendedNoteRangeTest -j2` | 0 | `build-2.log` |
| RED; cwd `build/tests` | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure` | 8 | `test-2.log`: the three new cases fail (22, expected 10; 22, expected 10; 1 track, expected 2) |
| GREEN with the fix; cwd worktree | `cmake --build build --target zene UpgradeExtendedNoteRangeTest -j2` | 0 | `build-3.log` |
| GREEN; cwd `build/tests` | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure` | 0 | `test-3.log`: 1/1 passed |
| 4b patch saved; cwd worktree | `git diff -- src/core/UpgradeExtendedNoteRange.cpp > .../logs/fix.patch` | 0 | `patch-1.log` (`DIFF_EXIT=0`) |
| 4b patch reversed; cwd worktree | `git apply -R .../logs/fix.patch` | 0 | `patch-1.log` (`REVERSE_EXIT=0`; `git diff` then empty) |
| 4b RED rebuild; cwd worktree | `cmake --build build --target zene UpgradeExtendedNoteRangeTest -j2` | 0 | `build-4.log` |
| 4b RED; cwd `build/tests` | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure` | 8 | `test-4.log`: the same three cases fail |
| 4b patch restored; cwd worktree | `git apply .../logs/fix.patch` | 0 | `patch-2.log` (`APPLY_EXIT=0`, 54 insertions, 12 deletions) |
| 4b GREEN rebuild; cwd worktree | `cmake --build build --target zene UpgradeExtendedNoteRangeTest -j2` | 0 | `build-5.log` |
| 4b GREEN; cwd `build/tests` | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure` | 0 | `test-5.log`: 1/1 passed |
| Collateral: build the load/upgrade family; cwd worktree | `cmake --build build --target DataFileFormatTest DataFileSaveIntegrityTest DataFileContainerRecoveryTest LegacyPatternUpgradeTest -j2` | 0 | `build-6.log` |
| Collateral: cwd `build/tests` | `ctest -R 'DataFile\|Upgrade\|SongLoad' --output-on-failure` | 0 | `test-7.log`: 5/5 passed (incl. UpgradeExtendedNoteRangeTest) |

`test-6.log` (exit 8) is not a product result: that family run happened before the four
DataFile binaries existed, and CTest reported them "Not Run". `build-6.log` then built them and
`test-7.log` is the real run.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=1
(`gate-1.log`): it aborted before printing a table because its own baseline-cache step runs
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568...`, which the lane guard refuses
(`bunny-guard: '...' is not allowed in a Bunny lane`). I did not work around it, and I did not
write that cache by hand either: the shared cache tree is dirty (`git -C ... status` shows
modified/deleted tracked files from other lanes), so a baseline computed there would be wrong and
would poison the cache for other lanes.

The same gates run individually in this worktree (`gate-summary.txt`):

| Gate | Command | Exit | Log |
|---|---|---:|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-reproduce.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| complexity | `bash tests/complexity-gate.sh --check` | 2 | `gate-complexity.log`: `lizard is not installed` (same on the base, so the ratchet listed no new item) |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length.log` |

Complexity by hand (lizard absent): the three new helpers are CCN 2, 2 and 2; the functions I
touched keep their branch counts (`analyzeAutomationPattern` 1 if, `fixInstrumentBaseNoteAndCollectIds`
unchanged at 9, `fixAutomationTracks` unchanged at its grandfathered 17).

## Self-check

- Fails with the product change reverted, passes with it: RED EXIT=8 (`test-2.log`, and again
  `test-4.log` with `fix.patch` reversed), GREEN EXIT=0 (`test-3.log`, `test-5.log`).
- Every acceptance criterion is proven by a test run here: malformed base-note id no longer claims
  id 0 (`malformedBaseNoteIdDoesNotClaimAnAutomationObjectWithIdZero`, EXIT=0 in `test-3.log`);
  the overflow form too (`overflowingBaseNoteIdDoesNotClaimAnAutomationObjectWithIdZero`);
  malformed object id no longer targets a real id 0 (`malformedAutomationObjectIdDoesNotTargetABaseNoteWithIdZero`);
  the valid id 0 still matches (`baseNoteIdZeroStillMatchesItsAutomationObject`).
- Undo/commands: not applicable. The change is inside a load-time `DataFile` upgrade over a
  `QDomDocument`; it creates no undo step and registers no command (no `ControlCommands*` file
  touched, so the commands snapshot is untouched).
- Audio thread: nothing added runs on it. The upgrade runs during project load on the loading
  thread; the diff adds no allocation, lock, wait, I/O or signal to any render path.
- Old projects and saved data: for well-formed ids the comparison is identical; the four load /
  upgrade tests and the existing 21 cases in this binary pass (`test-7.log`, `test-3.log`). A real
  numeric id 0 is still matched, so nothing legitimate is rejected.
- Completeness, real path and edge cases: the user path is "open an old project whose base note
  was automated", which is exactly the document shape the tests build (`basenote` element with an
  `id`, `automationpattern` with `object` children, `time` nodes). Edge cases tried: not-a-number
  id, an id above `uint`, an empty-free mix where the base note is the one saved with id 0, a mixed
  pattern that must split, and the valid id-0 control. There is no agent command for this path.
- GUI: no GUI file changed, so no GUI harness run is required.
- Portability: `QString::toUInt(bool*)`, `QDomElement` and `std::set` only - no Qt-6-only API,
  no POSIX-only code, no `std::filesystem`. Qt 5.15 / MSVC safe.
- Siblings checked: the other three id reads in the same file (`analyzeAutomationPattern` and both
  removal loops) use the same predicate; the base-note collection uses the checked reader; no other
  file in the tree reads these two id spaces with an unchecked `toUInt()` (code search for
  `attribute("id").toUInt` returns only `src/core/UpgradeExtendedNoteRange.cpp:63`, inside the new
  helper).

## Other findings

- `tests/fork-sources.txt:37` describes this test's entry as "the FFmpeg stream's refused-seek
  regression", which is unrelated to `UpgradeExtendedNoteRangeTest` - a stale comment, left alone.
- `src/core/AutomationClip.cpp:1334` collects an `object` element's `id` with an unchecked
  `toInt()` (`m_idsToResolve`). It is the same "malformed text becomes 0" shape on the automation
  clip load path, outside this finding's scope; worth its own bug.
- Tooling: `feature_check.py` cannot run in a Bunny lane for a base commit without a cached
  baseline - its cache step runs `git checkout --detach` in the shared cache worktree, which the
  lane guard refuses, and that worktree is currently dirty (see Gates).
