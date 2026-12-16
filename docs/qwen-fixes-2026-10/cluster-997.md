FIXED

# Cluster 997 — Undoing a browser tag edit fails if its file was deleted

## Verdict

FIXED. The bug was REAL and is fixed at the cause. A tag/category edit whose
audio file was deleted outside the app could not be undone: `control.undo`
refused `not_found` ("... is not a file") and left the tag-store edit in
place, even though the transaction claims unconditional reversibility and the
tag store itself needs no audio file.

## Evidence (verified this session)

- `src/core/ControlBrowserSupport.cpp:347-354` — `readBrowserFileArgument`
  canonicalises, then refuses a missing file:
  `if (!QFileInfo(canonical).isFile())` → `NotFound '%1 is not a file'`.
- `src/core/ControlBrowserSupport.cpp:359-365` — `readBrowserTagArguments`
  delegates straight to that reader.
- `src/core/ControlCommandsBrowserTags.cpp:101` (`tagAdd`), `:141`
  (`tagRemove`), `:199` (`categorySet`), `:248` (`categoryClear`) — all four
  handlers read through the existence-checked readers before any store write.
- `src/core/ControlBrowserSupport.cpp:479-491` — `browserTagTransaction`
  builds inverse args `{path, tag}` and marks the transaction reversible
  unconditionally (`transactionPayload(..., true, mechanism)`); categories
  likewise at `:502-518`.
- `src/core/ControlCommandsControl.cpp:392-395` — `undoByCommand` replays the
  recorded inverse with a plain `registry.invoke(op, args)`; no bypass existed.
- `src/core/BrowserTagStore.cpp:295-308` (`add`), `:319-332` (`remove`),
  `:373-384` (`setCategory`) — the store itself has no existence check; it
  keys by `browserCanonicalKey(file)` and saves.
- `src/core/BrowserCatalog.cpp:556-561` — `browserCanonicalKey` falls back to
  `info.absoluteFilePath()` when `canonicalFilePath()` is empty (deleted
  file), so the inverse's recorded key still resolves to the same store key.
- `src/core/ControlCommandsLibraryClips.cpp:510-516` — the GUI undo path
  calls `BrowserTagStore::remove/add` directly with no existence check: the
  working precedent.

## The fix

The readers gain an existence-optional variant used ONLY for undo replay;
direct calls are unchanged. A marker argument cannot work (the args schema
forbids undeclared properties, `src/core/ControlVocabulary.cpp:66`, enforced
at `src/core/ControlRegistry.cpp:255-259`), and a declared arg would leak
into the public command surface — so the bypass is an internal replay context:

1. `include/ControlRegistry.h` — `ControlRegistry::UndoReplayScope` (RAII
   counter) + `undoReplayActive()`. A counter, not a bool, so nested replays
   compose. Handlers all run on the UI thread
   (`src/core/ControlRegistry.cpp:219-230`, `:274`), so the depth is only
   touched there.
2. `src/core/ControlRegistry.cpp` — the counter definition.
3. `src/core/ControlCommandsControl.cpp` (`undoByCommand`) — the inverse
   dispatch runs inside an `UndoReplayScope`. This is the only re-entry
   through which recorded inverses run (control.undo and, via
   `control::undoRecordStep`, control.history_jump); a second undo re-enters
   afresh, so the bypass persists into the inverse's own transaction without
   changing the recorded args.
4. `include/ControlBrowserSupport.h` / `src/core/ControlBrowserSupport.cpp` —
   `readBrowserFileArgument`/`readBrowserTagArguments` take
   `allowMissing = false`; when true, only the `isFile` refusal is skipped
   (empty/relative refusals, exact untrimmed addressing and the canonical key
   are unchanged).
5. `src/core/ControlCommandsBrowserTags.cpp` — `tagAdd`, `tagRemove`,
   `categorySet`, `categoryClear` pass `ControlRegistry::undoReplayActive()`.

No relaxation of the shared reader globally: `browser.peaks`
(`src/core/ControlCommandsBrowser.cpp:181,200`), the thumbnail handler
(`src/core/ControlCommandsBrowserMedia.cpp:120`) and the similar handler
(`src/core/ControlCommandsBrowserIndex.cpp:194`) keep the default strict
reader — they genuinely decode the file. No new commands; the
ControlCommandsSnapshot canary is untouched (schemas unchanged). No audio
thread involvement: handlers run on the UI thread; the scope is one integer
increment/decrement. The tag store is a config JSON file, so no saved-project
compatibility concern; old projects load exactly as before.

## Regression test

`tests/src/core/ControlBrowserTagUndoTest.cpp` (new target
`ControlBrowserTagUndoTest`, ctest #76) —
`tagAndCategoryUndoSurvivesFileDeletion`: writes a fixture wave, tags it,
`QFile::remove`s the fixture, asserts direct `browser.tag.add`/`remove`
still refuse `NotFound` (and category set/clear likewise), then
`control.undo` must succeed with `restored_by == browser.tag.remove` and the
STORE FILE emptied; a second `control.undo` reverses again (inverse of the
inverse); the other direction (remove → delete → undo re-adds) and the
category pair (set → undo clears, second undo sets; clear → undo sets) are
covered the same way. An RAII guard restores the fixtures and empties the
store on exit so a failing run cannot dirty later slots. Deterministic: no
sleeps, no timing. It is a separate binary because
`ControlBrowserCommandsTest.cpp` already holds the base 500 code lines and
the file-length ratchet is not moved for a bug fix (the gate confirmed:
"NEW: new file over 500 lines: tests/src/core/ControlBrowserCommandsTest.cpp
(597)" before the split).

## Commands run (EXIT codes)

- RED (test written, no product fix):
  `cmake --build build --target ControlBrowserCommandsTest -j4` → EXIT=0;
  `ctest -R ControlBrowserCommandsTest --output-on-failure` (from build/tests)
  → EXIT=8 — the new slot failed with "...doomed_997.wav is not a file (the
  browser addresses files, not directories)" at the first undo.
- GREEN (with fix): same build EXIT=0; ctest EXIT=0 (13 passed, 1 failed
  slot → all pass after the split; see logs/test-4.log).
- 4b proof (final layout): `git diff -- <6 product files> > logs/fix.patch`
  (197 lines) → `git apply -R …/fix.patch` EXIT=0; rebuild EXIT=0; ctest
  `ControlBrowserTagUndoTest|ControlBrowserCommandsTest` → RED_EXIT=8 (only
  the new test fails, `is not a file` at ControlBrowserTagUndoTest.cpp:175;
  existing suite passes); `git apply …/fix.patch` EXIT=0; rebuild EXIT=0;
  ctest → GREEN_EXIT=0 (both pass).
- Family: `ctest -R "ControlRegistry|ControlBrowser|UndoHistory"` → EXIT=0,
  11/11 passed (includes ControlRegistryTest, ControlRegistryNestingTest,
  UndoHistoryPersistenceTest, UndoHistoryPanelTest, ControlBrowserSearchRows).
- Gates: `feature_check.py` EXIT=0, RESULT: PASS (all eight gates PASS;
  first run EXIT=1 on the file-length item only, resolved by the split).

Logs: logs/build-1..7.log, logs/test-1..5.log, logs/test-red.log,
logs/test-red2.log, logs/test-green.log, logs/test-green2.log,
logs/test-family2.log, logs/test-family3.log, logs/feature-check.log,
logs/feature-check2.log, logs/fix.patch (run folder
/home/kruzzzzy/.config/kads/zene/state/runs/997.r1/logs).

## Self-check

- Every claim above is backed by a file:line read or a log from this session;
  no result is claimed that was not seen. Unverified: none for the fix itself.
  Local TSan does not run on this box; the replay depth is only touched on
  the UI thread (all handlers dispatch through `runOnUiThread`,
  `src/core/ControlRegistry.cpp:274`), so no race is introduced — reasoned,
  not measured.
- Test inserted in the area's existing test file where possible; because that
  file is at the 500-code-line ratchet, the slot lives in a new test binary
  (the established pattern) registered in tests/CMakeLists.txt,
  tests/fork-sources.txt and tests/all-sources.txt. No skip added anywhere.
- Fix is at the cause and complete: all four sibling handlers (tag add/remove,
  category set/clear) take the same replay carve-out; the strict reader is
  untouched for peaks/thumbnail/similar and for direct calls (existing
  NotFound assertions at ControlBrowserCommandsTest.cpp:636-637 and
  :474-477 still pass). Second-undo persistence is covered by the test.
- No collateral: schemas, command ids and descriptions unchanged; stored data
  format unchanged; canonical-key behaviour for missing files relied on, not
  altered.
- Realtime/undo: no audio-thread code touched; undo stays one honest step
  (the replay scope composes as a counter; the inverse records its own
  transaction exactly as before). No new control commands.
- Registration: new test file in tests/fork-sources.txt and
  tests/all-sources.txt (both end with a newline), CMakeLists target added;
  headers changed with their definitions; `zene` rebuilt.
- Gates: feature_check.py RESULT: PASS, EXIT=0.
- Sibling commands named by the completion check: `browser.tag.add`,
  `browser.tag.remove`, `browser.category.set` and `browser.category.clear`
  are the four handlers in the changed file; each takes the same
  `undoReplayActive()` carve-out, and a direct call still refuses NotFound on
  an absent path (asserted by the new test and by the existing suite). The
  other browser commands in the group (`browser.peaks`, `browser.peaks_start`,
  `browser.browse`, `browser.categories`, `browser.collections`,
  `browser.collection_save/remove/run`, `browser.history/history_go`,
  `browser.index_query/status`, `browser.load`) are in files this fix does
  not touch and keep the strict reader by default; peaks/thumbnail/similar
  genuinely decode the file, so requiring it there is correct and unchanged.
- Determinism: the new test uses no sleeps, no wall-clock and no races — it
  writes a fixture wave, `QFile::remove`s it, and drives `control.undo`
  synchronously through the registry, reading the store file back.

## Other findings

None.
