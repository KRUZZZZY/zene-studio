FALSE-POSITIVE

# cluster new-p9-541 - VST sync truncates fractional project tempo

The finding says `VstSyncData` stores BPM as `int`, so a project at 123.5 BPM
would hand a synchronized VST plugin 123 BPM. The premise does not hold in
this codebase: the project tempo is an integer model, so there is no
fractional project tempo to truncate, and the VST sync carries the same
integer the transport itself uses.

## Evidence (all read in this session)

- `include/Song.h:859` declares the transport tempo as `IntModel m_tempoModel;`
  and `include/Song.h:582-585` exposes it as `IntModel& tempoModel()`.
  `IntModel` is `TypedAutomatableModel<int>` with a step of 1
  (`include/AutomatableModel.h:773`, constructor at `:778-783`).
- `include/LmmsTypes.h:45`: `using bpm_t = std::uint16_t; // tempo (MIN_BPM to MAX_BPM)`
  - the tempo type itself is an integer.
- `src/core/Song.cpp:383` computes `const auto tempo = (bpm_t)m_tempoModel.value();`
  and `src/core/Song.cpp:409` is the only caller of
  `m_vstSyncController.setTempo( tempo )`. The value is already an integer
  when it reaches the sync controller.
- `src/core/Song.cpp:2194` loads the project tempo with
  `m_tempoModel.loadSettings( dataFile.head(), "bpm" );` into that `IntModel`,
  and `src/core/Song.cpp:2591` saves it from the same model. A fractional
  value in an old file is therefore reduced to an integer by the model
  before any VST sync exists; the sync layer is not the truncation site.
- The tempo map is integer too: `include/TempoMap.h:90` has
  `int tempo = TempoMapDefaultTempo;`, and `docs/TEMPO-MAP.md:19` states
  "the transport tempo is **one scalar**: `Song::m_tempoModel` (an `IntModel`)".
- On the sync side, `include/VstSyncData.h:54` has `int bpm;`,
  `include/VstSyncController.h:45` declares `void setTempo(int newTempo);` and
  `src/core/VstSyncController.cpp:85-89` writes `m_syncData->bpm = newTempo;`.
  The only readers are `plugins/VstBase/RemoteVstPlugin.cpp:1890`
  (`_timeInfo.tempo = syncData->bpm;`) and `:1913` (`syncData->bpm / 60.0`),
  both into doubles. Since the source is an integer, nothing is lost.
- I searched for every writer of `syncData->bpm` and every caller of
  `m_vstSyncController`: the only writer is
  `src/core/VstSyncController.cpp:89`, the only caller is
  `src/core/Song.cpp:409`, and the only consumers are the two lines in
  `RemoteVstPlugin.cpp` above. No sibling path feeds a fractional tempo in.

## Commands run

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-541 \
  > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-541.r1/logs/feature-check-1.log 2>&1
EXIT=0
```

The table (RESULT: PASS, every gate PASS) is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-541.r1/logs/feature-check-1.log`.

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-541 new-p9-541 \
  > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-541.r1/logs/submit-check-1.log 2>&1
EXIT=0
```

Its table (RESULT: PASS - submit) is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-541.r1/logs/submit-check-1.log`.
No build or test was needed: no product file is changed.

## Self-check

- **Regression test fails reverted, passes with the fix:** not applicable - the
  verdict is FALSE-POSITIVE and no product code changed, so there is no fix
  to revert and no regression test to add. The claim is closed on code
  evidence (see the next but last item).
- **Test deterministic:** not applicable, no test added.
- **Fix at the cause and complete:** no fix. For completeness of the claim I
  checked every caller and sibling: `Song::setTempo()` is the only caller of
  `VstSyncController::setTempo` (`src/core/Song.cpp:409`), line 89 of the
  controller is the only writer of `VstSyncData::bpm`, and `RemoteVstPlugin`
  is the only consumer. All of them handle the integer tempo the transport
  actually has.
- **No collateral damage:** no files changed, so old projects and saved data
  load exactly as before.
- **FALSE-POSITIVE evidence:** `include/Song.h:859` (`IntModel m_tempoModel`),
  `include/LmmsTypes.h:45` (`bpm_t` is an integer), `include/TempoMap.h:90`
  (`int tempo`), and `docs/TEMPO-MAP.md:19` ("the transport tempo is one
  scalar: `Song::m_tempoModel` (an `IntModel`)").

## Other findings

None.
