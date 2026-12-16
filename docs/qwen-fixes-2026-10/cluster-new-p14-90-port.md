FIXED

# Cluster new-p14-90: mixer-channel pan is discarded without a loss report

## Verdict: REAL

- `src/core/DawProjectReadTracks.cpp:498-503` (`parseChannel`, shared by track and mixer
  channels) parses a `<Pan>` into `ChannelValues::hasPan` / `pan`.
- `parseTrack` applies those to the track (`src/core/DawProjectReadTracks.cpp:579-580`).
  `parseMixerChannel` (`:587-607`) is the second caller. Before this fix it copied id,
  name, role, solo, mute, volume and audioChannels only, so a bare mixer strip's pan was
  dropped and `panNotWritten` was only incremented on export
  (`src/core/DawProjectSession.cpp:427-433`). An import of a panned strip returned a clean
  loss report with the value gone.
- Ported onto the current train (`6eb5ab5b31`): the accepted pan work was rebased by hand
  as a union with the target's newer `applyMixerChannelRole` call, `noteChannelsAreReportedAsLoss`
  test, `splitEvents`, role-import and parser changes. Neither side was dropped.

## What changed

- `include/DawProjectInterchange.h:239-252`: `DawProjectMixerChannel` gains `pan`
  (normalized 0..1) and `hasPan` - the pan the DOCUMENT declared. `operator==` compares
  them. The loss-report comment (`:361-363`) now states both directions.
- `src/core/DawProjectModel.cpp:311-322`, `:343`: the mixer strip digest line (printing
  `pan=<value>|absent`) lives in `mixerChannelDigestLine`, keeping `dawProjectModelDigest`
  at its recorded CCN 15 (round 4 ratchet fix; the helper is CCN 3). `:444-454` emits
  `has_pan` / `pan` in the `dawproject.read` model JSON, matching the track view at
  `:473-475`. `splitEvents` in equality (`:266`), digest (`:337-340`) and JSON (`:438`)
  from the train is preserved.
- `src/core/DawProjectReadTracks.cpp:598-606`: `parseMixerChannel` carries `hasPan`/`pan`
  onto the model and still counts an off-centre value in `panNotWritten`. The other caller,
  `parseTrack` (`:579-580`), keeps applying its pan unchanged.
- `src/core/DawProjectSession.cpp:122-127`: `StripPanCentre` = `0.f`, because a mixer
  strip's `m_panModel` is -1..+1 with 0 at the centre (`include/Mixer.h:129-134`,
  `src/core/Mixer.cpp:403`), a different scale from the track panning model `panToEngine`
  speaks. `:638-653`: the strip loop keeps the train's `applyMixerChannelRole(channel,
  entry.role)` AND applies a declared centre (`entry.hasPan && entry.pan == 0.5`) via
  `m_panModel.setValue(StripPanCentre)`, resetting a strip a previous session left off
  centre. The writer leaves `hasPan` false (`:371-375`), so exported documents are unchanged.
- `src/core/ControlCommandsDawProject.cpp:173-183`, `:232-242`: the import undo snapshot
  captures and restores each strip's `m_panModel`, so the one undo step stays honest.
- `docs/DAWPROJECT-INTERCHANGE.md:314`: LOSSY #6 documents that a declared strip centre is
  applied and an off-centre value is counted: every declared strip pan is either applied
  or counted, never silently dropped.

## Tests (`tests/src/core/DawProjectInterchangeRoundTripTest.cpp`)

Added as four separate slots before `aFolderDoesNotCountAsMixerSharing` (keeping the train's
`noteChannelsAreReportedAsLoss` above them):

- `offCentreMixerStripPanIsReportedAsLoss` (`:2072`) - an off-centre (`0.2`) strip pan is
  counted once, a track channel's `0.9` pan is applied and not counted, `clean()` is false,
  and the JSON key is 1.
- `centredMixerStripPanIsNotReportedAsLost` (`:2102`) - a centred (`0.5`) strip pan is not
  a loss and leaves the report clean.
- `centredStripPanResetsAnOffCentreMixerStrip` (`:2125`) - a strip left at balance `1.f`
  imports a document declaring `0.5` and ends at `0.f` with a clean report.
- `importCommandAppliesACentredStripPanAndUndoRestoresIt` (`:2158`) - the same through
  `dawproject.import` (reply `pan_not_written == 0`, strip `0.f`), then one `control.undo`
  restores the captured `0.75f`.

## Test matrix

| path | case | test |
|---|---|---|
| normal (read + apply) | explicit centred strip pan over a strip left off centre | `centredStripPanResetsAnOffCentreMixerStrip` |
| normal (agent path, undo) | `dawproject.import` applies it; one `control.undo` restores pan | `importCommandAppliesACentredStripPanAndUndoRestoresIt` |
| boundary | off-centre strip pan counted; track channel pan applied | `offCentreMixerStripPanIsReportedAsLoss` |
| boundary | centred strip pan clean | `centredMixerStripPanIsNotReportedAsLost` |
| failure | malformed/out-of-range channel `<Pan>` still refused before a report is published | existing `outOfRangeChannelValuesAreRefused` / `declaredBoundsUnitsAndModelReach`, green in family run |
| exhaustion | none: counter is `int`; `<Structure>` adds no bound here | n/a |
| reconfiguration | import over an existing mixer, extra strips removed, undo | `importCommandAppliesACentredStripPanAndUndoRestoresIt`, existing `importRemovesMixerChannelsTheModelDoesNotName` |
| audio-thread | reader/apply run on the command thread; `FloatModel::setValue` is the same call mixer controls use; no render-path edit | diff has no audio-path hunk |
| platform | `QXmlStreamReader`, `QString`, `QJsonObject`, one `constexpr float`; no Qt-6-only or POSIX-only API | builds here on Qt 6 |

Prerequisites confirmed: `DawProjectInterchangeRoundTripTest` is registered in
`tests/CMakeLists.txt:1455` and `tests/all-sources.txt:3102`; `dawProjectZipWrite` and the
`run` helper already exist in the test file (`:252`, `:257`).

## Commands and results (round 4; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-90-port.r4/logs`)

4b RED (product hunks for the whole fix reverted, new tests present):
- `git diff 6eb5ab5b31 -- include/DawProjectInterchange.h src/core/ControlCommandsDawProject.cpp src/core/DawProjectModel.cpp src/core/DawProjectReadTracks.cpp src/core/DawProjectSession.cpp > .../logs/fix.patch` - **EXIT=0**
- `git apply -R .../logs/fix.patch` - **EXIT=0**
- `cmake --build build --target DawProjectInterchangeRoundTripTest -j4 > .../logs/build-1-red.log 2>&1` - **EXIT=0**
- `cd build/tests && ./DawProjectInterchangeRoundTripTest offCentreMixerStripPanIsReportedAsLoss centredStripPanResetsAnOffCentreMixerStrip importCommandAppliesACentredStripPanAndUndoRestoresIt > .../logs/test-1-red.log 2>&1` - **EXIT=3**:
  `offCentreMixerStripPanIsReportedAsLoss` actual `panNotWritten` 0 expected 1; `centredStripPanResetsAnOffCentreMixerStrip` actual `m_panModel` 1 expected 0; `importCommandAppliesACentredStripPanAndUndoRestoresIt` actual 0.75 expected 0; `Totals: 2 passed, 3 failed`.

4b GREEN (fix restored):
- `git apply .../logs/fix.patch` - **EXIT=0**
- `cmake --build build --target zene DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest DawProjectMixerRoleImportTest ProjectContainerTest TrackRenderMenuTest -j4 > .../logs/build-2-green.log 2>&1` - **EXIT=0** (all targets including the header rebuilt)
- `cd build/tests && ./DawProjectInterchangeRoundTripTest offCentreMixerStripPanIsReportedAsLoss centredMixerStripPanIsNotReportedAsLost centredStripPanResetsAnOffCentreMixerStrip importCommandAppliesACentredStripPanAndUndoRestoresIt > .../logs/test-2-green.log 2>&1` - **EXIT=0**, `Totals: 6 passed, 0 failed, 0 skipped`.
- `cd build/tests && ctest -R DawProjectInterchangeRoundTripTest --output-on-failure > .../logs/test-3-ctest-family.log 2>&1` - **EXIT=0**
- `cd build/tests && ctest -R DawProject --output-on-failure > .../logs/test-4-ctest-dawproject.log 2>&1` - **EXIT=0**

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-90-port > .../logs/gates-1.log 2>&1` - **EXIT=0**:

```
feature-check kads-new-p14-90-port (base 6eb5ab5b3, 9 changed files)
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

- `bash tests/complexity-gate.sh --check > .../logs/complexity-gate-1.log 2>&1` - **EXIT=0**, `PASS (check mode: no regressions; baseline not written)`. `dawProjectModelDigest` is back at its baseline CCN 15 and `mixerChannelDigestLine` is new at CCN 3; the baseline was not re-anchored.

Registration: no file added; changed product files are already registered in
`tests/upstream-modifications.txt` / `tests/fork-sources.txt`, and the test file in
`tests/all-sources.txt` / `tests/CMakeLists.txt`.

## Self-check

- **Regression tests fail with product change reverted and pass with it.** `test-1-red.log`
  **EXIT=3** (3 failed, actual pan loss 0 vs 1, stale pan 1 vs 0, 0.75 vs 0); after
  reapplying `fix.patch`, `test-2-green.log` **EXIT=0** (6 passed, 0 failed) and
  `ctest -R DawProject` **EXIT=0**. `centredMixerStripPanIsNotReportedAsLost` is a guard
  for the clean case; the other three fail without the fix.
- **Deterministic.** Tests set `m_panModel` explicitly (`1.f`, `0.75f`), parse inline
  `QByteArray` XML, and write a fixed `project.xml` through `dawProjectZipWrite`. No clock,
  sleep, thread, timer, socket or random value; no seam needed.
- **Cause and complete; callers and siblings.** `parseChannel`'s two callers are
  `parseTrack` (pan applied to the track, untouched) and `parseMixerChannel` (carried and
  either applied or counted). `DawProjectMixerChannel` equality, digest and JSON carry
  `hasPan`/`pan`; the round-4 extraction keeps `dawProjectModelDigest` under its complexity
  ratchet (`tests/complexity-gate.sh --check` EXIT=0) with identical digest output.
  `applyDawProjectModel` keeps the train's `applyMixerChannelRole` and
  applies a declared centre. `channelState`/`restoreSession` carry the strip pan so one
  undo restores it, proven by the command slot. `resetMasterForEmptyMixerModel` is
  unchanged: a document with no strips declares no pan.
- **No collateral damage.** Writer is untouched, so exported documents are unchanged and
  old projects load as before. A document with no strip `<Pan>` leaves strip pans as they
  were; a declared centre now resets the strip (the fix); an off-centre value is counted,
  not applied. No limit or refusal was added. `ctest -R DawProject` passes (`EXIT=0`) and
  all four new slots pass (`EXIT=0`).
- **Realtime, undo, commands.** No audio-thread code changed: reader/apply run on the
  command thread; `m_panModel.setValue` is the same call mixer controls use; no render
  path hunk. One `control.undo` restores the pre-import pan (driven by the command test);
  no command id, schema, reversibility class or snapshot canary changed.
- **Sibling commands in the `dawproject` group** (`src/core/ControlCommandsDawProject.cpp`
  changed): `dawproject.convention` is static data whose `stated_losses` do not mention
  pan and points at section 7 (row 6 updated here), so it stays accurate.
  `dawproject.export` takes only `path`/`overwrite`, builds the model with `hasPan` false
  (`DawProjectSession.cpp:371-375`) and uses the untouched writer, so its bytes, digest and
  loss are unchanged. `dawproject.import` is the changed path: reply loss
  `pan_not_written` is 0 for a declared centre, and its undo step restores strip pan (both
  driven by `importCommandAppliesACentredStripPanAndUndoRestoresIt`). `dawproject.read`
  gains `has_pan`/`pan` inside each `mixer_channels[]` entry (nested in `model`, mirroring
  `tracks[]`); no top-level key changed, so the result schema and command snapshot are
  unmoved.

## Other findings (not fixed here)

1. **Export direction still silent about a strip's pan.** `dawProjectModelFromSong` fills
   each strip with volume, mute and solo only and the writer emits no strip `<Pan>`, so
   `dawproject.export` reports a clean loss for an off-centre strip pan. The model now has
   fields to carry it; a follow-up should write `<Pan>` on the strip or count it at export.
2. **A document with no strip `<Pan>` leaves strip pans untouched** (by design: no
   declaration), and `resetMasterForEmptyMixerModel` resets master name/volume/mute/solo but
   not pan when a document declares no strips. Same shape; follow-up should decide whether
   "no strips" means "master takes every default".
3. **Prevention proposal (narrow):** the defect is "a field `parseChannel` fills that one
   caller neither consumes nor reports". A single test reading one strip `<Channel>` with
   every allowed child (`Volume`, `Mute`, `Pan`, `Sends`, `Devices`) asserting each dropped
   one lands in its counter would catch the next such field without widening a gate.
