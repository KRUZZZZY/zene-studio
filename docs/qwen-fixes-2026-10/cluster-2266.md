FALSE-POSITIVE

# Cluster 2266 - "Restored journal IDs overflow signed parsing"

## The finding

`src/core/JournallingObject.cpp:110` (historical; `:133` on this branch):

```cpp
const jo_id_t new_id = node.toElement().attribute( "id" ).toInt();
if( new_id )
{
	changeID( new_id );
}
```

The claim: `toInt()` cannot parse unsigned journal ids above `INT_MAX`; "since journal
IDs carry the high bit", loading an object whose saved id is greater than 2147483647
makes `new_id` 0, skips `changeID()`, and leaves the object with a fresh id, so undo
steps that name the saved id no longer apply to it. Proposed fix: a checked unsigned
parse matching `jo_id_t`.

## Verdict: FALSE-POSITIVE

Journal ids in this tree are 24-bit values, `[2^23, 2^24)`. No id the product writes,
and no id any historical LMMS/Zene file can carry, is above `INT_MAX`, so `toInt()`
never overflows on this path.

Evidence (all read this session, at `HEAD` = the commit named in `proof.json`):

1. The type is unsigned 32-bit: `include/LmmsTypes.h:50`
   `using jo_id_t = std::uint32_t; // (unique) ID of a journalling object`.
2. The "high bit" the finding means is bit 23 of a 24-bit id space, not the sign bit:
   `src/core/ProjectJournal.cpp:43` `static const int EO_ID_MSB = 1 << 23;`.
3. Every id the allocator hands out is masked into that space:
   `src/core/ProjectJournal.cpp:336`
   `for (jo_id_t tid = fastRand(); m_joIDs.contains(id = tid % EO_ID_MSB | EO_ID_MSB); tid++) {}`
   so `id` is in `[8388608, 16777215]`. `16777215 < 2147483647`
   (arithmetic re-run this session: `logs/evidence-2-history.log`).
4. The writer that produces the attribute the reader parses emits that same raw value:
   `src/core/JournallingObject.cpp:91` `journalNode.setAttribute( "id", id() );`.
   The model side emits `ProjectJournal::idToWrite(id)` (`src/core/AutomatableModel.cpp:260`,
   `include/ProjectJournal.h:382`), which clears bit 23 for project files and keeps the
   raw value only inside an undo snapshot - smaller or equal, never above `INT_MAX`.
5. No other code can insert a larger id into the journal map: `reallocID` is reached
   only from `freeID` (`include/ProjectJournal.h:373`, writes `nullptr`) and from
   `changeID` (`src/core/JournallingObject.cpp:177`). `changeID` is protected and has
   exactly three callers, all of them parsing with `toInt`
   (`src/core/JournallingObject.cpp:136`, `src/core/AutomatableModel.cpp:429` and `:454`),
   which cannot produce a value above `INT_MAX` by construction.
6. History: the pre-2016 allocator was bounded too. `git show f97b431c8d`
   ("Split journal ID range between new and loaded elements") removes
   `const jo_id_t EO_ID_MAX = (1 << 23)-1;` and
   `id = (jo_id_t)rand()*(jo_id_t)rand() % EO_ID_MAX` (`logs/evidence-2-history.log`).
   So no older project file contains a journal id above `INT_MAX` either.

What *would* happen for a hand-edited id above `INT_MAX`: `QString::toInt()` returns 0
when the conversion fails (Qt 6 docs, `qstring.html`, `toInt`), `new_id` is 0 and the
`if( new_id )` guard at `:134` keeps the fresh session id. That is the documented
fallback for "this object has no saved id" (the comment block at `:111-127`), and it is
only reachable from data the product does not write.

## Siblings and callers checked

| site | parses | value range | consistent? |
|---|---|---|---|
| `src/core/JournallingObject.cpp:133` | `<journallingObject id=...>` | `[2^23, 2^24)` (raw) | yes, the finding's site |
| `src/core/AutomatableModel.cpp:429` | model element/form `id` | `[0, 2^23)` (file) or `[2^23, 2^24)` (snapshot) | yes |
| `src/core/AutomatableModel.cpp:454` | `<name>-jid` snapshot attribute | `[2^23, 2^24)` (raw `id()`, written at `:287`; absent when unjournalled) | yes |
| `src/core/DataFile.cpp:3008` (`findIds`) | every `id` attribute, for `upgrade_1_0_99` | the writers above | yes |

All four use `toInt()` on values the writers bound below `INT_MAX`; none needed a change.

## Test matrix (and why no regression test ships with this report)

| path | what a test would need | result |
|---|---|---|
| normal restore | an object saved with a real id, restored twice, then an undo step naming it still applies | covered: `UndoHistoryPersistenceTest::aSavedHistoryUndoesToEveryPreEditState` calls `idRemappingSurvivesTwoRestores` (`tests/src/core/UndoHistoryPersistenceTest.cpp:278`) - green, `logs/test-1.log` |
| failure (id > `INT_MAX`) | a supported way to obtain such an id | missing by construction: `allocID` cannot make one (`ProjectJournal.cpp:336`), the reader rejects one (`toInt` -> 0) and no writer emits one. A fixture would have to hand-write an id the format does not support, which is not a product contract and would not be a regression test for this code |
| exhaustion | ids filling the 24-bit space | every candidate is masked (`tid % EO_ID_MSB \| EO_ID_MSB`), so even a wrapped `tid` yields an id in `[2^23, 2^24)`; the space holds 8.4M ids and is not touched by this finding |
| reconfiguration | a setting that changes the id space | none exists |
| audio thread | n/a | `restoreState` runs on the load/undo path (GUI/control thread); this report changes no code, so nothing new can run anywhere |
| platform builds | n/a | no change; the parse is `QString`/`QDom` API available on Qt 5.15 and Qt 6 |

The prerequisite for a red test is a journal id above `INT_MAX`; the product cannot
produce one and the reader does not accept one. That is why the closure is a
code-reference claim rather than a regression test.

## What was run

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target JournallingObjectRestoreTest UndoHistoryPersistenceTest -j4` | `build-1.log` | 0 |
| 2 | `ctest -R '^(JournallingObjectRestoreTest\|UndoHistoryPersistenceTest)$' --output-on-failure` (from `build/tests`) | `test-1.log` | 0 (2/2 passed) |
| 3 | `python3 .../feature_check.py <worktree>` | `gates-1.log` | 0 (`RESULT: PASS`, all eight rows PASS) |
| 4 | `python3 .../submit_check.py <worktree> 2266` | `submit-check-1.log` | 0 (`RESULT: PASS - submit`, all five rows PASS, five ASK items answered above) |

The code reads used as evidence are in `logs/evidence-1-code.log` and
`logs/evidence-2-history.log` (both EXIT 0).

## Self-check

The completion check's five questions, answered in order:

1. **Regression test red/green:** not applicable, and deliberately so. This report
   changes no product code (`git diff` against the base has no `src/`, `include/` or
   `plugins/` path), so there is no change to revert. A test written for the finding
   would have to fabricate an id above `INT_MAX`; the writer cannot produce one
   (`ProjectJournal.cpp:336`), so such a test would prove nothing about the product and
   would pass before and after any "fix".
2. **Determinism:** no test added; nothing here depends on time, sleeps or races. The
   two tests run to show the normal path are the existing deterministic ones
   (`test-1.log`, 0.65 s total, no timing assertions).
3. **Cause and completeness:** three `toInt()` callers of journal ids exist
   (`JournallingObject.cpp:133`, `AutomatableModel.cpp:429`, `:454`) plus the document
   scanner `DataFile.cpp:3008`; all four are listed in the table above and all four
   receive only values below `INT_MAX` from the writers (`ProjectJournal.cpp:336`,
   `AutomatableModel.cpp:260`, `ProjectJournal.h:382`). Nothing is left unparsed that the
   product writes.
4. **No collateral damage:** no code changed, so old projects load exactly as before.
   No limit or check was added, so no caller can be newly rejected or newly accepted.
5. **FALSE-POSITIVE evidence:** `include/LmmsTypes.h:50` (unsigned type),
   `src/core/ProjectJournal.cpp:43` (`EO_ID_MSB = 1 << 23`),
   `src/core/ProjectJournal.cpp:336` (allocator bound), `src/core/JournallingObject.cpp:91`
   (writer) and `:133` (reader), plus `git show f97b431c8d` for the historical bound.

## Other findings

- The signed parse is a latent robustness gap for *hand-edited* files: an id above
  `INT_MAX` is dropped silently instead of being reported. It is not product-reachable
  and is not changed here (change only the buggy behaviour).
- `src/core/AutomatableModel.cpp:429` calls `changeID( 0 )` unconditionally when a model
  element carries no `id` attribute, which frees the model's fresh id and registers it
  as id 0. Pre-existing upstream behaviour, outside this finding, not investigated
  further.
