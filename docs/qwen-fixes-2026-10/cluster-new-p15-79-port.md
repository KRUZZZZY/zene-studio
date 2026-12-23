FIXED

# Cluster new-p15-79-port: layer tracks keep a stale base-note value

## Finding and decision

Finding: "Port: Layer tracks keep a stale base-note value".

REAL. `InstrumentLayers::adopt()` linked a new layer track's volume, pan and mute models
to the owner (`src/core/InstrumentLayers.cpp:204-206`) but only copied the base note once
with `setValue()` (`src/core/InstrumentLayers.cpp:207` before the fix). After that copy,
changing the owning track's base note did not reach the layer track, which plays notes at
`m_instrumentTrack->baseNoteModel()->value()` (`src/core/NotePlayHandle.cpp:685`), so the
layer kept the stale base note (and stale pitch).

The fix replaces the one-shot copy with the same linked-model relation the sibling
models use:

```cpp
track->baseNoteModel()->linkToModel(m_owner->baseNoteModel());
```

`adopt()` is the shared path for all three layer creation/reload callers (`addLayer`,
`insertLayer`, `loadSettings`), so adding, undoing a removal, and loading a project all
keep the layer's base note following the owner. `linkToModel()` also copies the current
owner value, so old projects load with the same value as the old `setValue()` did.

## Regression test

Added `InstrumentRoutingTest::layerTracksFollowBaseNoteChanges()` in
`tests/src/core/InstrumentRoutingTest.cpp:358-391`. It inserts a layer, checks that the
initial owner base note reaches it, changes the owner base note and checks the layer
follows, then saves/restores the owner (the `loadSettings()` caller) and checks the
reloaded layer follows another change, and finally removes the layer and checks the
owner's model still works.

Without the product fix it fails at `tests/src/core/InstrumentRoutingTest.cpp:373`:
`Actual (layer->baseNoteModel()->value()): 60`, `Expected (57): 57`.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-79-port.r2/logs/`.

RED (test added, product unfixed):
- `cmake --build build --target InstrumentRoutingTest -j4 > LOGS/build-1-red.log 2>&1; echo EXIT=$?` — EXIT=0
- `cd build/tests && ctest -R '^InstrumentRoutingTest$' --output-on-failure > LOGS/test-1-red.log 2>&1; echo EXIT=$?` — EXIT=8 (test failed: expected 57, actual 60)

GREEN:
- `cmake --build build --target InstrumentRoutingTest -j4 > LOGS/build-2-green.log 2>&1; echo EXIT=$?` — EXIT=0
- `cd build/tests && ctest -R '^InstrumentRoutingTest$' --output-on-failure > LOGS/test-2-green.log 2>&1; echo EXIT=$?` — EXIT=0

Step 4b proof (revert product hunk, rebuild, test must fail; restore, rebuild, test must pass):
- `git diff -- src/core/InstrumentLayers.cpp > LOGS/fix.patch && git apply -R LOGS/fix.patch; echo EXIT=$?` — EXIT=0
- `cmake --build build --target InstrumentRoutingTest -j4 > LOGS/build-3-reverted.log 2>&1; echo EXIT=$?` — EXIT=0
- `cd build/tests && ctest -R '^InstrumentRoutingTest$' --output-on-failure > LOGS/test-3-reverted-red.log 2>&1; echo EXIT=$?` — EXIT=8 (29 passed, 1 failed)
- `git apply LOGS/fix.patch; echo EXIT=$?` — EXIT=0
- `cmake --build build --target InstrumentRoutingTest -j4 > LOGS/build-4-restored.log 2>&1; echo EXIT=$?` — EXIT=0
- `cd build/tests && ctest -R '^InstrumentRoutingTest$' --output-on-failure > LOGS/test-4-restored-green.log 2>&1; echo EXIT=$?` — EXIT=0

Sibling/family tests:
- `cmake --build build --target InstrumentRoutingTest InstrumentLayersCommandsTest InstrumentLayerZonePublishTest LayerRoutedBusMixTest RackZonesTest RackZoneRoutingTest -j4 > LOGS/build-5-family.log 2>&1; echo EXIT=$?` — EXIT=0
- `cd build/tests && ctest -R '^(InstrumentRoutingTest|InstrumentLayersCommandsTest|InstrumentLayerZonePublishTest|LayerRoutedBusMixTest|RackZonesTest|RackZoneRoutingTest)$' --output-on-failure > LOGS/test-5-family.log 2>&1; echo EXIT=$?` — EXIT=8 (only `InstrumentLayerZonePublishTest` failed because this build tree had no instrument plugin module built yet; it said `no loadable instrument`)
- `cmake --build build --target audiofileprocessor -j4 > LOGS/build-6-plugin-fixture.log 2>&1; echo EXIT=$?` — EXIT=0 (built the missing test fixture plugin, product code unchanged)
- `cd build/tests && ctest -R '^(InstrumentRoutingTest|InstrumentLayersCommandsTest|InstrumentLayerZonePublishTest|LayerRoutedBusMixTest|RackZonesTest|RackZoneRoutingTest)$' --output-on-failure > LOGS/test-6-family.log 2>&1; echo EXIT=$?` — EXIT=0 (6/6 passed)
- `cmake --build build --target zene -j4 > LOGS/build-7-zene.log 2>&1; echo EXIT=$?` — EXIT=0

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-79-port > LOGS/feature-check.log 2>&1; echo EXIT=$?` — EXIT=0

```
feature-check kads-new-p15-79-port (base 6eb5ab5b3, 2 changed files; logs in /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-79-port/build/feature-check)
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

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Covered above: `test-3-reverted-red.log` EXIT=8 (29 passed, 1 failed; expected 57, actual 60)
  and `test-4-restored-green.log` EXIT=0. `fix.patch` is the product-only diff of
  `src/core/InstrumentLayers.cpp`.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
  The test runs only on the control thread with direct model values 60/57/55/69 and a
  synchronous `saveState()`/`restoreState()` round trip; it starts no threads, uses no
  timers, sleeps or wall-clock reads.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
  `adopt()` (`src/core/InstrumentLayers.cpp:201-217`) is called by `addLayer`, `insertLayer`
  and `loadSettings`; all three now get the linked base-note model. Siblings volume, pan
  and mute are already linked on lines 204-206. No header changed, so no extra targets
  needed rebuilding beyond `InstrumentRoutingTest` and `zene`.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
  No limit or check was added. `linkToModel` copies the owner value on adoption just as the
  old `setValue` did (old saved projects load the same base note), and the existing
  linked-model destructor unlinks a removed layer; the test also removes the layer and
  verifies the owner model still works. All six related layer/rack test targets passed.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
  Not applicable: verdict is FIXED; pre-fix evidence is `src/core/InstrumentLayers.cpp:207`
  (historical one-shot `setValue`) and the RED run above.

## Prevent recurrence

The defect was a one-shot copy where the surrounding sibling models use `linkToModel`.
All layer-scoped models are now linked in `adopt()`; no broader rule is needed because the
other layer state (mix, zones) is intentionally not a linked owner model.

## Other findings

None in product code. For the sibling test run, the local build tree initially lacked
`audiofileprocessor` (only `libclapinstrument.so` was built in `build/plugins`), which
made `InstrumentLayerZonePublishTest` fail its fixture setup until that existing target
was built; after building it all six related tests passed.
