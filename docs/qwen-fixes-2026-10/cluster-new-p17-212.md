FIXED

# new-p17-212: Zyn may ignore the track's saved pitch bend range

## Verdict basis (code seen this session, pre-fix line numbers)

REAL. The constructor created the synth before connecting the range (plugins/ZynAddSubFx/ZynAddSubFx.cpp:123 `initPlugin();` vs :147-148 connect of `pitchRangeModel()->dataChanged()` to `updatePitchRange()`), so a range set on the track before the instrument existed never reached it. Project load sets the range before instantiating the instrument: `src/tracks/InstrumentTrack.cpp:1282` (`m_pitchRangeModel.loadSettings(...)`) runs before `:1344-1346` (`Instrument::instantiate` + `restoreState`). The track's own `updatePitchRange()` (`src/tracks/InstrumentTrack.cpp:906-916`) only sends RPN CCs, which the bundled Zyn synth does not turn into a bend range (`plugins/ZynAddSubFx/zynaddsubfx/src/Params/Controller.cpp:315-337` handles NRPN/data-entry only; default bend range is 100 cents at `:38`). `ZynAddSubFxInstrument::loadSettings()` also returned early when the element had no patch data and, on the patch path, emitted `pitchModel()->dataChanged()` (:308 pre-fix) instead of applying the range.

## Fix (plugins/ZynAddSubFx/ZynAddSubFx.cpp, +14 lines)

- `initPlugin()` now calls `updatePitchRange()` after creating the instance and releasing the plugin mutex (:681). Every (re)initialization funnels here: the constructor (:123), the hosting-mode switch inside `loadSettings()` (:239), and `reloadPlugin()` (:573, reached from the sample-rate change, `setHostingMode()` and the view's GUI toggle).
- `loadSettings()` early return (no patch data) now calls `updatePitchRange()` before returning (:247).
- `loadSettings()` patch path now calls `updatePitchRange()` after the patch load and before the existing `pitchModel` emit (:315), because loading the patch resets the parts to the bend range saved in it.

`updatePitchRange()` itself (:581-594) is unchanged: it sends `instrumentTrack()->midiPitchRange()` to the local synth (`setPitchWheelBendRange`, :591) or the remote client (`IdZasfSetPitchWheelBendRange`, :586-587). No new call site runs on the audio thread (constructor, settings load, reload are control-thread paths); `processImpl()` and the lock policy are untouched. `loadFile()` was deliberately left alone: it loads an explicit preset file whose own bend range is part of that preset's data, which is outside this finding.

## Regression test

tests/src/plugins/ZynAddSubFxInstrumentTest.cpp — four cases reading the synth's actual bend range (`part[0]->ctl.pitchwheel.bendrange`, helper at :154):

- `thePitchRangeSetBeforeConstructionReachesTheSynth` (:165): range 12 set on the track before construction; expect 1200 cents.
- `thePitchRangeReachesTheSynthWhenSettingsCarryNoPatchData` (:178): synth reset to its default, then `loadSettings()` with an empty element; expect 1200.
- `theTrackPitchRangeWinsOverTheSavedPatchBendRange` (:200): a patch saved with bend range 200 loaded onto a track at 12; expect 1200.
- `thePitchRangeSurvivesAPluginReload` (:223): `reloadPlugin()` round-trip; expect 1200.

## Commands and EXIT codes (logs in .../runs/new-p17-212.r1/logs)

- `cmake --build build --target ZynAddSubFxInstrumentTest -j4` (test written, no fix) → build-2.log, EXIT=0
- `ctest -R ZynAddSubFxInstrumentTest --output-on-failure` from build/tests → test-2-red.log, EXIT=8 (4 new cases FAIL: 100 vs 1200, 100 vs 1200, 200 vs 1200, 100 vs 1200; 14 passed)
- same build with fix → build-3-green.log, EXIT=0; ctest → test-3-green.log, EXIT=0
- `cmake --build build --target ZynNoteOffTest ZynSeparateProcessTest RemoteZynAddSubFx zynaddsubfx -j4` → build-4-zynfamily.log, EXIT=0; `ctest -R Zyn --output-on-failure` → test-5-zynfamily.log, EXIT=0 (3/3)
- §4b proof: `git diff -- plugins/ZynAddSubFx/ZynAddSubFx.cpp > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0; rebuild → build-5-reverted.log EXIT=0; ctest → test-6-reverted.log EXIT=8 (same 4 failures); `git apply logs/fix.patch` EXIT=0; rebuild → build-6-restored.log EXIT=0; ctest → test-7-restored.log EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → gates-1.log, EXIT=0 (RESULT: PASS, all 8 rows PASS)

## Self-check

- Regression test fails without the fix and passes with it: test-2-red.log EXIT=8 (4 FAIL) vs test-3-green.log EXIT=0; re-proven by the §4b revert/reapply cycle (test-6-reverted.log EXIT=8, test-7-restored.log EXIT=0).
- Deterministic: no sleeps, threads, or wall-clock reads. The cases set the model value synchronously, call the plugin methods directly, and read the part's bend-range field. No timing seam is needed because every path under test is synchronous.
- Fix at the cause, complete: the three call sites cover every way a synth instance comes into existence or gets its parts reset — constructor, hosting-mode switch in `loadSettings()`, `reloadPlugin()` (sample-rate change / `setHostingMode()` / GUI toggle), settings with no patch data, and settings whose patch load overwrites the range. `loadFile()` was checked and intentionally unchanged (explicit preset data). The remote path is covered by the same `updatePitchRange()` call, which sends `IdZasfSetPitchWheelBendRange`.
- No collateral damage: no saved-data format change; old projects load with the same XML, and a project whose saved range equals the default (1 semitone = 100 cents, matching the synth default) is unaffected. No limit or check was added. Realtime: no new audio-thread work; the added calls run on constructor/load/reload paths only and reuse the existing mutex-guarded setter.
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable (verdict FIXED, proven by the RED/GREEN runs above).

## Other findings

- `plugins/Lv2Instrument/Lv2Instrument.cpp:110-111` connects `pitchRangeModel()->dataChanged()` to its own `updatePitchRange()` in the constructor without an initial apply; the same set-before-construction gap may exist there. Not verified and out of scope for this cluster.
