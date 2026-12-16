FIXED

# Cluster new-p12-272 — Multiple instrument elements can transpose the same track's notes repeatedly

## Verdict

REAL, fixed. A track payload with two unaffected `<instrument>` elements and
one pattern note `key="60"` upgraded the key to `84` instead of `72`.

## Evidence (pre-fix)

- `src/core/UpgradeExtendedNoteRange.cpp:255-272` (pre-fix): `fixTrack`
  looped over every descendant `<instrument>` of the track and, for each
  unaffected one, called `fixNotePatterns(track.elementsByTagName("pattern"))`,
  shifting every note in the track once per unaffected instrument element.
- The same loop called `fixInstrumentBaseNoteAndCollectIds` per instrument
  element, so several instruments sharing one parent shifted that parent's
  single base note once per element (sibling of the reported bug, same cause).

## Fix

In `fixTrack` (`src/core/UpgradeExtendedNoteRange.cpp:266-306`):

- Patterns are shifted exactly once per track, after the instrument loop,
  when any instrument of the track is unaffected (`hasUnaffectedInstrument`,
  lines 275, 290-293, 301-305). This preserves the previous behaviour for
  the normal single-instrument track and for a mixed affected/unaffected
  track (shifted once, as before), while two unaffected instruments now
  shift once instead of twice.
- Each distinct instrument parent's base note is fixed once: parents already
  fixed are skipped via `parentAlreadyFixed` (lines 233-243, 276-288).
  Instruments under distinct parents (distinct `instrumenttrack` elements)
  are still each fixed once, so the association between an instrument and
  its own base note is preserved; only a repeated fix of the *same* parent
  is suppressed.
- BB (`Track::Type::Pattern`) tracks still recurse into their sub-tracks
  untouched (lines 255-264); each sub-track applies the once-per-track rule
  to its own patterns.

No header changed; no audio-thread, undo or command surface is involved
(this is a one-shot project-file upgrade at load time).

## Regression tests

`tests/src/core/UpgradeExtendedNoteRangeTest.cpp` — new helper
`upgradeTrackWithInstruments` (lines 71-126) builds a song with a given list
of instrument names (shared or separate `instrumenttrack` parents, base
note 57) and one pattern note, and returns the upgraded key and base
notes. New slots:

- `multipleUnaffectedInstrumentsShiftNotesOnce()` (line 328) — two
  unaffected instruments, key `60` -> `72` (pre-fix: `84`). This is the
  regression test for the finding.
- `multipleUnaffectedInstrumentsShiftSharedBaseNoteOnce()` (line 335) —
  shared parent base note `57` -> `69` (pre-fix: `81`).
- `separateInstrumentTracksEachShiftBaseNoteOnce()` (line 343) — instruments
  under separate parents: key `60` -> `72` and each base note `57` -> `69`.
- `mixedAffectedAndUnaffectedInstrumentsShiftNotesOnce()` (line 353) —
  `zynaddsubfx` + unaffected instrument: key `60` -> `72` (unchanged
  behaviour, guards against over-correcting to first-instrument-only).
- `allAffectedInstrumentsDoNotShiftNotes()` (line 360) — `zynaddsubfx` +
  `vestige`: key stays `60`.

Test matrix: normal path = single unaffected instrument still shifts
(existing `validKeyStillShifts`) and separate parents each shift once;
failure path = two unaffected instruments shared/separate parents;
exhaustion/preservation paths = malformed/overflowing keys and base notes
(existing slots, unchanged) plus all-affected tracks not shifting;
reconfiguration = mixed affected/unaffected track shifts once;
audio thread = not applicable (load-time DOM upgrade, nothing added to
realtime paths); platform = no platform-specific code, Qt DOM only.

Registration: `src/core/UpgradeExtendedNoteRange.cpp` was already listed in
`tests/upstream-modifications.txt`; its reason line now also cites this bug.
The test file was already listed in `tests/fork-sources.txt`.

## Evidence table

All commands run in this session; build/test output in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-272.r1/logs/`.

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (tests added, no product change) | `cmake --build build --target UpgradeExtendedNoteRangeTest -j4 > .../logs/build-1.log 2>&1` | 0 |
| RED test | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure > .../logs/test-1.log 2>&1` (cwd `build/tests`) | 8 — `multipleUnaffectedInstrumentsShiftNotesOnce`: Actual `"84"`, Expected `"72"`; shared base note Actual `"81"`, Expected `"69"` |
| GREEN build | `cmake --build build --target UpgradeExtendedNoteRangeTest -j4 > .../logs/build-2.log 2>&1` | 0 |
| GREEN test | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure > .../logs/test-2.log 2>&1` (cwd `build/tests`) | 0 — `100% tests passed out of 1` |
| Reverse proof: save patch | `git diff -- src/core/UpgradeExtendedNoteRange.cpp > .../logs/fix.patch` | 0 |
| Reverse proof: reverse patch | `git apply -R .../logs/fix.patch` | 0 |
| Reverse proof: rebuild | `cmake --build build --target UpgradeExtendedNoteRangeTest -j4 > .../logs/build-3.log 2>&1` | 0 |
| Reverse proof: test must FAIL | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure > .../logs/test-3.log 2>&1` (cwd `build/tests`) | 8 — key Actual `"84"`, Expected `"72"` |
| Reverse proof: re-apply patch | `git apply .../logs/fix.patch` | 0 |
| Reverse proof: rebuild app + test | `cmake --build build --target UpgradeExtendedNoteRangeTest zene -j4 > .../logs/build-4.log 2>&1` | 0 |
| Reverse proof: test must PASS | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure > .../logs/test-4.log 2>&1` (cwd `build/tests`) | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-272 > .../logs/feature-check-1.log 2>&1` | 0 — all rows PASS (`RESULT: PASS`) |

## Self-check

- RED/GREEN reversal: the new slots failed before the product change
  (`test-1.log` EXIT=8, key `"84"` vs `"72"`) and after reversing only the
  product patch (`test-3.log` EXIT=8), and pass with it restored
  (`test-4.log` EXIT=0). The red runs reached assertions on the reported
  behaviour, not build failures.
- Determinism: tests build a fixed `QDomDocument` in memory and call
  `upgrade()` directly; no wall clock, sleeps, files, or threads.
- Cause and siblings: fixed in `fixTrack`, the only caller path that shifts
  note patterns (`fixNotePatterns` has no other caller). The sibling
  base-note shift in the same loop had the identical once-per-element
  defect for a shared parent and is fixed by the same per-parent guard;
  distinct parents and the BB recursion keep their previous behaviour.
  The preset branch (`upgrade()`, first instrument only) already shifted
  once and is unchanged.
- Collateral behaviour: single-instrument tracks, all-affected tracks,
  mixed tracks, malformed/overflowing keys and base notes, and automation
  handling are covered by the pre-existing slots plus the new
  mixed/all-affected/separate-parent slots; all pass. No saved-data format
  change beyond correcting the double shift.
- Realtime/undo/commands: the change is in the load-time upgrade only; no
  allocation, locking or logging was added to any per-period path, no undo
  step is involved, and no control command was added.
- ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable — the verdict is
  FIXED and the pre-fix behaviour was reproduced above (`"84"` vs `"72"`).
- Registration/gates: the inherited product file's reason in
  `tests/upstream-modifications.txt` now cites new-p12-272; the test file
  was already in `tests/fork-sources.txt`. `feature_check.py` EXIT=0, all
  PASS rows in `feature-check-1.log`.

## Files committed

- `src/core/UpgradeExtendedNoteRange.cpp`
- `tests/src/core/UpgradeExtendedNoteRangeTest.cpp`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p12-272.md`
