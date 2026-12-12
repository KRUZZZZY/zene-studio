FIXED

# cluster new-p14-122: a skipped saved layer entry shifted later layers away from their zones

## Verdict: REAL

`InstrumentLayers::loadSettings` (src/core/InstrumentLayers.cpp, the layer loop) numbers adopted layers with `++index`
only for entries whose track was created, then called `m_zones.loadSettings(element, layerCount() + 1)` with the zone
chains exactly as saved. When an entry is skipped (`newLayerTrack` returns null, e.g. an invalid track type, see
src/core/Track.cpp:617-622), later layers move up one slot but their zones still name the old number.
Reproduced: saved layers 1 and 2, first entry's track type set to 99, only the chain-2 zone kept. Before the fix the
load yields 1 layer and 0 zones (chain 2 fails `isValidRackZone` against chainCount 2), so the surviving layer gets no notes.

## Fix

src/core/InstrumentLayers.cpp (`loadSettings`): the load loop records, per saved `<layer>` entry, the slot it loaded into (0 if skipped).
`zonesWithLoadedChains` (new files include/InstrumentLayerZoneRemap.h and src/core/InstrumentLayerZoneRemap.cpp, kept out of
InstrumentLayers.cpp so that file stays at 500 code lines for the file-length gate; registered in tests/fork-sources.txt, tests/all-sources.txt
and src/core/CMakeLists.txt) copies the saved `<zone>` elements into a scratch document with each chain renamed
to that slot; a zone naming a skipped entry (or an entry past the layer limit) is dropped, chain 0 and non-numeric values
pass through unchanged for the existing validation. `RackZones` is untouched (no header change). With no skipped entry
the mapping is the identity, so existing projects load exactly as before. Nothing runs on the audio thread; no command
added; `tests/upstream-modifications.txt` has the new line.

Siblings checked: `insertLayer`/`removeLayer` already renumber zones (`zonesWithRoomAt`/`zonesWithout`);
`addLayer` is append-only. `InstrumentMidiParts` uses MIDI channels as chains, not layer slots, so it has no equivalent.

## Test

tests/src/core/InstrumentLayerZonePublishTest.cpp, slot `skippedLayerEntryRemapsLaterZones` (no skips, no timing).
It goes through `restoreState` on a track, which exists on the base.

Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-122.r1/logs):
- RED (before the fix, test only added): `cmake --build build --target InstrumentLayerZonePublishTest -j4` EXIT=0 (red-build-3.log);
  `cd build/tests && ctest -R '^InstrumentLayerZonePublishTest$' --output-on-failure` EXIT=8 (red-test-3.log):
  `skippedLayerEntryRemapsLaterZones` Actual (zones.zoneCount()): 0, Expected 1, line 422; Totals 11 passed, 1 failed, 0 skipped.
- GREEN: `cmake --build build --target zene InstrumentLayerZonePublishTest InstrumentLayersCommandsTest -j4` EXIT=0 (green-build-1.log);
  same ctest EXIT=0 (green-test-1.log).
- Family: `ctest -R 'InstrumentLayer|InstrumentMidiPart|RackZone|HybridTrack'` EXIT=0, 100% passed, 11 of 11 (green-family-2.log, after
  building those test targets and `tripleoscillator`; an earlier run, green-family-1.log, had 7 Not Run test binaries and one
  failure, `ControlHybridTrackRoleTranscript`, because tripleoscillator was not built; it passes once built).
- First 4b round (helper still inside InstrumentLayers.cpp): `git diff -- src/core/InstrumentLayers.cpp > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0; rebuild
  `zene InstrumentLayerZonePublishTest` EXIT=0 (revert-build-1.log); ctest EXIT=8, same failure, Actual 0 Expected 1 (revert-test-1.log).
  `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0 (reapply-build-1.log); ctest EXIT=0 (reapply-test-1.log).
- The file-length gate then failed (InstrumentLayers.cpp 525 code lines, limit 500; gates-2.log) and the helper moved to its own file. Second
  round on the final code: `ctest -R 'InstrumentLayer|InstrumentMidiPart|RackZone|HybridTrack'` EXIT=0, 11 of 11 passed (green-family-3.log);
  4b with `git diff HEAD~2 -- src/core/InstrumentLayers.cpp > logs/fix2.patch && git apply -R logs/fix2.patch` EXIT=0, rebuild EXIT=0
  (revert-build-2.log), ctest EXIT=8 with Actual (zones.zoneCount()): 0, Expected 1, Totals 11 passed, 1 failed (revert-test-2.log);
  `git apply logs/fix2.patch` EXIT=0, rebuild EXIT=0 (reapply-build-2.log), ctest EXIT=0 (reapply-test-2.log).
- Gates on the final tree: `python3 .../feature_check.py <worktree>` EXIT=0, all 8 rows PASS (gates-4.log; gates-3.log failed only on
  the all-sources manifest until the two new paths were added).

## Self-check

- Test fails without the fix and passes with it: yes (EXIT 8 then 0, above). The first draft of the test kept both zones and
  passed on the base (the skipped layer's chain-1 zone happened to land on the moved layer); I changed it to keep only the chain-2 zone, which is the finding's scenario.
- No skip added to the test: the new slot uses `QVERIFY2(!m_device.isEmpty(), ...)` rather than `QSKIP`. Its plugin needs `audiofileprocessor` built, as for the neighbouring tests.
- Deterministic: the test edits a saved DOM (track type 99, one zone removed) and reloads it through `restoreState`; no timing, sleeps, threads or hooks.
- Fix at the cause and complete: the cause is the unmapped chains in `InstrumentLayers::loadSettings`, the only place that compacts slots on load; siblings are listed under Fix.
- Complexity: the helper and the changed loop are small; the gate shows no new item.
- Collateral: no change for projects without a skipped entry; zone validation is unchanged. Unverified: no TSan (does not run here); the change is on the load path and uses the same `m_zones.loadSettings` publish as before.

Delegation: Haiku ran the RED build and test, the plugin build, the GREEN builds and the family runs (5 starts, all used); I ran the revert/reapply proof and the gates myself after the Haiku budget ran out.

## Other findings

None.
