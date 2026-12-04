FIXED

## Verdict: REAL (the defect is in the two ID normalisers, not in the product)

A clip element carries two different ids: its own STABLE id, written by `Clip::saveState()`
(`src/core/Clip.cpp:177`, `element.setAttribute("id", m_id)` under `ProjectIds::isDocumentElement`)
and taken back by `Clip::restoreState()` (`src/core/Clip.cpp:231`, `setId(id)`), and the
`<journallingObject id="..."/>` child (`src/core/JournallingObject.cpp:90-93`), whose id is per
object. The contract separates them: `docs/specs/SPEC-stable-ids.md:22` (R2, the id is an attribute
on the object's own element, read back on load) and `:30` (R6, "The journal id is not the stable
id").

The normaliser both test files used, `withoutJournallingIds()`, rewrote **every** numeric `id`
(`tests/src/core/ClipSerialisationTest.cpp:128-134` at base `8e48d6bd35`):

```cpp
static const QRegularExpression idPattern("id=\"[0-9]+\"");
out.replace(idPattern, "id=\"N\"");
```

so the round-trip comparisons (`:268`, `:306` at the base commit) could not see a change in the
clip's own id, and the file's comment claimed a strength it did not have (`:36-39`, "The comparisons
below neutralise the id and then compare byte for byte, which is the strongest available form").

## Round 3 (this session): each normaliser claim is observed failing on its own

The round-2 RED failed the literal half of the normaliser slot first and returned from the slot, so
the serialised-bytes half was never observed failing - the same "test proves nothing" shape the
review sent back. Both halves are now separate slots in both files:

- `tests/src/core/ClipSerialisationTest.cpp:268-273` `normalisationPreservesStableIdOnALiteral`, and
  `:279-297` `normalisationPreservesStableIdOnSerialisedBytes`;
- `tests/src/core/ClipWarpPersistenceTest.cpp:176-181` and `:187-205`.

With both normalisers reverted to `id="[0-9]+"`, **all four** fail independently (ctest **8**,
`test-6-split-red.log`):

```
FAIL! : ClipSerialisationTest::normalisationPreservesStableIdOnALiteral()            Loc: ...(272)
FAIL! : ClipSerialisationTest::normalisationPreservesStableIdOnSerialisedBytes()     Loc: ...(289)
FAIL! : ClipWarpPersistenceTest::normalisationPreservesStableIdOnALiteral()          Loc: ...(180)
FAIL! : ClipWarpPersistenceTest::normalisationPreservesStableIdOnSerialisedBytes()   Loc: ...(197)
0% tests passed, 2 tests failed out of 2
```

and with the normalisers restored the tree at `09a79702fe` is green: ctest **0**
(`test-8-head-green.log`), 16 passed / 0 failed and 10 passed / 0 failed with both slots `PASS`
(`test-9-slots-a.log`, `test-9-slots-b.log`).

## Round 2: the normalisers themselves are pinned

- On a literal: `withoutJournallingIds()` must return the element with `id="42"` **kept** and the
  journalling child `id="N"`.
- On the bytes `Clip::saveState()` really writes: two elements that differ **only** in the clip
  element's id must **not** compare equal (`ClipSerialisationTest.cpp:287-289`), and two that differ
  **only** in the journalling child's id must (`:291-296`).
- Both normalisers stay journalling-only (`ClipSerialisationTest.cpp:141-147`,
  `ClipWarpPersistenceTest.cpp:122-128`); the round-trip slots keep their by-value id assertions
  (`:327`, `:367`; sibling `:237`, `:278`).

## Round 1: the lost-id detection (and its measured nuance)

- `aRestoredClipsStableIdIsWrittenBackOnTheNextSave` (`ClipSerialisationTest.cpp:380-407`): a fresh
  clip wears a different id, `restoreState()` hands the authored one back, the next save writes it
  again.
- `aClipsStableIdSurvivesAProjectSaveAndReopen` (`:726-748`): the id is set to 1000, the project is
  saved, the file states `id="1000"`, and the clip that comes back from `Song::loadProject()` answers
  with 1000. 1000 is a value the loader cannot re-derive (a load resets the counter,
  `src/core/Song.cpp:2188`); the slot is last in the class on purpose.
- Nuance, measured rather than hidden: with the finding's own product regression injected
  (`Clip::restoreState()` no longer handing the id back) the **pre-fix** test also fails - an id drift
  changes the content fingerprint (`src/core/ProjectIds.cpp:133-170` hashes every attribute except
  `rev`/`writer`), and `ProjectIds::writeRevision()` (`:336-351`) then stamps `rev`/`writer`, which
  the same comparisons do see. The escape was latent; the normaliser pins above catch the defect
  directly, without depending on the revision feature.

## Test matrix (procedure step 3)

| Path | Where it is proven |
|---|---|
| Normal round trip, element boundary | `untrimmedClipSerialisesExactlyAsBefore`, `trimmedWindowRoundTrips`, `aRestoredClipsStableIdIsWrittenBackOnTheNextSave` |
| Normal round trip, project boundary | `aClipsStableIdSurvivesAProjectSaveAndReopen`; `wholeProjectWithAWindowRoundTrips` (window values) |
| Failure: normaliser rewrites the clip's id | RED run `test-6-split-red.log` - all four normaliser slots fail (ctest 8) |
| Failure: `restoreState()` drops the id | round-1 mutant, `state/runs/2721.r1/logs/test-8-red.log` (ctest 8, 4 slots) |
| Exhaustion | not applicable: the stable id is a per-project counter with no cap and the assertions compare equality, not a bound. `ProjectIds` saturation stays covered by `StableTrackIdsTest` / `control-stable-ids*.py`, untouched |
| Reconfiguration (legacy element with no `id`) | product untouched; `Clip::restoreState()`'s `noteLoadAssignment()` branch (`src/core/Clip.cpp:234-236`) and `Song::loadProject`'s id-less clip path (`src/core/Song.cpp:2344-2346`) are unchanged, covered end to end by `tests/control-stable-ids.py` (`ids_assigned`) |
| Audio thread | no product code changed; nothing added to any render path; the only edits are QtTest sources |
| Supported platforms | `QDomDocument`, `QRegularExpression`, `QString`, QtTest only - no Qt-6-only API, no `windows.h` name, no `std::filesystem`, no POSIX absolute-path assertion |

## Commands and their EXIT codes

This round's logs: `/home/kruzzzzy/.config/kads/zene/state/runs/2721.r2/logs`;
round 1: `.../state/runs/2721.r1/logs`.

| # | Command | Exit |
|---|---|---|
| 1 | `cmake --build build --target ClipSerialisationTest ClipWarpPersistenceTest -j4`, then `ctest -R '^(ClipSerialisationTest\|ClipWarpPersistenceTest)$' --output-on-failure` (after the split, fixed normalisers) | 0 and 0 (`build-5-split-green.log`, `test-5-split-green.log`) |
| 2 | same build and ctest with both normalisers reverted to `id="[0-9]+"` | 0 and **8** (`build-6-split-red.log`, `test-6-split-red.log`) - four slots fail |
| 3 | `git apply -R .../normaliser-revert.patch` | 0 |
| 4 | same build and ctest, normalisers restored | 0 and **0** (`build-7-split-green.log`, `test-7-split-green.log`) |
| 5 | commit `09a79702fe`, then regenerate `normaliser-revert.patch` against it (helper-only, `git apply -R --check` = 0) and reverse it again | patch write 0, reverse-check 0, reverse-apply 0 |
| 6 | `cmake --build ... -j4` + `ctest ...` at `09a79702fe` | 0 and **0** (`build-8-head-green.log`, `test-8-head-green.log`) |
| 7 | `./build/tests/ClipSerialisationTest`, `./build/tests/ClipWarpPersistenceTest` (per slot) | 0 (16 passed) and 0 (10 passed) (`test-9-slots-a.log`, `test-9-slots-b.log`) |
| 8 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, eight PASS rows (`gates-3.log`, table below) |
| 9 | round 2: normalisers reverted, pre-split slot | build 0, ctest **8** (`build-2-red.log`, `test-2-red.log`) |
| 10 | round 2: restored | build 0, ctest **0** (`build-3-green.log`, `test-3-green.log`) |
| 11 | round 1: product mutant of the finding's regression | build 0, ctest **8** (`2721.r1/logs/build-7-red.log`, `test-8-red.log`) |
| 12 | round 1: product restored | build 0, ctest **0** (`build-8-green.log`, `test-9-green.log`) |
| 13 | round 1: pre-fix test against the same mutant (the nuance) | build 0, ctest **8** (`build-4-mutant-oldtest.log`, `test-5-mutant-oldtest.log`) |
| 14 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 2721` | run after the commit that carries this report; log `submit-check-3.log` |

## Gates

```
feature-check kads-2721 (base 8e48d6bd3, 3 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> **exit 0**
(`gates-3.log`).

## Self-check

**1. The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
This is a test-side fix, so the "product change" is the normaliser itself - the code the finding
names. With both normalisers reverted to `id="[0-9]+"`,
`ctest -R '^(ClipSerialisationTest|ClipWarpPersistenceTest)$'` exits **8** and all four normaliser
slots fail (`test-6-split-red.log`); with them restored it exits **0** (`test-7-split-green.log`), and
again **0** at the committed HEAD `09a79702fe` (`test-8-head-green.log`). The patch is helper-only
(32 lines) and `git apply -R --check` against that commit exits 0, so the red is replayable. Round 1
adds the product-side control: `Clip::restoreState()` made to drop the id gives ctest **8** with 4
failing slots (`2721.r1/logs/test-8-red.log`) and **0** restored (`test-9-green.log`).

**2. The test is deterministic.** No wall clock, no sleeps, no threads, no sockets. The literal slot
compares a fixed string; the serialised-bytes slot clones a real `Clip::saveState()` element and
changes exactly one attribute (`id = clip->id() + 1`, or the journalling child's id incremented); the
round-trip slots inject `setSampleStartFrame`/`setSamplePlayLength` and `setId(1000)` against a
`QTemporaryDir`. Every assertion compares a value the test authored.

**3. The fix is at the cause and complete.** The cause is the two normaliser bodies; both now match
only the journalling child (`ClipSerialisationTest.cpp:141-147`, `ClipWarpPersistenceTest.cpp:122-128`)
and both are pinned by two slots each. All four uses of the helpers were checked (two comparison
slots per file) and all four assert the clip element's id by value. `grep` over `tests/` finds exactly
these two definitions - there is no third copy.

**4. No collateral damage.** No product file changed (the branch names
`tests/src/core/ClipSerialisationTest.cpp`, `tests/src/core/ClipWarpPersistenceTest.cpp` and this
report), so old projects load and render exactly as before; the legacy id-less clip path is
untouched. The new assertions add equality checks on values the product already writes; no limit,
validator or command was added, and no test was skipped or weakened.

**5. Code and contract for the "not real" direction.** Not claimed: the verdict is REAL. The
counter-evidence I measured - the revision pair currently absorbs an id-only drift
(`src/core/ProjectIds.cpp:133-170`, `:336-351`) - is reported above rather than hidden, and it is why
the round-1 RED run has the nuance the finding did not state.

## Other findings (not fixed here)

- The same masked helper existed in `tests/src/core/ClipWarpPersistenceTest.cpp`; it is fixed and
  pinned in this branch, listed here so the second test file is explained.
- `ProjectIds::writeRevision` (`src/core/ProjectIds.cpp:336`) is a second detector of an id drift
  through the `rev`/`writer` attributes. Not a defect - it is why the mask was latent.
- The first version of the normaliser check was added by an automatic `qa-fix(2721)` commit
  (`c8f3363057`); it is kept, split and verified here rather than replaced.
