FIXED

# Cluster new-p10-324 — a track name can be recorded as the provenance target

## Verdict: REAL, fixed

`targetFrom()` took the **first string in the before-state that spells an
address**, whoever owns it. A before-state that carries both a name and an
address therefore recorded the name:

- the rule, before the fix: `src/core/ProvenanceSection.cpp:110-125` —
  "the first value in the state that is an address in the id grammar", with no
  check of *which* field holds it (the historical line 119 is this loop).
- the producing command: `src/core/ControlCommandsArrangement.cpp:403-404` —
  `track.rename` records `{track: "<address>", name: "<previous name>"}`
  (the same `{track, name}` pair again for the inverse at :406-407).
- why `name` won: `QJsonObject` iterates its keys in sorted order, so `name`
  comes before `track`. Measured, not assumed: with the fix reverted the
  finding's own state records `"trk-7"` (name) where `"trk-4"` (address) is
  the target — `logs/test-8-red.log`.

A track named `trk-7`, `clip-9` or `ch-2` is user text. Recording it as
`<z:change target>` writes a name into the field that is documented as "the
object address the before-state names" (`include/ProvenanceSection.h:66`) and
points the audit entry at an object that need not exist.

## The fix

`src/core/ProvenanceSection.cpp:133` — `isAddressField()`: the before-state
fields that **name an object**, i.e. the ones a handler fills from
`control::trackIdOf / clipId / noteIdOf / channelIdOf …` or from an address
argument it validated: `track, clip, note, channel, effect, lane, scene, warp,
target, anchor, group, parent, out, in, left, right, from, to`. Each entry
carries the command that writes it in the comment (`clip.add`,
`track.rename`, `clip.move`, `note.slide`, `bus.freeze`, `chain.apply`,
`plugin.load`, `vca.edit`, `vca.nest`, `clip.split`, `clip.split_frames`,
`mixer.send_*`).

`src/core/ProvenanceSection.cpp:154` — `targetFrom()` now skips every field
that is not one of those, so the FIELD decides, not the spelling. Iteration
stays in the object's own key order, so a state that names two objects
(`note.transform`'s `{clip, track, …}`) resolves exactly as before.

Unchanged on purpose: `isFamilyAddress()` (the grammar), the loader
(`parseChange`, `ProvenanceSection.cpp:216-236`, which accepts any `target`
string and re-emits adopted entries verbatim), `recordChange()`'s signature and
both of its callers (`ControlRegistry.cpp:640` and `:671`). No control command
was added or changed; undo is untouched.

## Test matrix (procedure step 3)

| path | test | what it pins |
|---|---|---|
| normal | `theFirstAddressFieldInKeyOrderIsStillTheTarget` | a state naming two objects keeps its old precedence (`clip` before `track`) |
| normal, end to end | `aRenamedTrackKeepsItsAddressAsTheTarget` | `track.add` → rename to `trk-9999` → rename again: the second entry's target is the track's `trk-<n>` |
| failure (the bug) | `aTrackNameThatLooksLikeAnAddressIsNotRecordedAsTheTarget` | the finding's exact state `{name: "trk-7", track: "trk-4"}` records `trk-4` |
| failure (no object named) | `aStateWithNoAddressFieldRecordsNoTarget` | a state with no address field records **no** target, not a name |
| aggregate / empty states | existing `scriptedSessionChangesAreReadBackFromTheFileAfterAFreshLoad` | `track.add`'s aggregate and `transport.punch_set`'s tick range still write no `target` attribute |
| exhaustion / reconfiguration | existing `theSectionIsBoundedExactlyAsTheJournalIs`, `anExhaustedSequenceIsRefusedRatherThanWrappedToZero` | no cap, limit or bound was added or moved, so the shrunken/evicted states are untouched (both still pass) |
| audio thread | — | `targetFrom()` is reached only from `provenance::recordChange`, dispatched on the control thread (`include/ProvenanceSection.h:78-83`, "UI-thread only"); the fix adds a `QLatin1String` comparison and allocates, frees, locks and logs nothing. Nothing here is on a render/play path. |
| platform | — | pure Qt string logic (`QString`, `QLatin1String`) and a headless `QTEST_GUILESS_MAIN` test; no platform API, no Qt-6-only call |

Prerequisites confirmed before editing: `ProvenanceSectionTest` +
`ProvenanceVersionTest` build and run in `build/tests`, the seam
`provenance::recordChange` is `LMMS_EXPORT`ed, and `track.rename` drives it
end to end. Nothing was missing.

## Commands and exit codes (all run in this worktree, logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-324.r1/logs`)

RED, before any product change (test only):

| command | exit | log |
|---|---|---|
| `cmake --build build --target ProvenanceSectionTest -j4` | 0 | `build-1.log` |
| `cd build/tests && ctest -R ProvenanceSectionTest --output-on-failure` | **8** | `test-1.log` |

`test-1.log`: `Actual (changes.at(0).target) : "trk-7"` vs
`Expected "trk-4"`; `a name was recorded as the target: clip-9`;
`Actual (changes.at(2).target) : "trk-9999"` vs `Expected "trk-3"`.

GREEN, after the fix:

| command | exit | log |
|---|---|---|
| `cmake --build build --target zene ProvenanceSectionTest ProvenanceVersionTest -j4` | 0 | `build-2.log` |
| `cd build/tests && ctest -R Provenance --output-on-failure` | 0 | `test-2.log` |

Proving the test catches the bug (4b), with the test file unchanged:

| command | exit | log |
|---|---|---|
| `git diff -- src/core/ProvenanceSection.cpp > …/logs/fix.patch` | 0 (`DIFF_EXIT=0`) | — |
| `git apply -R …/logs/fix.patch` | 0 (`REVERSE_APPLY_EXIT=0`) | — |
| `cmake --build build --target zene ProvenanceSectionTest -j4` | 0 (`BUILD_EXIT=0`) | `build-7.log` |
| `cd build/tests && ctest -R ProvenanceSectionTest --output-on-failure` | **8** (`TEST_EXIT=8`), 3 failed | `test-8-red.log` |
| `git apply …/logs/fix.patch` | 0 (`REAPPLY_EXIT=0`) | — |
| `cmake --build build --target zene ProvenanceSectionTest ProvenanceVersionTest -j4` | 0 (`BUILD_EXIT=0`) | `build-8.log` |
| `cd build/tests && ctest -R Provenance --output-on-failure` | 0 (`TEST_EXIT=0`) | `test-9-green.log` |
| `cd build/tests && ./ProvenanceSectionTest` (slot evidence) | 0, `Totals: 18 passed, 0 failed, 0 skipped` | `test-7-slots.log` |

Gates:

| command | exit | log |
|---|---|---|
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (first run) | **1** — `FAIL file-length: NEW: new file over 500 lines: tests/src/core/ProvenanceSectionTest.cpp (519)` | `gates-1.log` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (after the split) | **0**, every row PASS, `RESULT: PASS` | `gates-2.log` |

The first gate run was honest and red: my four slots pushed
`ProvenanceSectionTest.cpp` from its measured length to 519 code lines. Fixed
the way this branch already did it once (`8e48d6bd35`, cluster 3145): the
definitions moved to the registered companion header
`tests/src/core/ProvenanceTargetTest.h`, declared in the test's class and
included out of line. One intermediate attempt (header included *inside* the
class body) failed moc with `Parse error at "}"` — `build-5.log`,
`BUILD_EXIT=2`; that is the reason for the out-of-line shape, and
`build-6.log`/`test-6.log` (both exit 0) are the run after the correction.

## Files changed

- `src/core/ProvenanceSection.cpp` — `isAddressField()` + `targetFrom()` only.
- `tests/src/core/ProvenanceTargetTest.h` — new, registered; the four slots.
- `tests/src/core/ProvenanceSectionTest.cpp` — four declarations + one
  `#include`; assertions of the existing tests untouched.
- `tests/fork-sources.txt`, `tests/all-sources.txt` — the new header, same
  commit.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with
  it (exit codes).** Reverted (only `git diff -- src/core/ProvenanceSection.cpp`
  reversed, test file untouched): `BUILD_EXIT=0`, `TEST_EXIT=8` — 3 failed of
  18, `test-8-red.log`. Restored: `BUILD_EXIT=0`, `TEST_EXIT=0`,
  `test-9-green.log`. Before the fix existed at all: `test-1.log`, exit 8.
- **The test is deterministic.** No sleeps, no wall clock, no threads. It calls
  the product seam directly (`provenance::recordChange` with literal JSON) and,
  for the end-to-end case, registry commands with `setCoalesceWindowMs(0)` from
  the fixture's `initTestCase`, so each command is its own record. Timestamps
  are never asserted (`at` is only checked non-empty in the existing test).
  Repeat runs give the same numbers: `test-2.log`, `test-6.log`,
  `test-9-green.log`, `test-7-slots.log` (18 passed each time).
- **The fix is at the cause and complete.** `targetFrom()` has exactly one
  caller, `recordChange()` (`ProvenanceSection.cpp:369` before the change, same
  call after), and `recordChange()`'s two registry callers
  (`ControlRegistry.cpp:640`, `:671`) are untouched — no signature changed, so
  both paths get the fix. The sibling (`isFamilyAddress`) is unchanged. The
  field list is drawn from every before-state builder in `src/core` searched
  this session (`before.insert(…)`, `beforeState.insert(…)`,
  `QJsonObject before{{…}}`, `transactionPayload({{…}}` and the id builders
  `trackIdOf/clipId/clipIdOf/noteIdOf/channelIdOf/vcaGroupId`), and the
  free-text fields stay out: `name` (`track.rename`), `path` (browser index,
  project archive/lifecycle), `control` (controller.map), `take` (a take's
  WAV path, `ControlCommandsRecording.cpp:154`).
- **No collateral damage.** No limit or check was added. The loader is
  untouched: `parseChange` accepts any `target` string, so an existing project
  whose journal carries a name-as-target still loads and re-saves that entry
  verbatim (append-only), and files with no section are unaffected. The states
  that legitimately produce a target keep it — `clip.add` (`track`),
  `clip.move` (`clip`), the two-object states (`clip` before `track`), and the
  aggregate/empty states keep writing no `target` attribute at all; all of
  these are still asserted by
  `scriptedSessionChangesAreReadBackFromTheFileAfterAFreshLoad`, which passes in
  `test-9-green.log`. No old fixture needed changing.
- **ALREADY-FIXED / FALSE-POSITIVE evidence** — not claimed: the verdict is
  FIXED, and the pre-fix behaviour is reproduced in `test-1.log` and
  `test-8-red.log`.

## Other findings

- The recognized-field list in `isAddressField()` is a whitelist maintained by
  hand. A future before-state that names an object under a new key would write
  no `target` (silently absent, not wrong), so a new address field should be
  added there with its command. This is the trade the finding asked for:
  guessing from the value is what wrote a name.
- Not touched, outside this cluster: `ControlCommandsClipFrames.cpp` records
  `{left, right, …}` and `ControlCommandsClipEdits.cpp` records
  `{out, in, …}`, so the alphabetically-first field (`in`, `left`) becomes the
  target even though both name a clip. That was already the behaviour before
  this fix and is unchanged.
