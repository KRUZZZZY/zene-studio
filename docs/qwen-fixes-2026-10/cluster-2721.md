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

## Round 2: the reviewer's blocking item (the normalisers themselves)

Sent back: *"The submitted focused tests pass when both normalizers are reverted to their original
patterns, so they do not detect a recurrence of the normalization defect itself."* Correct - the
round-trip slots compare two real clips whose ids agree, so they stay green under a broad regex.

An automatic `qa-fix(2721)` commit on this branch (`c8f3363057`) had already added a first version of
the missing check. This round makes it load-bearing and shape-faithful, in **both** files that define
a normaliser:

- `tests/src/core/ClipSerialisationTest.cpp:264-292` `normalisationPreservesStableId`, moved after
  `initTestCase` (it now uses the engine) and extended:
  - on a literal, `withoutJournallingIds()` must return the element with `id="42"` **kept** and the
    journalling child `id="N"` (`:268-270`);
  - on the bytes `Clip::saveState()` really writes, two elements that differ **only** in the clip
    element's id must **not** compare equal (`:279-282`), and two that differ **only** in the
    journalling child's id must (`:284-289`).
- `tests/src/core/ClipWarpPersistenceTest.cpp:172-200`: the same three checks through that file's own
  copy of the helper (`makeClip`, `:181-189`).

Nothing else changed: the normalisers stay journalling-only
(`tests/src/core/ClipSerialisationTest.cpp:141-147`, `tests/src/core/ClipWarpPersistenceTest.cpp:122-128`),
the round-trip slots keep their by-value id assertions (`:320`, `:360`; sibling `:230`, `:271`), and
`aRestoredClipsStableIdIsWrittenBackOnTheNextSave` (`:373`) and
`aClipsStableIdSurvivesAProjectSaveAndReopen` (`:719`) are untouched from round 1.

**RED / GREEN on the defect itself** (this is the pair the reviewer asked for):

| Step | Command | Exit |
|---|---|---|
| RED | both normalisers reverted to `id="[0-9]+"` (`logs/normaliser-revert.patch`, 4 lines), build, then `ctest -R '^(ClipSerialisationTest\|ClipWarpPersistenceTest)$' --output-on-failure` | build 0, **ctest 8** - `0% tests passed, 2 tests failed out of 2`; both slots report `withoutJournallingIds(xml)` = `"<sampleclip id=\"N\"><journallingObject id=\"N\"/></sampleclip>"` against the expected `id="42"` (`logs/test-2-red.log`) |
| GREEN | `git apply -R logs/normaliser-revert.patch` (exit 0), build, same ctest | build 0, **ctest 0** - `100% tests passed out of 2` (`logs/test-3-green.log`) |

Per-slot proof in the committed tree: `ClipSerialisationTest` 15 passed / 0 failed and
`ClipWarpPersistenceTest` 9 passed / 0 failed, with `PASS : ...::normalisationPreservesStableId()`
in both (`logs/test-4-slots-a.log`, `logs/test-4-slots-b.log`).

## Round 1: the lost-id detection (kept, and its nuance stated)

- `withoutJournallingIds()` now rewrites only `<journallingObject id="N"`; the clip's own `id` stays
  in the compared bytes.
- Both round-trip slots assert the clip element's id by value (`:320`, `:360`; sibling `:230`,
  `:271`).
- `aRestoredClipsStableIdIsWrittenBackOnTheNextSave` (`:373-400`): a fresh clip wears a different id,
  `restoreState()` hands the authored one back, the next save writes it again.
- `aClipsStableIdSurvivesAProjectSaveAndReopen` (`:719-741`): the id is set to 1000, the project is
  saved, the file states `id="1000"`, and the clip that comes back from `Song::loadProject()` answers
  with 1000. 1000 is a value the loader cannot re-derive (a load resets the counter,
  `src/core/Song.cpp:2188`), and the slot is last in the class on purpose.

Nuance, measured and reported rather than hidden: with the finding's own product regression injected
(`Clip::restoreState()` no longer handing the id back), the **pre-fix** test also fails - an id drift
changes the content fingerprint (`src/core/ProjectIds.cpp:133-170` hashes every attribute except
`rev`/`writer`) and `ProjectIds::writeRevision()` (`:336-351`) then stamps `rev`/`writer`, which the
same comparisons do see. So the escape was latent; with round 2 the defect that caused it (the broad
regex) is now caught directly, without depending on the revision feature.

## Test matrix (procedure step 3)

| Path | Where it is proven |
|---|---|
| Normal round trip, element boundary | `untrimmedClipSerialisesExactlyAsBefore`, `trimmedWindowRoundTrips`, `aRestoredClipsStableIdIsWrittenBackOnTheNextSave` |
| Normal round trip, project boundary | `aClipsStableIdSurvivesAProjectSaveAndReopen`; `wholeProjectWithAWindowRoundTrips` (window values) |
| Failure: the normaliser rewrites the clip's id | RED run above - both `normalisationPreservesStableId` slots fail (ctest 8) |
| Failure: `restoreState()` drops the id | round-1 mutant run, `logs/test-8-red.log` (ctest 8, 4 slots) |
| Exhaustion | not applicable: the stable id is a per-project counter with no cap and the assertions compare equality, not a bound. `ProjectIds` saturation stays covered by `StableTrackIdsTest` / `control-stable-ids*.py`, untouched |
| Reconfiguration (legacy element with no `id`) | product untouched; `Clip::restoreState()`'s `noteLoadAssignment()` branch (`src/core/Clip.cpp:234-236`) and `Song::loadProject`'s id-less clip path (`src/core/Song.cpp:2344-2346`) are unchanged, covered end to end by `tests/control-stable-ids.py` (`ids_assigned`) |
| Audio thread | no product code changed; nothing added to any render path; the only edits are QtTest sources |
| Supported platforms | `QDomDocument`, `QRegularExpression`, `QString`, QtTest only - no Qt-6-only API, no `windows.h` name, no `std::filesystem`, no POSIX absolute-path assertion |

## Commands and their EXIT codes

Logs of this round: `/home/kruzzzzy/.config/kads/zene/state/runs/2721.r2/logs`;
round-1 logs: `/home/kruzzzzy/.config/kads/zene/state/runs/2721.r1/logs`.

| # | Command | Exit |
|---|---|---|
| 1 | `cmake --build build --target ClipSerialisationTest ClipWarpPersistenceTest -j4`, then `ctest -R '^(ClipSerialisationTest\|ClipWarpPersistenceTest)$' --output-on-failure` (fixed normalisers, new checks) | 0 and 0 (`build-1-green.log`, `test-1-green.log`) |
| 2 | same build and ctest with both normalisers reverted to `id="[0-9]+"` (patch written by `git diff` to `normaliser-revert.patch`) | 0 and **8** (`build-2-red.log`, `test-2-red.log`) |
| 3 | `git apply -R .../normaliser-revert.patch` | 0 |
| 4 | same build and ctest, normalisers restored | 0 and **0** (`build-3-green.log`, `test-3-green.log`) |
| 5 | `./build/tests/ClipSerialisationTest` and `./build/tests/ClipWarpPersistenceTest` (per-slot evidence) | 0 (15 passed) and 0 (9 passed) (`test-4-slots-a.log`, `test-4-slots-b.log`) |
| 6 | round 1, product mutant of the finding's regression, new test | build 0, ctest **8** (`2721.r1/logs/build-7-red.log`, `test-8-red.log`) |
| 7 | round 1, product restored | build 0, ctest **0** (`2721.r1/logs/build-8-green.log`, `test-9-green.log`) |
| 8 | round 1, pre-fix test against the same mutant (the nuance) | build 0, ctest **8** (`2721.r1/logs/build-4-mutant-oldtest.log`, `test-5-mutant-oldtest.log`) |
| 9 | round 1, both tests family run | build 0, ctest 0 (`2721.r1/logs/build-9-family.log`, `test-10-family.log`) |
| 10 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | see the gate table below / `gates-2.log` |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 2721` | see `submit-check-2.log` |

## Gates

```
feature-check kads-2721 (base 8e48d6bd3, 4 changed files)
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
(`logs/gates-2.log`).

## Self-check

**1. The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
This is a test-side fix, so there is no product hunk to reverse; the "product change" here is the
normaliser itself, which is the code the finding names. Reverting both normalisers to
`id="[0-9]+"` - the pre-fix code - makes `ctest -R '^(ClipSerialisationTest|ClipWarpPersistenceTest)$'`
exit **8** (`0% tests passed, 2 tests failed out of 2`, both slots showing `id="N"` on the clip
element: `test-2-red.log`); restoring them makes it exit **0** (`test-3-green.log`). Round 1 adds the
second, independent negative control on the product side: `Clip::restoreState()` made to drop the id
gives ctest **8** with 4 failing slots (`2721.r1/logs/test-8-red.log`) and **0** when restored
(`test-9-green.log`).

**2. The test is deterministic.** No wall clock, no sleeps, no threads, no sockets. The normaliser
slot injects its own values: a literal element (`id="42"`, journal `id="123"`), and a real clip from
`Clip::saveState()` cloned with `id = clip->id() + 1` (stable-id case) or with the journalling child's
id incremented (journal case). The round-trip slots use `setSampleStartFrame`/`setSamplePlayLength`
and `setId(1000)` against a `QTemporaryDir`. Every assertion compares a value the test authored.

**3. The fix is at the cause and complete.** The cause is the two normaliser bodies; both now match
only the journalling child (`ClipSerialisationTest.cpp:141-147`,
`ClipWarpPersistenceTest.cpp:122-128`), and both are pinned by their own slot
(`:264`, `:172`). All four uses of the helpers were checked (two comparison slots per file) and all
four now assert the clip element's id by value as well. `grep` over `tests/` finds exactly these two
definitions - no third copy exists.

**4. No collateral damage.** No product file changed (`git diff --stat` for the whole branch names
`tests/src/core/ClipSerialisationTest.cpp`, `tests/src/core/ClipWarpPersistenceTest.cpp` and the
report), so old projects load and render exactly as before; the clip's legacy id-less path is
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
  (`c8f3363057`); it is kept, extended and verified here rather than replaced.
