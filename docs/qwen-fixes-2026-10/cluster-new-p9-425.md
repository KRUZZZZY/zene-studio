FIXED

# Cluster new-p9-425 — an invalid legacy session version was treated as version 1

Verdict: **FIXED** (the finding is REAL).

## The bug, as it was

`SessionModel::restoreState()` read the legacy `<session version>` attribute with a bare
`QString::toInt()`. `toInt()` answers `0` for a text it cannot convert (a non-numeric value and an
overflow alike), so a malformed version satisfied `version > CurrentVersion` only by accident of
being ≤ 1: the block fell through into the version 1 loader, which accepted it, set
`m_hadSessionBlock`, and let the next save rewrite it in the current format — dropping every child
that build did not understand. Pre-fix code, `src/core/SessionModel.cpp:422`:

```cpp
const int version = element.attribute( QStringLiteral( "version" ), QStringLiteral( "1" ) ).toInt();
if( version > CurrentVersion )
```

The header's own contract already said what should happen: "Returns false when the block was not
understood (unknown/future version); such a block is preserved verbatim so a re-save through this
build does not drop it" (`include/SessionModel.h:405-408`). A version that does not read as a
version is not understood. The reader's siblings are already strict — the grid size
(`src/core/SessionModel.cpp:63-77`, `toInt( &ok )`), the scene index and the clip coordinates
(`sessionSerialization::intAttribute`, `src/core/SessionModelPrivate.h:106`), and the native
`<z:scenes>` reader (`src/core/SessionModelPrivate.h:211-218`, `v` must be exactly `"1"` or `"2"`)
all refuse an unreadable or unknown value rather than taking the `0` that `toInt()` hands back.

## The fix

One strict reader for that one attribute, beside the other strict ones, and the version decision
now asks it (`src/core/SessionModelPrivate.h:129-141`):

```cpp
inline bool sessionVersionIsReadable( const QDomElement& element )
{
	bool ok = false;
	const int version = element.attribute( QStringLiteral( "version" ), QStringLiteral( "1" ) ).toInt( &ok );
	return ok && version >= 1 && version <= SessionModel::CurrentVersion;
}
```

`src/core/SessionModel.cpp:424` now tests `!sessionVersionIsReadable( element )`, which routes an
unreadable version into the branch that already existed for a newer build: ignored, `hadSessionBlock`
set, the XML kept verbatim and re-emitted by `saveState()`/`saveScenesSection()`. A version below 1
is not a version any writer of this feature ever emitted (the writer has always written
`CurrentVersion`, an absent attribute is documented as version 1), so `0`/`-1` — the values an
unchecked read produced — take the same path instead of being guessed at. The absent-attribute
default (`"1"`) is unchanged. `include/SessionModel.h:405-407` now names an unreadable version in
that contract. No declaration changed; no control command added; nothing on the load path allocates
or locks that did not before.

## Evidence

- [src/core/SessionModel.cpp:424](../../src/core/SessionModel.cpp#L424): the version decision goes
  through `sessionVersionIsReadable()`; the unchecked `toInt()` at the pre-fix line 422 is gone.
- [src/core/SessionModelPrivate.h:136](../../src/core/SessionModelPrivate.h#L136): the strict read,
  `ok` plus `1..CurrentVersion`, documented with the `toInt()`-answers-0 reason.
- [include/SessionModel.h:405](../../include/SessionModel.h#L405): the contract now covers an
  unreadable version; preservation is the documented answer.
- [tests/src/core/SessionMalformedAttributeTest.cpp:222](../../tests/src/core/SessionMalformedAttributeTest.cpp#L222):
  `unreadableLegacyVersionIsNotTreatedAsVersionOne` — `version="one"`, `"1x"`, `"0"`, `"-1"` and
  `"99999999999999999999"` are refused, nothing is interpreted (0 tracks, 0 scenes, empty cell),
  the block is marked seen and kept, and a save re-emits it with its unknown `<future><row value="kept"/></future>`
  child still in place.
- [tests/src/core/SessionMalformedAttributeTest.cpp:262](../../tests/src/core/SessionMalformedAttributeTest.cpp#L262):
  `absentOrCurrentLegacyVersionStillLoads` — the control: a block with NO version attribute is still
  version 1, and a `version="1"` block still loads its cell.
- The six sibling executables (`SessionModelTest`, `ProjectVersionTest`,
  `ScenesUpconvertTest`, `ProjectOpenIntegrityTest`, `DocumentIndexTest`, `SessionCheckpointTest`)
  pass with and without the fix; the future-version preservation proof
  `ProjectVersionTest::unknownFutureSessionVersionIsIgnoredAndPreserved`
  ([tests/src/core/ProjectVersionTest.cpp:375](../../tests/src/core/ProjectVersionTest.cpp#L375))
  still passes.

### Test matrix

| Path | Case | Covered by |
| --- | --- | --- |
| normal | no `version` attribute (documented default 1) | `absentOrCurrentLegacyVersionStillLoads` |
| normal | `version="1"` block loads its grid and cell | `absentOrCurrentLegacyVersionStillLoads`, `SessionModelTest`, `ScenesUpconvertTest` |
| failure | non-numeric version (`one`, `1x`) | `unreadableLegacyVersionIsNotTreatedAsVersionOne` |
| failure | overflow (`99999999999999999999`) and non-version `0` / `-1` | `unreadableLegacyVersionIsNotTreatedAsVersionOne` |
| failure | future version `99` still preserved, not parsed | `ProjectVersionTest::unknownFutureSessionVersionIsIgnoredAndPreserved` |
| exhaustion | none applies: the version is a scalar; the grid clamps (`MaxTracks`/`MaxScenes`) are untouched and still tested | `maxGridDuplicateAtEndDeclinesSection`, `SessionModelTest` |
| reconfiguration | a preserved block is re-emitted verbatim by `saveState()` (version attribute and unknown children intact) | `unreadableLegacyVersionIsNotTreatedAsVersionOne` |
| audio thread | not on the render path: the change is in `Song::restoreNamedSection`'s load walk only; no new allocation, lock, log or signal | code inspection of `src/core/Song.cpp:2960`, [src/core/SessionModel.cpp:415](../../src/core/SessionModel.cpp#L415) |
| platforms | Qt 5/Qt 6 neutral: `QString::toInt(bool*)`, `QDomElement::attribute`, `std::string`-free; no `windows.h` macro names, no `std::filesystem` | code inspection; hosted Qt5/MSVC jobs build the same helper |

## Commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-425.r1/logs`. Builds ran from the
worktree root, CTest from `build/tests`.

| Step | Log | Exact command | Exit |
| --- | --- | --- | ---: |
| RED build (test added, product unchanged) | `build-01.log` | `cmake --build build --target SessionMalformedAttributeTest -j4 > …/logs/build-01.log 2>&1; echo EXIT=$?` | 0 |
| RED run | `test-01-red.log` | `ctest -R "^SessionMalformedAttributeTest$" --output-on-failure > …/logs/test-01-red.log 2>&1; echo EXIT=$?` | 8 |
| counterfactual patch out | `fix.patch` | `git diff -- src/core/SessionModel.cpp src/core/SessionModelPrivate.h include/SessionModel.h > …/logs/fix.patch; echo DIFF_EXIT=$?` | 0 |
| counterfactual patch out | `fix.patch` | `git apply -R …/logs/fix.patch; echo APPLY_R_EXIT=$?` | 0 |
| counterfactual build (7 targets, no fix) | `build-03-red.log` | `cmake --build build --target zene SessionMalformedAttributeTest SessionModelTest ProjectVersionTest ScenesUpconvertTest ProjectOpenIntegrityTest DocumentIndexTest SessionCheckpointTest -j4 > …/logs/build-03-red.log 2>&1; echo EXIT=$?` | 0 |
| counterfactual run (no fix) | `test-03-red.log` | `ctest -R "^(SessionModelTest\|ProjectVersionTest\|ScenesUpconvertTest\|ProjectOpenIntegrityTest\|DocumentIndexTest\|SessionCheckpointTest\|SessionMalformedAttributeTest)$" --output-on-failure > …/logs/test-03-red.log 2>&1; echo EXIT=$?` | 8 |
| restore fix | — | `git apply …/logs/fix.patch; echo APPLY_EXIT=$?` | 0 |
| GREEN build (7 targets) | `build-04-green.log` | `cmake --build build --target zene SessionMalformedAttributeTest SessionModelTest ProjectVersionTest ScenesUpconvertTest ProjectOpenIntegrityTest DocumentIndexTest SessionCheckpointTest -j4 > …/logs/build-04-green.log 2>&1; echo EXIT=$?` | 0 |
| GREEN run | `test-05-green.log` | same `ctest -R` command as the counterfactual run, log `test-05-green.log` | 0 |
| gates | `feature-check-01.log` | `FEATURE_CHECK_LOG_DIR=…/logs/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-425 > …/logs/feature-check-01.log 2>&1; echo EXIT=$?` | 0 |

What the exit codes contained:

- `test-01-red.log` (EXIT=8): `FAIL! : SessionMalformedAttributeTest::unreadableLegacyVersionIsNotTreatedAsVersionOne()
  '!model.restoreState( session )' returned FALSE. (one)` — the malformed block was accepted, which
  is the bug.
- `test-03-red.log` (EXIT=8, product fix reversed, test kept): the same failure and it was the ONLY
  failing test — `1/7 … DocumentIndexTest Passed`, `2/7 … ProjectOpenIntegrityTest Passed`,
  `3/7 … ProjectVersionTest Passed`, `4/7 … SessionCheckpointTest Passed`, `5/7 … ScenesUpconvertTest
  Passed`, `6/7 … SessionModelTest Passed`, `7/7 … SessionMalformedAttributeTest ***Failed`. So no
  other test encoded the old behaviour and the test proves the fix, not something else.
- `test-05-green.log` (EXIT=0): all seven `Passed`, `100% tests passed out of 7`.
- `feature-check-01.log` (EXIT=0): `PASS` for fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and file-length;
  `RESULT: PASS`.

## Files

- `src/core/SessionModel.cpp` — the version decision uses the strict read.
- `src/core/SessionModelPrivate.h` — `sessionVersionIsReadable()`.
- `include/SessionModel.h` — the `restoreState()` contract names an unreadable version.
- `tests/src/core/SessionMalformedAttributeTest.cpp` — the regression and its control.
- `docs/qwen-fixes-2026-10/cluster-new-p9-425.md` — this report.

All four product/test paths are already fork-NEW sources in `tests/fork-sources.txt`
(`include/SessionModel.h:1397`, `src/core/SessionModel.cpp:2244`, and the two others), so no
registration list changed and no new file was added.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted with
   `git apply -R` (EXIT=0), rebuilt (`build-03-red.log`, EXIT=0), ran: `test-03-red.log` EXIT=8 with
   only `unreadableLegacyVersionIsNotTreatedAsVersionOne` failing. Restored with `git apply`
   (EXIT=0), rebuilt (`build-04-green.log`, EXIT=0), ran: `test-05-green.log` EXIT=0, 7/7 passed.
2. **The test is deterministic.** Pure `QDomDocument` fixtures built from string literals plus a
   stack `SessionModel`; no engine, no clock, no thread, no sleep, no wall-clock assertion. The
   values it checks are returned strings/ints (`restoreState()`'s bool, `trackCount()`,
   `sceneCount()`, `slot(0,0).isEmpty()`, `patternId()`, the saved version attribute and the saved
   `<future><row value="kept"/></future>` child). The same input produced the same result on every
   run of the session.
3. **The fix is at the cause and complete; callers and siblings checked.** `SessionModel::restoreState`
   has two callers — `Song::restoreNamedSection` (`src/core/Song.cpp:2960`) and
   `sessioncontrol::restoreSessionBlock` (`src/core/ControlCommandsSessionShared.h`, the undo
   payload) — and both go through the same function, so both get the strict read. Its siblings in the
   same reader were already strict (`restoreGridSize` at `src/core/SessionModel.cpp:63`,
   `intAttribute` at `src/core/SessionModelPrivate.h:106`, `scenesSectionDims` at
   `src/core/SessionModelPrivate.h:211`); the value's only consumer was the comparison itself, so no
   wider type changes. No declaration changed; only a doc comment in the header, rebuilt with every
   target that includes it (`zene` and the six test executables).
4. **No collateral damage.** The absent-attribute default and `version="1"` are proven by the control
   test in the same run; the future-version path and the six sibling executables pass unchanged; the
   only inputs newly refused are ones no writer emits (non-numeric, `0`, negative), and no existing
   limit or check was tightened. Old projects in the sibling tests (DocumentIndexTest,
   ProjectOpenIntegrityTest, ScenesUpconvertTest, SessionModelTest) load and save as before.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not applicable — the verdict is FIXED, and the counterfactual
   run above shows the defect was present on this branch's base code.

## Other findings

- `ControlSessionTransitions` (ctest #879) fails in this box on two audio-render checks ("the
  launched MIDI cell sounds", "the landed clip sounds in the arrangement"). It fails identically
  with the product change reverted (`test-04-red-controlsessiontransitions.log`, EXIT=8, same two
  checks), so it is pre-existing and unrelated to this cluster; its `save and load keep every cell`
  and session-block checks pass.
- `ctest -R Session` also matches tests whose executables are not built in this worktree's build
  tree (reported "Not Run"); the seven relevant executables were built explicitly and run by name.
