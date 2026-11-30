FIXED

# Cluster new-p20-102 — the provenance loader accepted a `<z:change>` whose required value is empty

Finding (Luna patrol, BUG 3): `src/core/ProvenanceSection.cpp:182` checked the four required entry
attributes for PRESENCE only, so `command=""`, `actor=""`, `instance=""` or `at=""` was adopted as
recorded history. The writer always fills all four with a nonempty value.

## Verdict: REAL (before the fix, at base 34b5e30a2 in this worktree)

| Evidence | Where |
|---|---|
| the loader asked only whether the attribute exists: `if (!element.hasAttribute(QLatin1String(required))) { return false; }` over `{"at", "actor", "instance", "command"}` | `src/core/ProvenanceSection.cpp:182-190` at base (the removed line is in `logs/fix.patch`) |
| the writer's values come from `recordChange`, which always supplies one: `change.at = QDateTime::currentDateTimeUtc().toString(Qt::ISODate)` (never empty), `change.actor = currentActor()` (`"human"`/`"agent"`, `:70-73`), `change.instance = ProjectIds::writerInstance()` (a 12-character UUID fragment, `src/core/ProjectIds.cpp:276-282`), `change.command = command` (a registered command id, `src/core/ControlRegistry.cpp:602`, `:633`, `src/core/ControlRegistryRecords.cpp:156`) | `src/core/ProvenanceSection.cpp:368-375` |
| the writer emits the four unconditionally, so an empty value in a file is a shape it cannot have produced: `child.setAttribute(QStringLiteral("command"), change.command);` and the three beside it | `src/core/ProvenanceSection.cpp:438-441` |
| a claimed section reports the empty command as history: `Section::load` returns true, `m_changes = parsed` | `src/core/ProvenanceSection.cpp:332-365` |
| the refusal is what the caller expects: `Song::restoreNamedSection` claims only when `load` answers true, otherwise the element is captured verbatim as unclaimed | `src/core/Song.cpp:2962-2971`, `:2252` (`captureUnclaimed`, `src/core/UnclaimedElements.cpp:33`) |
| the other path into the loader is the same contract: an undo-snapshot restore clears the section and loads the snapshot's log, ignoring a refusal (the section stays empty, as before) | `src/core/SongUndoSnapshot.cpp:140-141` |

Reproduced before changing anything: the new slots failed with the product code at base — `ctest -R ProvenanceSectionTest` exited 8 with `FAIL! ... an entry whose at is EMPTY must be refused ...` (`logs/test-1-red.log`), and the file-level slot failed with `heldChanges().isEmpty() returned FALSE` (`logs/test-10-revert.log`, run after the test moved to its own binary).

## Fix (product code, 1 file, +14/-7 in that file)

`hasRequiredAttributes()` now asks for a VALUE, not for the attribute's presence
(`src/core/ProvenanceSection.cpp:189-196`):

```cpp
for (const char* required : {"at", "actor", "instance", "command"})
{
	if (element.attribute(QLatin1String(required)).isEmpty()) { return false; }
}
return true;
```

`element.attribute()` answers an absent attribute with an empty string, so one check covers both the
absent and the empty case; the `seq` check (positive, canonical decimal spelling) is unchanged and
still runs after it. Nothing else in the loader moved: the version check, the supported-attribute
whitelist, the strictly-ascending order and the exhausted-sequence refusal are as they were.

### Callers, siblings and the wider types (checked, consistent)

- `Song::restoreNamedSection` (`src/core/Song.cpp:2962-2971`) claims the section only on `true`;
  a refusal leaves it unclaimed, which is the path `captureUnclaimed`/`reemitUnclaimed`
  (`src/core/UnclaimedElements.cpp:33`, `:47`) already preserves verbatim. No change needed.
- `SongUndoSnapshot.cpp:140-141` is the second caller; it ignores the result and the section stays
  empty on a refusal, which is its behaviour for every refused snapshot log already.
- `hasOnlySupportedAttributes` (the sibling whitelist, `:199-215`) still refuses unknown attributes;
  `parseChange` is the only caller of the changed helper, through `parseEntries` (one path).
- Optional attributes (`target`, `before`, `after`, `nested`) are untouched: the writer omits them
  when empty, and refusing an empty optional stays out of this fix (see Other findings).
- A legitimate history is not rejected: the positive-control slot adopts the same entry with all
  four values spelled, and every round-trip slot in `ProvenanceSectionTest` and
  `ProvenanceVersionTest` still passes (`logs/test-12-family.log`).
- Realtime: `Section::load` runs on the UI thread only (project load and undo-snapshot restore);
  no per-period code, no allocation, lock, wait or log was added anywhere.
- No header changed (the declaration is untouched), no control command added or removed, no undo
  step touched.

## Regression test

`tests/src/core/ProvenanceValueShapeTest.cpp` (new binary, Test #452; registered in
`tests/CMakeLists.txt`, `tests/all-sources.txt`, `tests/fork-sources.txt`). It has its own file
because adding the slots to `tests/src/core/ProvenanceSectionTest.cpp` pushed that suite to 547 code
lines and the file-length ratchet failed it as a new over-500 item (`logs/gates-1.log`, `FAIL
file-length NEW: ... (547)`); re-anchoring the gate is not allowed, so the regression moved out, as
`cluster-102` did for the same reason.

Deterministic: no clock, no sleeps, no threads. The fixtures are literal XML strings and a pristine
project the suite saves once in `initTestCase`; the loader is synchronous.

| Path | Slot | Assertion |
|---|---|---|
| failure (the bug) | `anEntryWithAnEmptyRequiredValueIsRefused` (`:153`) | for each of `at`, `actor`, `instance`, `command` emptied in turn: `load` returns false, and the held count and last seq are unchanged (nothing claimed). The fixture asserts the attribute is PRESENT and empty, so it cannot pass by testing absence |
| normal (positive control) | `anEntryWithEveryRequiredValueSpelledIsAdopted` (`:182`) | the same entry with all four values spelled is adopted with every value verbatim — the check does not reject real history |
| failure, file level | `aSectionWithAnEmptyRequiredValueIsPreservedWhenTheProjectIsResaved` (`:203`) | a project carrying `command=""` loads with NO claimed history, and after a resave the section still carries two entries, the empty command among them, untouched |
| exhaustion | existing `anExhaustedSequenceIsRefusedRatherThanWrappedToZero` in `ProvenanceSectionTest` | unchanged and still passing: the value check runs before the sequence arithmetic and does not touch it |
| reconfiguration | n/a | the loader has no knob; the `v="1"`/`v="2"` handling is `ProvenanceVersionTest`, still passing |
| audio thread | n/a | the loader is UI-thread only (callers above); nothing per-period changed |
| platforms | — | QDom and QString only (`QLatin1String`, `QString::isEmpty`, `QDomElement::attribute`), no Qt-6-only API; builds the same on Qt 5 and MSVC |

## Commands and exit codes (copied from the logs in the run's log folder)

Run folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-102.r2/logs`.
CTest commands ran from `build/tests`; builds from the worktree root.

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target ProvenanceSectionTest -j4` (test first lived in that suite, product code at base) | 0 | `build-1-red.log` |
| `ctest -R ProvenanceSectionTest --output-on-failure` (base product code) | **8** — `FAIL! ... an entry whose at is EMPTY must be refused`, and the file-level slot `heldChanges().isEmpty()` FALSE | `test-1-red.log` |
| `cmake --build build --target zene ProvenanceSectionTest ProvenanceVersionTest -j4` (fix applied) | 0 | `build-2-green.log` |
| `ctest -R 'ProvenanceSectionTest\|ProvenanceVersionTest' --output-on-failure` | **0** | `test-2-green.log` |
| `cmake --build build --target zene ProvenanceSectionTest ProvenanceVersionTest -j4` then the family ctest below | 0 | `build-3-family.log` |
| `ctest -R 'ProvenanceSectionTest\|ProvenanceVersionTest\|DocumentIndexTest\|ProjectRevIdsTest\|ControlRegistryNestingTest\|ControlSuccessPathsTest\|UndoHistoryPersistenceTest'` | 8 — 6/7 pass; `ControlSuccessPathsTest` fails on three pre-existing environment failures (see below) | `test-3-family.log` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (test inside the old suite) | **1** — `FAIL file-length NEW: new file over 500 lines: tests/src/core/ProvenanceSectionTest.cpp (547)` | `gates-1.log` |
| `cmake --build build --target ProvenanceSectionTest -j4` (regenerates CMake for the new target) | 0 | `build-7-regen.log` |
| `ctest -N -R ProvenanceValueShapeTest` | 0 — `Test #452: ProvenanceValueShapeTest` | `probe-2.log` |
| `cmake --build build --target ProvenanceValueShapeTest -j4` | 0 | `build-8-new-target.log` |
| `ctest -R ProvenanceValueShapeTest --output-on-failure` (fix applied) | **0** — 1/1 passed | `test-9-new-green.log` |

Procedure step 4b on the delivered test (`tests/src/core/ProvenanceValueShapeTest.cpp`):

| Command | Exit | Log |
|---|---:|---|
| `git diff -- src/core/ProvenanceSection.cpp > .../logs/fix.patch` | 0 | patch |
| `git apply -R .../logs/fix.patch` | 0 | |
| `cmake --build build --target ProvenanceValueShapeTest -j4` (base product code) | 0 | `build-9-revert.log` |
| `ctest -R ProvenanceValueShapeTest --output-on-failure` | **8** — 3 passed, 2 failed: `:172` `an entry whose at is EMPTY must be refused` and `:224` `a section carrying an empty command must not be claimed as recorded history` | `test-10-revert.log` |
| `git apply .../logs/fix.patch` | 0 | |
| `cmake --build build --target ProvenanceValueShapeTest ProvenanceSectionTest -j4` | 0 | `build-10-reapply.log` |
| `ctest -R ProvenanceValueShapeTest --output-on-failure` | **0** — 1/1 passed | `test-11-reapply.log` |

Family after the move, and the pre-existing `ControlSuccessPathsTest` failures measured on BOTH sides:

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target zene ProvenanceSectionTest ProvenanceVersionTest ProvenanceValueShapeTest DocumentIndexTest ProjectRevIdsTest ControlRegistryNestingTest ControlSuccessPathsTest UndoHistoryPersistenceTest -j4` | 0 | `build-11-family.log` |
| `ctest -R 'ProvenanceSectionTest\|ProvenanceVersionTest\|ProvenanceValueShapeTest\|DocumentIndexTest\|ProjectRevIdsTest\|ControlRegistryNestingTest\|ControlSuccessPathsTest\|UndoHistoryPersistenceTest'` | 8 — 7/8 pass (ProvenanceSection, ProvenanceVersion, ProvenanceValueShape, DocumentIndex, ProjectRevIds, ControlRegistryNesting, UndoHistoryPersistence); only `ControlSuccessPathsTest` fails | `test-12-family.log` |
| `ctest -R ControlSuccessPathsTest` with the product fix REVERTED | 8 — 15 passed, 3 failed: `controllerFeedbackTakeoverAndTemplates` (template write under `/home/kruzzzzy/Documents/Zene Studio/presets/controller-templates/`), `failedBuiltInDocumentKeepsCurrentSession` (`QDir().mkpath(cacheLocation)` FALSE), `failedBuiltInDocumentSaveKeepsCurrentSession` (`QDir().mkpath(templateDir)` FALSE) | `test-5-controls-base.log` |
| the same, with the fix applied | 8 — the same three failures, same totals (15 passed, 3 failed) | `test-7-controls-green.log` |

The three `ControlSuccessPathsTest` failures are identical with and without this change and are
environment failures (the app's template/cache directories under the home folder cannot be created
here), not collateral damage.

Gates, final (`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`, unpiped, after
commit `51af11717e`):

| Gate | Exit |
|---|---:|
| fork-sources | 0 |
| all-sources-reproduce | 0 |
| no-upstream-regression | 0 |
| check-namespace | 0 |
| no-tautology | 0 |
| doc-figures | 0 |
| complexity (no new item in your files) | 0 |
| file-length (no new item in your files) | 0 |
| `RESULT: PASS` / script exit | **0** |

Log: `gates-3.log`. The earlier run after adding the file but before committing it exits 1 on
`fork-sources` and `all-sources-reproduce` because both manifests derive from git and an untracked
file is not derivable yet (`gates-2.log`); the commit is what makes them reproduce, and the gate then
passes with no edit to either list beyond the registered entry.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Delivered test:
  `git apply -R logs/fix.patch` (exit 0), `cmake --build build --target ProvenanceValueShapeTest -j4`
  (exit 0), `ctest -R ProvenanceValueShapeTest --output-on-failure` → **exit 8**, 3 passed / 2 failed
  at `ProvenanceValueShapeTest.cpp:172` and `:224` (`test-10-revert.log`); `git apply logs/fix.patch`
  (exit 0), rebuild (exit 0), same ctest → **exit 0**, 1/1 passed (`test-11-reapply.log`).
- **The test is deterministic.** Literal XML fixtures, one pristine save in `initTestCase`, a
  synchronous `Section::load` and a synchronous `loadProject`/`saveProjectFile`; no timer, sleep,
  thread or tolerance window anywhere in the suite.
- **The fix is at the cause and complete.** `hasRequiredAttributes` is the single predicate that
  decides an entry is writer-shaped; both `Section::load` callers (`Song.cpp:2967`,
  `SongUndoSnapshot.cpp:141`) already treat `false` as "claim nothing, preserve the element", so the
  value check reaches every path with no further edit. See "Callers, siblings and the wider types".
- **No collateral damage.** No save format, command, result key or undo step changed. Files written by
  this writer never carry an empty required value, so existing projects load exactly as before; the
  positive-control slot and every round-trip suite still pass (`test-12-family.log`). The check rejects
  nothing legitimate: the writer's four values are an ISO instant, `human`/`agent`, the process
  instance token and a registered command id.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the base code
  that made it REAL is quoted above and removed in `logs/fix.patch`.
- **Registration and gates.** New product file registered in `tests/fork-sources.txt` and
  `tests/all-sources.txt`; the test binary added to `tests/CMakeLists.txt` with
  `QT_QPA_PLATFORM=offscreen`; both list files keep their trailing newline. All eight gates PASS
  (`gates-3.log`, exit 0); complexity reports no new item over the limit in my files, so every new
  function (helpers and slots alike) is at or under CCN 10.
- **Realtime, undo and commands.** Nothing new on the audio thread (no code path there changed, no
  allocation, lock, wait or log added). No control command added or removed, so the
  ControlCommandsSnapshot canary is untouched; no undo step is created, coalesced or dropped.
- **What is not verified here.** Hosted Qt 5 / MSVC builds were not run on this box; the new test uses
  only QDom/QString API that both Qt versions provide. Local TSan does not run on this machine, and no
  concurrency was introduced, so no race reasoning beyond "the loader stays on the UI thread" applies.

## Other findings

- The loader still accepts an EMPTY OPTIONAL attribute (`target=""`, `before=""`, `after=""`,
  `nested=""`) in a claimed section, which the next save drops because `writeTo` omits empty
  optionals — the same append-only rewrite the required-value check exists to prevent. Out of this
  finding's scope (it names the required four) and not fixed here.
- `ControlSuccessPathsTest` fails on this machine on every run, with and without this change: the
  template/cache directories under `/home/kruzzzzy/Documents/Zene Studio/presets/controller-templates/`
  cannot be created (`QDir().mkpath(...)` FALSE). Environmental, unrelated to provenance.
