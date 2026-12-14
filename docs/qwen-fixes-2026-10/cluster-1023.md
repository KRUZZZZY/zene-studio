FIXED

# Cluster 1023: `clip.delete` declares nullable `note_count` as required numeric

## Finding

`clip.delete` (`src/core/ControlCommandsClip.cpp:380-461`) returns `control::clipState(ref)` on its
dry-run path, but declared the reply's `note_count` with the bare `control::numberProperty()` while
`clip.add` declares the same field `control::nullable(control::numberProperty())`
(`src/core/ControlCommandsClip.cpp:117`).

## Verdict: REAL, with the evidence seen this session

- **The state carries null.** `control::clipState()` inserts `note_count` as `QJsonValue::Null`
  whenever the clip is not a `MidiClip` — an audio (`SampleClip`) clip carries no note list:
  `src/core/ControlEditSupport.cpp:319-324`.
- **That state is the dry-run reply.** The handler builds `QJsonObject snapshot = control::clipState(ref)`
  (`src/core/ControlCommandsClip.cpp:425`), and the dry-run branch returns it whole:
  `QJsonObject preview = snapshot;` … `return ControlResult::success(preview)` (`:432-435`).
- **The declaration refused it.** Before this fix, line 408 of the same file read
  `{QStringLiteral("note_count"), control::numberProperty()}` — `{"type":"number"}` and nothing else.
  `checkType` (`src/core/ControlSchema.cpp:66-82`) has no null case for a bare `number`, so the reply
  was a violation of the command's own published contract.
- **A checked dispatch turns that into a refusal.** `control::finishResult` (`src/core/ControlSchema.cpp:245-258`,
  declaration `include/ControlResultCheck.h:61-62`) validates every successful reply against its
  `resultSchema` when `ZENE_CONTROL_CHECK_RESULTS` is set and replaces it with
  `ControlErrorKind::Refused` ("%1 broke its own resultSchema …"). Every in-process test target runs
  with it set (`tests/CMakeLists.txt:2709-2711`).
- **Seen, not inferred.** With the product change reverted, the new test failed with
  `FAIL! : ControlEditCommandsTest::clipDeleteDeclaresItsNoteCountNullable() 'preview.ok' returned FALSE.
  (clip.delete broke its own resultSchema (ZENE_CONTROL_CHECK_RESULTS): result.note_count: expected number)`
  (`logs/test-07-red-proof.log`).

The real (non-dry-run) delete does **not** carry `note_count` — it answers with `deleted`, `track`,
`dry_run` and the internal transaction only (`src/core/ControlCommandsClip.cpp:451-458`) — so the
dry run is the one route the finding's "when: dry-run an audio clip" describes, and the declaration
is what was wrong.

## Fix

One property, at the cause, in `src/core/ControlCommandsClip.cpp:408-411`:

```cpp
// null for an audio clip, which has no note list: control::clipState()
// reports that fact as null rather than 0, and the dry-run reply carries
// the whole clip state back. The same pair clip.add declares.
{QStringLiteral("note_count"), control::nullable(control::numberProperty())},
```

`control::nullable()` (`src/core/ControlVocabulary.cpp:108-115`) widens the type to
`["number","null"]`; `checkType` already accepts a list of type names
(`src/core/ControlSchema.cpp:66-82`). No reply value, no handler and no other schema changed.

## Callers and siblings checked

- `clip.add` — `src/core/ControlCommandsClip.cpp:117` already declares `note_count` nullable. That is
  the form this fix copies; `clip.add`'s reply comes from the same `clipState()` (`:162`) so the two
  now agree.
- `roll.get_state` — `src/core/ControlCommandsNotes.cpp:480` declares `note_count` an
  `integerProperty`, and may do so: its handler resolves a **MidiClip** through
  `control::resolveMidiClip` (`:509-511`) and refuses an audio clip before `rollState()` runs, so it
  can never see the null.
- `arrangement.get_state` — its `clips` property is an untyped array
  (`src/core/ControlCommandsArrangementState.cpp:76`), so no per-field result check applies to the
  clip states it publishes (`:85`). Unchanged.
- Every other `note_count` in `src/` is computed by its own handler from `MidiClip::notes().size()`
  or a file model (`ControlCommandsChordWrite.cpp`, `ControlCommandsGrooveEdit.cpp`,
  `ControlCommandsNoteRandom.cpp`, `ControlCommandsNoteSlide.cpp`, `ControlCommandsNoteStepInput.cpp`,
  `ControlCommandsClipImportFile.cpp`, `ControlCommandsDawProject.cpp`) and is genuinely numeric.
  `grep note_count src/` returns no other result-schema declaration.
- The real delete and the transaction payload are untouched: declaring the field nullable cannot
  weaken a reply that does not carry it, and `__transaction` is stripped before the check
  (`src/core/ControlSchema.cpp:247`).
- `tests/checked-coverage-unreached.txt` does not list `clip.delete` (it is already reached under
  result checks), so no ratchet line had to move; `ControlCommandsSnapshot` compares id sets
  (`tests/control-commands-snapshot.py`), which this change does not move — it passed.

## Test matrix

| path | how it is covered | result |
| --- | --- | --- |
| normal path, audio clip | new `clipDeleteDeclaresItsNoteCountNullable`: `sample.generate` on a fresh sample track, then `clip.delete` with `dry_run: true`; asserts the success, `note_count` null, no schema violation, and the declared type `number|null` | RED before, PASS after |
| normal path, MIDI clip (sibling) | `ArrangementModesTest` deletes a MIDI clip through `clip.delete` (`tests/src/core/ArrangementModesTest.cpp:267`) with result checks on | PASS |
| failure path | a malformed or absent clip id is refused by `control::resolveClip` before any schema is consulted (`src/core/ControlCommandsClip.cpp:421-424`), and `finishResult` returns early for a failed result (`src/core/ControlSchema.cpp:248`), so the declaration cannot change it; `ControlEditCommandsTest::malformedAndAbsentIdsAreTyped` | PASS |
| exhaustion | not applicable: the change declares a JSON property once at registration; no buffer, count or allocation is involved | — |
| reconfiguration | not applicable: no mode, option or limit is read by the changed code; `arrangement.modes` behaviour is `ArrangementModesTest`'s subject and passes | — |
| audio thread | none of the changed code runs there: the schema is a `QJsonObject` built in `registerClipDelete` on the control thread; no allocation, lock, wait or log was added to any process/render path | — |
| platform build | a property in an existing `.cpp` using the shared vocabulary (`src/core/ControlVocabulary.cpp`), no new header or API; the tree builds it with Qt 5 and Qt 6/MSVC today | `zene` and the test rebuilt here (logs `build-7`, `build-8`) |

## Commands and exit codes (all seen this session; logs in the run's log folder)

RED/GREEN proof, `4b`, with the final test and the final product file:

| command | log | exit |
| --- | --- | --- |
| `git diff -- src/core/ControlCommandsClip.cpp > …/logs/fix.patch` | `fix.patch` | `DIFF_EXIT=0` |
| `git apply -R …/logs/fix.patch` | — | `APPLY_REVERSE_EXIT=0` |
| `cmake --build build --target ControlEditCommandsTest zene -j4` | `build-7-red-proof.log` | `BUILD_EXIT=0` |
| `cd build/tests && ctest -R "^ControlEditCommandsTest$" --output-on-failure` | `test-07-red-proof.log` | `TEST_EXIT=8` (FAIL — the message quoted above) |
| `git apply …/logs/fix.patch` | — | `APPLY_EXIT=0` |
| `cmake --build build --target ControlEditCommandsTest zene -j4` | `build-8-green-proof.log` | `BUILD_EXIT=0` |
| `cd build/tests && ctest -R "^ControlEditCommandsTest$" --output-on-failure` | `test-08-green-proof.log` | `TEST_EXIT=0` (PASS) |

The first RED of the same test, before I reordered its assertions so the failure is the reply-level
refusal rather than the declaration check: `test-01-red.log`, `EXIT=8`,
`FAIL! : … 'declaredType.isArray() && …' returned FALSE. (clip.delete's note_count must declare
number|null, the pair clip.add publishes)`.

Family (`ctest -R` over the tests that read this schema or this state), final tree:

| command | log | exit |
| --- | --- | --- |
| `cd build/tests && ctest -R "^(ControlEditCommandsTest|ControlRegistryTest|ControlResultSchemaTest|ControlSampleStereoTest|ArrangementModesTest|ControlCommandsSnapshot)$" --output-on-failure` | `test-09-family-final.log` | `EXIT=0`, 6/6 passed |

Gates:

| command | log | exit |
| --- | --- | --- |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-2.log` | `EXIT=0`, `RESULT: PASS` (8/8 PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

No registration edit was needed: `src/core/ControlCommandsClip.cpp`,
`tests/src/core/ControlEditCommandsTest.cpp` and `tests/src/core/ControlEditCommandsTestParts2.h`
are already in `tests/fork-sources.txt`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `test-07-red-proof.log`, `TEST_EXIT=8`,
  `FAIL! : ControlEditCommandsTest::clipDeleteDeclaresItsNoteCountNullable() 'preview.ok' returned FALSE.
  (clip.delete broke its own resultSchema (ZENE_CONTROL_CHECK_RESULTS): result.note_count: expected number)`.
  With the fix: `test-08-green-proof.log`, `TEST_EXIT=0`. Both runs rebuilt first
  (`build-7-red-proof.log`, `build-8-green-proof.log`, `BUILD_EXIT=0`).
- **The test is deterministic.** No clock, sleep, timer or worker thread: the fixture is
  `revtest::addTrack("sample")` plus `sample.generate` (`kind: white`, fixed length 192), the
  assertions read the registry's synchronous `invoke()` reply, and the only state it inspects is the
  clip list from `arrangement.get_state`. There is no injected timestamp because nothing in the
  changed code reads time. `QVERIFY`/`QVERIFY2` are used, not `Q_ASSERT`; no `QSKIP`, `QEXPECT_FAIL`
  or sleep appears anywhere in the new code.
- **The fix is at the cause and complete.** The cause is the declaration of a field the model
  reports as null; the fix is that one property (`src/core/ControlCommandsClip.cpp:408-411`). The
  caller sweep is above: `clip.add` (already nullable), `roll.get_state` (MidiClip-only handler),
  `arrangement.get_state` (untyped array), and every other `note_count` producer in `src/` (its own
  numeric value). The real-delete reply carries no `note_count`, so nothing else moved.
- **No collateral damage.** The change is a schema declaration: no serialization, save format,
  project loader, undo record or handler changed, so old projects load exactly as before. Nothing
  added a limit or a check that could reject another caller — the one field widened is *more*
  permissive, and the response values are unchanged (the test still requires `note_count` to be null
  for an audio clip and the numeric route is still declared). `ControlSampleStereoTest` (audio clip
  state), `ControlRegistryTest` (declared schemas), `ControlResultSchemaTest`,
  `ArrangementModesTest` (MIDI `clip.delete`) and `ControlCommandsSnapshot` all pass
  (`test-09-family-final.log`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — the verdict is FIXED. The
  pre-fix line is quoted above and the RED log is the proof it was live on this branch.

## Other findings

- `control::clipState()` is published inside `arrangement.get_state`'s untyped `clips` array
  (`src/core/ControlCommandsArrangementState.cpp:76`), so those per-clip objects are the only replies
  carrying `note_count` that no result check can see. Not a defect of this cluster, and not touched.
- `roll.get_state` declares `note_count` an integer while it publishes the same clip state; it is
  consistent only because its handler refuses a non-MIDI clip. If that refusal is ever relaxed, the
  field has to become nullable there too.
