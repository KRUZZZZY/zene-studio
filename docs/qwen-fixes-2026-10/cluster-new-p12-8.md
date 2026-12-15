FIXED

# Cluster new-p12-8 — "Pattern automation cannot be switched back to block mode"

`automation.ramp_get` reported a clip in a **pattern** as `mode: "sample"` (the clip's resolved
flag) while `automation.ramp_set` refused *every* mode for that clip, so the mode it printed could
not be changed back and is not the mode the engine renders. Both halves now resolve through one
predicate: a pattern clip renders at **block** precision, the read reports `block`, a `block`
request is answered `changed:false` (nothing written, no undo step), and the documented refusal —
turning sample accuracy **on** — keeps its typed `Refused`.

## Verdict: REAL

The finding's `when` reproduces exactly, and its `what` is understated: the refusal is not the only
defect, the report was too.

- The engine never ramps a pattern clip: `Song::buildAutomationRamps()` walks the track list it is
  handed and keeps only `Automation` / `HiddenAutomation` tracks of the song
  (`src/core/Song.cpp:1654-1661`), while a pattern's automation track lives in the pattern store —
  the store the *lookup* does walk (`src/core/ControlAutomationSupport.cpp:218-238`). No call to
  `AutomatableModel::publishAutomationRamp()` exists outside that function and
  `ModulationLayer.cpp`.
- The clip's flag can still read ON there, twice over: R1.2 resolves `RampSetting::Default` to ON
  for a Linear or CubicHermite clip (`include/AutomationClip.h:330-337`), and a project file's
  `sample_accurate` attribute loads as an explicit On whatever holds the clip
  (`src/core/AutomationClip.cpp:1296-1297`). The manual calls the file attribute a supported way to
  set it (`data/manual/index.html:261-262` before this change).
- Pre-fix code: `src/core/ControlCommandsAutomationRamp.cpp:147-154` returned `Refused` for any mode
  when `clip->isInPattern()`, and `:109` reported `modeName(clip->sampleAccurate())` regardless.
- Reproduced before touching the product code: a pattern-store automation clip on the fixture
  channel's **Panning** parameter, Linear progression, no explicit setting, reported
  `mode: "sample"` (`logs/test-1-red.log`):
  `FAIL! : aPatternClipReportsAndAcceptsBlockMode ... Actual (reportedMode(pan.id())) : "sample" /
  Expected: "block"`.

The blanket refusal itself is deliberate and documented (`docs/KNOWN-LIMITATIONS.md`,
`docs/SAMPLE-ACCURATE-AUTOMATION.md:95-97`, `docs/AUTOMATION-MODES.md`, `docs/FEATURE-LIST-0.3.0.md`
row 9, `data/manual/index.html`, and `src/core/ControlReversibilityTableAutomationRamp.cpp:61-66`),
and `tests/automation-docs-agree.py` pins that wording. So the fix keeps the refusal for the request
that cannot work and removes the two inconsistencies around it — the reported mode and the
unreachable `block` state — instead of deleting a documented contract.

## What changed

| file | change |
|---|---|
| `src/core/ControlCommandsAutomationRamp.cpp` | one predicate `rampCanServe()` (`!isInPattern() && sampleAccurate()`), used by `ramp_get`'s `mode`, its `sample_accurate_count` and `ramp_set`'s before-state; `ramp_set` refuses only `mode:"sample"` on a pattern clip, so `block` falls through to `changed:false`; the refusal message now says the clip always renders at block precision; two doc comments corrected |
| `src/core/ControlReversibilityTableAutomationRamp.cpp` | A16 comment only — the row's class, reason and mechanism text are untouched, so the reversibility transcript/canary does not move |
| `tests/src/core/SampleAccurateAutomationTest.cpp` | `channelGainParameter()` generalised into `channelParameterNamed(name, …)`; new `patternAutomationClip()` fixture; new test `aPatternClipReportsAndAcceptsBlockMode` |
| `docs/KNOWN-LIMITATIONS.md` (2 places), `docs/SAMPLE-ACCURATE-AUTOMATION.md`, `docs/AUTOMATION-MODES.md`, `docs/FEATURE-LIST-0.3.0.md` row 9, `data/manual/index.html` | each keeps the wording `tests/automation-docs-agree.py` requires and adds what a `block` request on a pattern clip now answers |
| `tests/upstream-modifications.txt` | one reason line per inherited file changed, cluster new-p12-8 |

No control command was added, removed or renamed; no header changed, so no target beyond
`lmmsobjects`/`zene` and the test was rebuilt. Nothing was added to a render path: `rampCanServe()`
is called from command handlers only (control thread), and it is an atomic load plus the existing
`Clip::isInPattern()` pointer read.

## Test matrix (written before the fix)

| path | how it is covered | result |
|---|---|---|
| normal | a **song** automation clip still reports `sample`, flips both ways, and `control.undo` takes it back — `theSurfaceDrivesAndReversesTheMode`, `theRampIsTheDefaultForACurveClip` | PASS |
| failure | `mode:"sample"` on a pattern clip keeps its typed `Refused` and changes nothing — new test | PASS |
| new state | pattern clip in **both** reachable flag states (Default+Linear, explicit `On`): `ramp_get` says `block`, `ramp_set block` says `changed:false`, no transaction, journal serial unchanged — new test | PASS |
| exhaustion | not applicable: `ramp_set` has no capacity axis. The ramp's fixed 32-knot cap is `theRampRefusesRatherThanGrows`, untouched | PASS |
| reconfiguration / saved data | the flag round-trips through `saveSettings`/`loadSettings` unchanged (`theRampIsTheDefaultForACurveClip` asserts `sample_accurate` absent/`"0"` and the reload) and the fix writes nothing, so no project file gains or loses an attribute | PASS |
| audio thread | no product change in a render path; the zero-allocation probe `theSampleAccuratePathAllocatesNothing` (0 allocations over 64 blocks) is unchanged | PASS |
| platform | test uses QtTest, `Track::create`, `QDomDocument` already used by the file, and no Qt-6-only API, POSIX path or `windows.h` name | not run on Windows; reviewed only |

## Commands and exit codes (all logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-8.r1/logs/`)

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target SampleAccurateAutomationTest -j4` (first attempt: `PatternStore` incomplete type in the test) | `build-1.log` | 2 |
| 2 | same, after `#include "PatternStore.h"` | `build-2.log` | 0 |
| 3 | `cd build/tests && ctest -R SampleAccurateAutomationTest --output-on-failure` — **RED**, fails at `reportedMode(pan.id()) == "block"` | `test-1-red.log` | 8 |
| 4 | `cmake --build build --target zene SampleAccurateAutomationTest -j4` (with the fix) | `build-3.log` | 0 |
| 5 | `ctest -R SampleAccurateAutomationTest` — **GREEN** | `test-2-green.log` | 0 |
| 6 | `QT_QPA_PLATFORM=offscreen ./SampleAccurateAutomationTest aPatternClipReportsAndAcceptsBlockMode` — evidence line `pattern-block pattern clip mode=block; ramp_set block -> changed:0, sample -> refused:1` | `test-3-green-single.log` | 0 |
| 7 | `cmake --build build --target SampleAccurateAutomationTest -j4` after strengthening the test (journal serial assertions) | `build-7-strengthened.log` | 0 |
| 8 | `ctest -R SampleAccurateAutomationTest` | `test-8-green-strengthened.log` | 0 |

### Step 4b — the test catches the bug (`proof-4b.sh`, re-run against the final test)

| command | log | EXIT |
|---|---|---|
| `git diff -- src/core/ControlCommandsAutomationRamp.cpp src/core/ControlReversibilityTableAutomationRamp.cpp > …/fix.patch` | `proof-4b-rerun.log` | 0 (6670 bytes) |
| `git apply -R …/fix.patch` | `proof-4b-rerun.log` | 0 |
| `cmake --build build --target zene SampleAccurateAutomationTest -j4` | `build-4-reverted.log` | 0 |
| `cd build/tests && ctest -R SampleAccurateAutomationTest --output-on-failure` — **FAILS** | `test-4-red-proof.log` | 8 |
| `git apply …/fix.patch` | `proof-4b-rerun.log` | 0 |
| `cmake --build build --target zene SampleAccurateAutomationTest -j4` | `build-5-restored.log` | 0 |
| `cd build/tests && ctest -R SampleAccurateAutomationTest --output-on-failure` — **PASSES** | `test-5-green-proof.log` | 0 |

The reverted run fails on the same assertion the RED run failed on
(`test-4-red-proof.log`: `Actual (reportedMode(pan.id())) : "sample" / Expected: "block"`,
`SampleAccurateAutomationTest.cpp:1053`).

### Family and gates

| command | log | EXIT |
|---|---|---|
| `cmake --build build --target AutomationPreFirstValueTest AutomationRenderLockTest AutomationLanesTest AutomationLaneChildrenTest AutomatableModelTest AutomationWriteToEndTest -j4` | `build-6-siblings.log` | 0 |
| `ctest -R "SampleAccurateAutomationTest|AutomationPreFirstValueTest|AutomationRenderLockTest|AutomationLanesTest|AutomationLaneChildrenTest|AutomatableModelTest|AutomationWriteToEndTest|AutomationDocsAgree"` — 9/9 pass | `test-7-family-rerun.log` | 0 |
| same set **plus** `ControlReversibilityTranscript` (first run, 10 tests) | `test-6-family.log` | 8 |
| `python3 tests/automation-docs-agree.py` | `gate-automation-docs-agree-final.log` | 0 |
| `python3 tests/automation-docs-agree.py --self-test` | `gate-automation-docs-agree-selftest.log` | 0 |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-feature-check-final.log` | 0 |

`test-6-family.log` records two failures that are now explained and gone:

1. `AutomationDocsAgreeSelfTest` — my first wording moved the sentence the gate's own self-test
   rewrites (`'`automation.ramp_set` refuses it (`Refused`).'`). The gate is not mine to edit, so
   `docs/KNOWN-LIMITATIONS.md` keeps that sentence verbatim and the new clause is the next
   sentence; the re-run passes (`test-7-family-rerun.log`, 9/9).
2. `ControlReversibilityTranscript` — fails with `the LADSPA host plugin 'ladspaeffect' is not in
   this build` (`test-6-family.log:120-122`), and `build/plugins/` holds no `ladspaeffect` target in
   this tree. Unrelated to this diff (no plugin or loader code touched); it is excluded from the
   family re-run and left failing for whoever owns that build configuration — see *Other findings*.

`feature_check.py` on the working tree that became this commit (9 changed files):

```
feature-check kads-new-p12-8 (base 34b5e30a2, 9 changed files; logs in …/build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

Re-run on the committed tree, with the report file itself as the tenth changed file
(`logs/gates-feature-check-committed.log`): `10 changed files`, the same eight PASS rows,
`RESULT: PASS`, `EXIT=0`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `build-4-reverted.log` EXIT=0 then `test-4-red-proof.log` EXIT=8 (`Actual "sample"` /
  `Expected "block"`, line 1053). Restored: `build-5-restored.log` EXIT=0, `test-5-green-proof.log`
  EXIT=0. The same test passed before either proof (`test-8-green-strengthened.log` EXIT=0).
- **Deterministic.** No wall-clock, sleep, thread or render timing: the fixture builds a real
  pattern-store automation clip through the same `Track::create(…, Engine::patternStore())` /
  `createClip()` / `addObject()` / `putValue()` calls the loader uses, sets the two flag states
  directly on the clip (`setRampSetting(Default)`, `setSampleAccurate(true)` — what
  `AutomationClip::loadSettings` does with the file attribute), and reads the answers back from
  `automation.ramp_get`/`ramp_set` and `ProjectJournal::topStepSerial()`. The audio device thread is
  stopped by the shared fixture, and nothing here waits on it.
- **At the cause and complete.** The mode the surface reports, the count it keeps and the
  before-state `ramp_set` compares against all come from one predicate
  (`src/core/ControlCommandsAutomationRamp.cpp:106-109`), so the write half and the read half cannot
  disagree again. The other caller of `AutomationClip::sampleAccurate()` is
  `Song::buildAutomationRamps()` (`src/core/Song.cpp:1682`), which only ever sees song automation
  tracks — the clips this predicate changes the answer for never reach it, so it stays correct
  unchanged. The 23 `automation.*` ids in the snapshot were walked: only `ramp_set`/`ramp_get` read
  or write the clip's `RampSetting`; `add_point`, `remove_point`, `clear`, `set_curve`, `draw_shape`,
  `transform`, `thin`, `write_to_end`, `move_point`, `add_trim`, `trim_get`, `trim_set`, `lane_add`,
  `lanes_set_collapsed`, `editor_mode`, `get_state`, `last_touched`, `latency_compensation`,
  `mode_set`, `record_mode_set` and `switches` touch points, lanes, `AutomationMode`, the record
  flag, latency or editor state, and report the clip through
  `control::automationJson()` (`src/core/ControlAutomationSupport.cpp:397-415`), which carries no
  sample flag — unaffected, and their tests pass in `test-7-family-rerun.log`.
- **No collateral damage.** Nothing is written by the new `block` answer (`changed:false`, no
  journal checkpoint, `topStepSerial()` compared before/after in the test), so saved projects are
  byte-identical and no undo step is created or consumed; the flag's save/load round trip is the one
  the pre-existing test pins. The refusal that remains is narrower, never wider, so no caller that
  legitimately exceeded the old check is now rejected: the old check refused `sample` **and**
  `block` on pattern clips, the new one refuses only `sample`.
- **Verdict evidence (ALREADY-FIXED / FALSE-POSITIVE item).** Not applicable — the verdict is
  FIXED. The code that showed it: pre-fix `src/core/ControlCommandsAutomationRamp.cpp:147-154`
  (blanket `Refused`) and `:109` (`modeName(clip->sampleAccurate())`), against
  `src/core/Song.cpp:1654-1661` (no ramp for a pattern clip).
- **Undo.** One call is still at most one step: a real mode change takes one `addJournalCheckPoint()`
  and offers one inverse; a `block` request on a pattern clip changes nothing and therefore records
  nothing, which the new test asserts through the journal serial and the registry's transaction
  list.
- **Realtime.** No added allocation, lock, wait, log or signal: the diff adds one `bool` predicate
  used from command handlers, two comment blocks and a narrower `if`. `include/AutomationClip.h` and
  `src/core/Song.cpp` are untouched, so no audio-path code changed and no header-driven rebuild was
  needed beyond `lmmsobjects`, `zene` and the one test.
- **GUI.** No file under `src/gui/` changed; the write half of feature row 9 has no interface
  toggle (`data/manual/index.html:261-262` says so), so there is no GUI entry point to drive and no
  screenshot/state-sequence artifact is claimed.
- **Registration.** No new product file; the changed fork-authored sources are already in
  `tests/fork-sources.txt` (`ControlCommandsAutomationRamp.cpp`,
  `ControlReversibilityTableAutomationRamp.cpp`) and the four inherited files I edited got a reason
  line each in `tests/upstream-modifications.txt` (file ends with a newline); `fork-sources` and
  `all-sources-reproduce` pass.
- **Portability.** The test uses only Qt 5.15/6-common API (`QCOMPARE`, `QVERIFY2`, `QDomDocument`
  already used in the file, `Engine::patternStore()`), no Qt-6-only call, no `windows.h` macro name
  and no `std::filesystem`.

## Other findings

- `ControlReversibilityTranscript` (`build/tests`, this tree) fails because the LADSPA host plugin
  is not built here: `expected ok=true, got {'error': {'kind': 'not_found', 'message': "the LADSPA
  host plugin 'ladspaeffect' is not in this build"}}` (`logs/test-6-family.log:120-122`), and
  `build/plugins/` contains no `ladspaeffect` directory. Pre-existing configuration gap, not fixed
  here.
- `automation.ramp_get`'s and `automation.ramp_set`'s registered `description` strings were left
  untouched: changing them would need `tools/mcp-zene-control/zene_control/commands_snapshot.json`
  regenerated from a live instance, and the sentences still describe the command's contract. The
  mode resolution is documented at the code and in the five doc sites above.
