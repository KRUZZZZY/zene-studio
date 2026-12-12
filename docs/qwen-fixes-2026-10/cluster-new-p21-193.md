FALSE-POSITIVE

# cluster new-p21-193 - `InstrumentLayers::layerXml` and the "possibly null" saved element

**Finding (Luna's patrol).** `saved = wrapper.firstChildElement()` in `InstrumentLayers::layerXml` is used for
`writeMix` and `saved.save` without a null check; when `track->saveState` appends no `<track>` element the function
"builds an empty/invalid undo payload"; suggested fix: "return an empty QString when `saved.isNull()`".

**Verdict: FALSE-POSITIVE.** The element is never dereferenced, and in the only state where it is null the function
already returns exactly the value the suggested fix would return (a default-constructed `QString`). Nothing is
changed in product code, and no regression test accompanies this verdict because no test can fail without a fix that
would not change a single return value (measured below).

## 1. Where the element comes from

`src/core/InstrumentLayers.cpp:290` calls `track->saveState(doc, wrapper)`. Neither `InstrumentTrack` nor `Track`
overrides `saveState` (`include/InstrumentTrack.h` and `include/Track.h` declare no such member; `Track` overrides
`saveSettings`, `include/Track.h:153`). The call lands in `JournallingObject::saveState`
(`src/core/JournallingObject.cpp:83-95`), which appends an element through `SerializingObject::saveState`
(`src/core/SerializingObject.cpp:51-56`, `parent.appendChild(element)` at `:54`) while `isJournalling()` is true, and
appends nothing (returns a null `QDomElement`) otherwise. `Track::saveSettings` (`src/core/Track.cpp:1077-1081`)
only writes into that element through `saveTrack` (`src/core/Track.cpp:667-672`, which renames it to `<track>`); it
never detaches it.

So the finding's premise - "`track->saveState` does not append a `<track>` element" - is exactly
`isJournalling() == false` for that layer track.

## 2. A live layer track is journalling

- `JournallingObject` starts journalling (`src/core/JournallingObject.cpp:52`).
- `restoreState` suspends it only for the duration of the restore and restores it
  (`src/core/JournallingObject.cpp:112` and `:142`), pinned by `tests/src/core/JournallingObjectRestoreTest.cpp:128`.
- No product site suspends journalling on a layer track. The sites are arrangement tracks and clips inside GUI clip
  edits (`src/core/ArrangementEdits.cpp:74`, `src/core/ControlCommandsConsolidate.cpp:185`,
  `src/core/SampleFrameEdits.cpp:211`, `src/gui/clips/ClipView.cpp:1621`,
  `src/gui/clips/MidiClipView.cpp:465-466,1087`, `src/core/PatternClip.cpp:44`, `src/core/SampleClip.cpp:61,114`),
  models (`src/core/AbletonLinkBridge.cpp:69`, `src/core/AutomatableModel.cpp:1119`), and `ProjectJournal` rather
  than the objects (`src/core/ControlChainPresetSupport.cpp:140`, `src/core/ControlCommandsDocuments.cpp:137`,
  `src/core/ControlCommandsDrumRack.cpp:156`).
- A layer track is not a row, has no clips and no `trk-` id: it lives in `InstrumentLayers`' own private
  `LayerContainer` (`src/core/InstrumentLayers.cpp:64-69`: "never the song's, so a layer has no row, no clips and no
  trk- id"), so no GUI clip path can hold one.
- Neither `src/core/InstrumentLayers.cpp` nor `src/core/ControlCommandsRackLayers.cpp` mentions journalling at all
  (fff grep, one term, both files: 0 matches).

## 3. In that state the code neither dereferences nor invents a payload (measured)

`writeMix` only calls `QDomElement::setAttribute`, and `saved.save(stream, -1)` only serialises. On a null
`QDomElement`, Qt 6.12 makes both no-ops, so the function already returns a default-constructed `QString`.

Standalone probe against this box's Qt 6.12 (`BUILD_EXIT=0`, `RUN_EXIT=0`):

```
isNull=1
setAttribute survived
save survived, xmlSize=0 empty=1
xml=[]
```

Product-level probe (a temporary slot in `tests/src/core/InstrumentLayerZonePublishTest.cpp`, run and then reverted
with `git checkout -- tests/src/core/InstrumentLayerZonePublishTest.cpp`). It built a track, inserted a layer, set a
non-default (muted) mix so `writeMix` really calls `setAttribute`, suspended the layer track's journalling through the
public `saveJournallingState(false)`, and called `layerXml(1)`:

```
PROBE normal: size=3156 startsWithTrack=1 head=[<track id="9" muted="0" mutedBeforeSolo="0" name="probe-laye]
PROBE suspended: journalling=0 isNull=1 isEmpty=1 size=0
```

That is: the normal path returns a valid `<track ...>` payload, and the finding's state returns `QString()` -
byte-identical to the suggested early return. There is no crash and no partial XML.

## 4. What both callers do with the value

The two callers hand the string to `insertLayer` inside an undo lambda
(`src/core/ControlCommandsRackLayers.cpp:204` and `:250`); `insertLayer` refuses XML that does not parse
(`src/core/InstrumentLayers.cpp:248`), so an empty capture is already the failure value - nothing invalid is built
and nothing needs repairing. The sibling capture `control::captureTrackXml`
(`src/core/ControlEditSupport.cpp:483-501`) carries an explicit `if (root.firstChildElement().isNull()) { return
false; }` (`:493`) because it must *report* a failed capture to its callers; `layerXml` has no failure channel and
both of its callers already treat empty as failure.

## Commands and exit codes (this session)

| # | Command | EXIT | Log |
|---|---------|------|-----|
| 1 | `g++ -std=c++20 -fPIC main.cpp -o probe $(pkg-config --cflags --libs Qt6Xml)` (scratch `$TMPDIR/nullprobe`) | 0 | output above |
| 2 | `./probe` (scratch) | 0 | output above |
| 3 | `cmake --build build --target InstrumentLayerZonePublishTest -j4 > logs/build-probe-2.log 2>&1` | 0 | `build-probe-2.log` |
| 4 | `cd build/tests && ctest -R InstrumentLayerZonePublishTest --output-on-failure > logs/test-probe-2.log 2>&1; echo EXIT=$?` | 8 | `test-probe-2.log` (probe lines quoted above; the 2 FAILs are pre-existing, see below) |
| 5 | `git checkout -- tests/src/core/InstrumentLayerZonePublishTest.cpp` | 0 | probe reverted |
| 6 | `cmake --build build --target InstrumentLayerZonePublishTest -j4 > logs/build-baseline-1.log 2>&1` | 0 | `build-baseline-1.log` |
| 7 | `cd build/tests && ctest -R InstrumentLayerZonePublishTest --output-on-failure > logs/test-baseline-1.log 2>&1; echo EXIT=$?` | 8 | `test-baseline-1.log`: `Totals: 5 passed, 2 failed, 4 skipped` |
| 8 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1` | 0 | `feature-check-1.log`, all 8 rows PASS |

Runs 4 and 7 fail on the *same two* pre-existing failures, `midiPartsAddRefusedAtTheLimit` and
`midiPartsOverLimitSavedListLoadsWhole`, both `'!m_device.isEmpty()' ... no loadable instrument: build the instrument
plugins`. This build tree has no instrument plugins compiled, so those two slots fail before and after the probe;
nothing I ran added a failure.

## Test matrix (what exists for this area)

- **Normal path:** `InstrumentLayerZonePublishTest::layerZoneEditsPublishWithTheirSlots` re-inserts a layer from
  `layerXml(1)` (test line 184), i.e. the capture round-trips; the product probe above measured the payload directly
  (3156 bytes, starts with `<track`).
- **Failure path (the finding's state):** measured above - empty/null `QString`, treated as failure by
  `insertLayer` (`:248`), and unreachable from the two callers (section 2).
- **Exhaustion:** `MaxLayers` is enforced in `addLayer`/`insertLayer` (`src/core/InstrumentLayers.cpp:246`), untouched
  by this verdict.
- **Reconfiguration:** mix capture/restore (`writeMix`/`readMix`) is unchanged; it is what the probe exercised.
- **Audio thread:** no code changed; `layerXml` is control-thread only.
- **Platforms:** no new code, no Qt-6-only API, no platform-specific paths.

## Self-check

- **ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).** Not
  applicable: the verdict is FALSE-POSITIVE and there is no product change. The suggested guard returns the same
  value the function already returns (measured: `isNull=1 isEmpty=1 size=0` with the current code), so any test
  written for it would pass both ways - the definition of a wrong test. The measurements that stand in for it are in
  section 3, runs 2 and 4 above.
- **ASK: the test is deterministic.** The measurement has no timing, sleep or race: it drives
  `insertLayer`/`setMix`/`saveJournallingState`/`layerXml` synchronously and reads the returned string.
- **ASK: the fix is at the cause and complete; every caller and sibling checked.** Nothing is changed. Both callers
  (`ControlCommandsRackLayers.cpp:204`, `:250`) and the sibling `captureTrackXml`
  (`ControlEditSupport.cpp:483-501`) were read; the sibling's `isNull()` check exists to return a failure answer,
  which is exactly what `layerXml`'s empty string already is for both callers.
- **ASK: no collateral damage.** No product, test or data file is modified, so old projects load and render exactly
  as before and no limit or check was added.
- **ASK: FALSE-POSITIVE - the code (file:line) or the intended contract that shows it.**
  `src/core/InstrumentLayers.cpp:289-296` (the capture), `src/core/JournallingObject.cpp:83-95` (the only path that
  appends nothing) with `src/core/SerializingObject.cpp:51-56` (the append), `src/core/InstrumentLayers.cpp:248` (the
  caller's refusal of an empty payload), and the contract in `include/InstrumentLayers.h:113`.

## Other findings

- If a caller ever captured a layer while its track's journalling was suspended, the captured undo payload would be
  empty and the undo step a silent no-op. It is unreachable today (section 2). The suggested `if (saved.isNull())`
  guard would only document that; making the capture independent of the journalling flag would remove it. Not changed
  here: the finding is about a null dereference, which does not occur.
- `layerXml` has no size bound, while the other track captures are bounded (`control::captureTrackXml`'s `maxChars`,
  used as `StructuralSnapshotLimit` in `ControlCommandsRenderBounce.cpp` and `ControlCommandsTrackFlatten.cpp`). A
  layer carrying a large instrument state is copied into an undo step unbounded. Out of scope here.
- This build tree exposes no loadable instrument, so four slots of `InstrumentLayerZonePublishTest` skip and two fail
  (`midiPartsAddRefusedAtTheLimit`, `midiPartsOverLimitSavedListLoadsWhole`) before any change of mine; the failure is
  the missing instrument plug-ins, not this cluster.
