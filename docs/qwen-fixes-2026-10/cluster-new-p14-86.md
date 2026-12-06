FIXED

# Cluster new-p14-86: the writer accepts metre denominators its reader refuses

**Verdict: REAL, fixed at the cause.** The writer's metre check was `isPowerOfTwo` only; the reader's is
`isSupportedTempoMapDenominator` (a power of two up to `TempoMapLargestDenominator`, 32). A model with
denominator 64 was written successfully, and the document it produced is refused by this module's own reader.

## Evidence for REAL (code read this session)

- Writer before the fix: `src/core/DawProjectWriteRefusal.cpp:102` `if (!isPowerOfTwo(model.denominator))`
  and the metre-point twin at `:115` `if (!isPowerOfTwo(point.denominator))` - any power of two, so 64 and 128 pass.
- Reader: `src/core/DawProjectRead.cpp:99` `if (!isSupportedTempoMapDenominator(denominator))`, the global and
  every `<TimeSignaturePoint>` (`src/core/DawProjectRead.cpp:163`, `:254`).
- The predicate: `include/TempoMap.h:56-60` accepts exactly 1, 2, 4, 8, 16, 32; `include/TempoMap.h:52`
  `TempoMapLargestDenominator = 32`. The engine's map uses the same rule (`src/core/TempoMap.cpp:71-76`,
  `TempoMap::validEvent` at `:103`).
- The public contract the writer breaks: `include/DawProjectInterchange.h:516-521` says `dawProjectXmlFromModel`
  is false when the model holds a value the engine cannot read back, and the model is caller-supplied
  (`include/DawProjectInterchange.h:522`), as is `writeDawProject` (`:533`), which reaches the same refusal
  through `dawProjectXmlFromModel` (`src/core/DawProjectWrite.cpp:557`) and `modelRefusal` (`:303`).
- Observed, not inferred: with the product change reverted, `dawProjectXmlFromModel` returned true for a model
  with denominator 64 (`test-5-reverted.log`): `FAIL! ... (global time-signature denominator 64 was written,
  and this module's reader refuses the document it produced)`.
- Reachability note, stated honestly: a session cannot hold 64 today - `MeterModel`'s denominator model is
  1..32 (`src/core/MeterModel.cpp:37`) - so the defect is in the model API contract (any caller-built
  `DawProjectModel`), not in saving a session. The earlier report `cluster-new-p10-100-port.md` recorded this
  exact gap as "noted, not changed"; this job closes it.

## Change (product code, 3 files, 22 lines net)

- `src/core/DawProjectWriteRefusal.cpp:98` and `:112`: both denominator checks now call
  `isSupportedTempoMapDenominator` - the reader's own predicate - instead of the local `isPowerOfTwo`, and the
  two messages name the engine's rule (`a power of two up to 32`). The local `isPowerOfTwo` helper is removed:
  the two denominator checks were its only users (grep for `isPowerOfTwo` under `src/` finds no other caller).
- `src/core/DawProjectWriteRefusal.h:44-46`: the declaration's contract now states the denominator rule.
- `include/DawProjectInterchange.h:518-520`: the `dawProjectXmlFromModel` doc comment states the rule.

No new function, no control command, no undo, no audio-thread code, no change to the reader.

## Test matrix (written before editing)

| Path | How it is covered |
|---|---|
| Normal | `tests/src/core/DawProjectInterchangeRoundTripTest.cpp:2220`, denominators 1, 2, 4, 8, 16, 32 for the global signature and for a metre point: the writer accepts, and `dawProjectModelFromXml` reads the produced XML back with the same denominator. |
| Failure | Denominators 64 and 128 (powers of two above the limit), global and metre point: the writer must refuse, and the refusal must name `denominator`. Plus the reader control: a hand-built `<TimeSignature denominator="64">` document is refused with a denominator message, so the test shows the writer/reader disagreement on one page. |
| Exhaustion | Not applicable: the refusal is a single integer value check with no count, size or allocation bound. The family's capacity tests (`overCapacityTempoImportIsRefusedBeforeMutation`, `overCapacityMeterImportIsRefusedBeforeMutation`) still pass. |
| Reconfiguration | The metre-point (map event) path is driven by setting `meterPoints[0].denominator`; it is the same value written by the map writer and the sibling of the global check. |
| Audio thread | The refusal runs in the offline export path (`modelRefusal`, before a byte is written), never per audio period. Nothing added allocates, locks, waits, logs or emits. |
| Platforms | Plain C++20 plus an existing `inline` predicate from `include/TempoMap.h`; no Qt-6-only API, no POSIX path use, no filesystem in the test. Built and run here with GCC 16.2.1 / Qt 6.12. |

Prerequisites checked before editing: the test binary target `DawProjectInterchangeRoundTripTest` exists in
`tests/CMakeLists.txt:1219` and CTest registers it as #423; `src/core/DawProjectWriteRefusal.cpp` is registered
in `tests/fork-sources.txt:2073` and `include/DawProjectInterchange.h` at `tests/fork-sources.txt:1149`; the test
file is registered in `tests/all-sources.txt:2989`. No registration change was needed.

## Commands and exit codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-86.r1/logs`)

| Step | Command | Exit | Result |
|---|---|---:|---|
| RED build | `cmake --build build --target DawProjectInterchangeRoundTripTest -j4 > …/build-1-red.log 2>&1` | 0 | Built (`build-1-red.log`) |
| RED run (unfixed writer, test before its reader control was added) | `cd build/tests && ctest -R DawProjectInterchangeRoundTripTest --output-on-failure > …/test-1-red.log 2>&1` | **8** | `FAIL! ... unsupportedTimeSignatureDenominatorsAreRefusedByTheWriter() '!dawProjectXmlFromModel(global, &xml, &error)' returned FALSE. (global time-signature denominator 64 was written, ...)`; 65 passed, 1 failed |
| GREEN build (fix + all DawProject test targets + `ProjectContainerTest`, which includes the changed header) | `cmake --build build --target zene DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest ProjectContainerTest -j4 > …/build-2-green.log 2>&1` | 0 | Built |
| GREEN run, mixed filter | `cd build/tests && ctest -R 'DawProject\|ProjectContainer' --output-on-failure > …/test-2-green.log 2>&1` | 8 | `ProjectContainerTest` Passed, `DawProjectInterchangeRoundTripTest` Passed, `DawProjectDeflateImportTest` Passed; `ProjectContainerEntriesTest`, `ProjectContainerSaveTest`, `ProjectContainerSaveAsGuiTest` are **Not Run**: their executables are not built in this tree (CTest prints `Unable to find executable`). Their source was not touched; this is a coverage gap of this build tree, not a failure of the change. |
| GREEN run, family | `cd build/tests && ctest -R DawProject --output-on-failure > …/test-3-family.log 2>&1` | **0** | `100% tests passed out of 2` (#423, #424) |
| GREEN, the new slot alone | `cd build/tests && ./DawProjectInterchangeRoundTripTest unsupportedTimeSignatureDenominatorsAreRefusedByTheWriter > …/test-4-slot.log 2>&1` | **0** | `PASS : ...unsupportedTimeSignatureDenominatorsAreRefusedByTheWriter()` |
| Proof, revert | `git diff -- src/core/DawProjectWriteRefusal.cpp src/core/DawProjectWriteRefusal.h include/DawProjectInterchange.h > …/fix.patch` | 0 | `fix.patch`, 4143 bytes |
| Proof, revert | `git apply -R …/fix.patch` | 0 | product files back at HEAD, test file still modified |
| Proof, rebuild | `cmake --build build --target zene DawProjectInterchangeRoundTripTest -j4 > …/build-3-reverted.log 2>&1` | 0 | Built |
| **RED (final test, reverted fix)** | `cd build/tests && ctest -R DawProjectInterchangeRoundTripTest --output-on-failure > …/test-5-reverted.log 2>&1` | **8** | `FAIL! : ...unsupportedTimeSignatureDenominatorsAreRefusedByTheWriter() '!dawProjectXmlFromModel(global, &xml, &error)' returned FALSE. (global time-signature denominator 64 was written, and this module's reader refuses the document it produced)`; 65 passed, 1 failed |
| Proof, restore | `git apply …/fix.patch` | 0 | product files restored |
| Proof, rebuild | `cmake --build build --target zene DawProjectInterchangeRoundTripTest -j4 > …/build-4-reapplied.log 2>&1` | 0 | Built |
| **GREEN (restored)** | `cd build/tests && ctest -R DawProject --output-on-failure > …/test-6-reapplied-green.log 2>&1` | **0** | `100% tests passed out of 2` |

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > …/gate-1-feature-check.log 2>&1`

```
feature-check kads-new-p14-86 (base 3436a808b, 4 changed files; logs in …/build/feature-check)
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

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `git apply -R …/fix.patch` (EXIT 0), rebuild (`build-3-reverted.log`, EXIT 0), `ctest -R
   DawProjectInterchangeRoundTripTest` (EXIT **8**, `test-5-reverted.log`, quoted above). Restored:
   `git apply …/fix.patch` (EXIT 0), rebuild (`build-4-reapplied.log`, EXIT 0), `ctest -R DawProject`
   (EXIT **0**, `test-6-reapplied-green.log`).
2. **Deterministic.** The test drives a value struct through the public in-memory conversions
   (`dawProjectXmlFromModel` -> `dawProjectModelFromXml`); no file, no clock, no sleep, no thread, no engine
   state, no injected seam needed - the denominator is the literal value under test.
3. **At the cause and complete.** Both denominator sites in `meterRefusal` are fixed (`:98` global, `:112`
   metre point). The one local helper they used (`isPowerOfTwo`) is removed, and no other caller used it
   (grep for `isPowerOfTwo` under `src/` after the change finds only the test file's comment). Both public
   write entry points reach the same refusal: `writeDawProject` -> `dawProjectXmlFromModel`
   (`src/core/DawProjectWrite.cpp:557`) -> `modelRefusal` (`:303`). The reader is unchanged. The MIDI
   interchange path is not a sibling with the same bug: it validates through `TempoMap::validEvent`
   (`src/core/SmfInterchange.cpp:508`), which applies `isSupportedTimeSignature`
   (`src/core/TempoMap.cpp:71-76`). The two header comments that stated the old, incomplete rule are updated
   (`src/core/DawProjectWriteRefusal.h:44-46`, `include/DawProjectInterchange.h:518-520`), and every target
   that includes the changed public header was rebuilt (`zene`, both DawProject tests, `ProjectContainerTest`).
4. **No collateral damage.** Every denominator the engine's meter offers (1, 2, 4, 8, 16, 32) still writes and
   now also reads back - that is the positive half of the same test. No session can carry a value the new check
   rejects: `MeterModel`'s denominator model is bounded 1..32 (`src/core/MeterModel.cpp:37`), and the reader
   already refused anything else, so saved documents and the load path are unchanged. The changed header is
   included by three test targets; `ProjectContainerTest` ran and passed (`test-2-green.log`), the other two
   passed in `test-3-family.log` and `test-6-reapplied-green.log`. No new control command, no undo change, no
   audio-path code (`dawProjectXmlFromModel` is an offline export call; nothing in the diff allocates, locks,
   waits, logs or emits on a render thread).
5. **Verdict claims.** The verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE, so no not-real justification is
   needed; the REAL evidence is the code references and the RED run above.

## Other findings

- The reader's own test `invalidTimeSignaturesAreRefused` (`tests/src/core/DawProjectInterchangeRoundTripTest.cpp:1067`)
  covers denominators 0, -4 and 3 but not a power of two above 32; the new test's reader control adds 64. Not a
  defect, a coverage gap; left the existing test untouched.
- `src/core/ControlCommandsTransportMap.cpp:320` bounds the `transport` metre command's denominator to 1..32 but
  does not require a power of two; `TempoMap::validEvent` refuses a non-power-of-two afterwards. Outside this
  finding and not changed here.
- Three `ProjectContainer*` test binaries are not built in this worktree's build tree, so `ctest -R ProjectContainer`
  reports them as "Not Run". Not caused by this change; building them was outside this job's scope.
