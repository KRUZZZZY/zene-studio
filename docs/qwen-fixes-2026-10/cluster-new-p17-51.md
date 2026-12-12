FIXED

# cluster new-p17-51: a refused read left the caller's report describing the earlier file

## Finding

`src/core/DawProjectRead.cpp` (pre-fix line numbers): `dawProjectModelFromXml` returned on a parse refusal
(`:340-360`) and `readDawProject` returned when the ZIP read failed (`:502-506`) with only `*error` set. A
caller that reuses one `DawProjectReadReport` across files therefore read `false` while the report still
said `ok == true` with the previous file's counts, title and deviations.

## Decision: REAL

Evidence on the pre-fix commit `34b5e30a2` (`git show 34b5e30a2:src/core/DawProjectRead.cpp`):

- `src/core/DawProjectRead.cpp:502-506` — the ZIP refusal branch sets `*error = zipError` and returns; `report`
  is never written.
- `src/core/DawProjectRead.cpp:340-360` — both refusal returns of `dawProjectModelFromXml` (`!parseDocument`
  and `reader.hasError()`) set `*error` only; `report` is never written.
- The intended contract is the report itself: `include/DawProjectInterchange.h:457-458` declares
  `bool ok` and `QString error; //!< the refusal, verbatim, when ok is false`, and
  `include/DawProjectInterchange.h:475-477` says the deviations are "Filled on a refusal too, so a refusal can
  list all of it". A refusal report is a supported state, not an error of the caller.
- The function's own later failure paths already do it right: `src/core/DawProjectRead.cpp:535-538` (pre-fix)
  sets `local.error = refusal;` and `*report = local;` for the missing-project and refused-document cases. The
  two other failure paths were simply left out.
- The report is consumed on refusals: `src/core/ControlCommandsDawProject.cpp:97-107` (`unreadable`) builds the
  typed refusal message from `report.deviations`, so a stale report is a stale refusal description.

A caller that keeps one report is exactly what the API allows; nothing documents the report as write-only on
success. So this is real, not a false positive, and it was not already fixed: the RED run below fails on
`!report.ok`.

## The fix (at the cause, both paths)

- `src/core/DawProjectRead.cpp:75-86` — new `fillRefusalReport(report, collected, error)`: copies what was
  collected, forces `ok = false` and sets `error` verbatim; a null `report` is a no-op.
- `src/core/DawProjectRead.cpp:355-360` and `:364-368` — `dawProjectModelFromXml` calls it on both refusal
  returns, with the parser's own `local` report (its deviations and loss counts) and the refusal sentence that
  also goes into `*error`. `*model` is still untouched on a refusal, as documented.
- `src/core/DawProjectRead.cpp:513-523` — `readDawProject`'s ZIP-refusal branch builds the container report
  (`fillContainerCounts(zip, &refused)`, empty because the ZIP reader records nothing when it refuses) and
  fills the caller's report before returning.
- `include/DawProjectInterchange.h:454`, `:524-528`, `:540-544` — the three doc comments now state the refusal
  contract (`ok` false, `error` set, deviations collected so far) instead of "What one successful read
  produced", which contradicted the struct's own `ok`/`error` fields.

Callers and siblings checked:

- `readDawProject` callers: `src/core/ControlCommandsDawProject.cpp:451` and `:520` pass a fresh local report
  per call (their messages are unchanged), `tools/dawproject-roundtrip-proof.cpp:177` and `:190` pass `nullptr`,
  which the helper handles.
- `dawProjectModelFromXml` callers: only `readDawProject` (`src/core/DawProjectRead.cpp:533`) and the tests.
  `readDawProject` passes a local `parsed` report and keeps its own container report, so its behaviour is
  unchanged; the parser's deviations are empty in practice (the container owns them) and its loss counts remain
  available to a direct caller.
- Sibling writer: `writeDawProject` also assigns its report only at the end, but `DawProjectWriteReport`
  (`include/DawProjectInterchange.h:380-393`) has no `ok`/`error` field at all - it can only describe a file that
  was written. Nothing to fill; left untouched.
- The layer under it, `dawProjectZipReadTolerant`, defines its report on success only, so the container refusal
  carries the empty counts rather than inventing them.

## Regression tests

`tests/src/core/DawProjectInterchangeRoundTripTest.cpp` (existing file for the area; registered in
`tests/upstream-modifications.txt`). No clocks, sleeps, threads or environment: the fixtures are bytes written
into the test's own `QTemporaryDir`, and the same report variable is reused across two reads on purpose.

1. `aRefusedContainerReplacesWhatTheReportDescribed` (`:1068`) - reads a real container whose `project.xml`
   points at a missing `<File>` (report: `ok`, 2 entries, 1 referenced file, 1 `missing_referenced_file`
   deviation, title "First"), then reads a file that is not a ZIP with the SAME report. Requires `!ok`,
   `report.error == refusal`, zero counts, no deviations, no title. Then a control: a container whose
   `project.xml` is refused (tempo 5000) keeps filling the report (a path that already worked).
2. `aRefusedDocumentReplacesWhatTheReportDescribed` (`:1136`) - parses a valid document into a report
   (`ok`, application "Probe"), then asks `dawProjectModelFromXml` about a document refused for its tempo with
   the same report. Requires `!ok`, `report.error == refusal`, empty application name, and the refused model
   still untouched.

Test matrix (procedure step 3):

- Normal path: test 1's first read and test 2's first parse assert `ok` and the real counts; the existing 66
  cases in the file are unchanged and still pass.
- Failure path: not-a-ZIP (`test 1`), refused `project.xml` through the container (`test 1` control) and
  refused document through the parser (`test 2`).
- Exhaustion: none - the fix adds no loop and no bound; the ZIP size/count bounds are untouched.
- Reconfiguration: none - no runtime state, setting or command changed.
- Audio thread: not touched - file reading only; no allocation, lock, wait or log added on any audio path.
- Supported platforms: Qt Core only (`QString`, `QByteArray`, `QXmlStreamReader`, `QFile`, `QTemporaryDir`); no
  platform-specific code, no Qt-6-only API. The test runs under the existing `QT_QPA_PLATFORM=offscreen` property.

## Commands and results

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-51.r1/logs/`.

| Step | Command (worktree unless noted) | EXIT | Log |
|---|---|---|---|
| RED (test added, no fix) | `cmake --build build --target DawProjectInterchangeRoundTripTest -j4` | 0 | `build-1.log` |
| RED run | `ctest -R DawProjectInterchangeRoundTripTest --output-on-failure` (from `build/tests`) | **8** | `test-1.log` - `FAIL! : …aRefusedContainerReplacesWhatTheReportDescribed() '!report.ok' returned FALSE.`; `FAIL! : …aRefusedDocumentReplacesWhatTheReportDescribed() '!report.ok' returned FALSE.`; `Totals: 66 passed, 2 failed` |
| GREEN build | `cmake --build build --target zene DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest -j4` | 0 | `build-2.log` |
| GREEN run | `ctest -R "DawProjectInterchangeRoundTripTest|DawProjectDeflateImportTest" --output-on-failure` | **0** | `test-2.log` - 2/2 passed |
| 4b patch written | `git diff -- src/core/DawProjectRead.cpp include/DawProjectInterchange.h > …/logs/fix.patch` | 0 | `fix.patch` (101 lines) |
| 4b revert | `git apply -R …/logs/fix.patch` | **0** | `step4b-1-revert.log` |
| 4b rebuild without fix | `cmake --build build --target DawProjectInterchangeRoundTripTest -j4` | 0 | `build-3-reverted.log` |
| 4b run without fix | `ctest -R DawProjectInterchangeRoundTripTest --output-on-failure` | **8** | `test-3-reverted.log` - both new tests `FAIL! … '!report.ok' returned FALSE`; `Totals: 66 passed, 2 failed` |
| 4b re-apply | `git apply …/logs/fix.patch` | **0** | `step4b-2-apply.log` |
| 4b rebuild with fix | `cmake --build build --target zene DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest -j4` | 0 | `build-4-reapplied.log` |
| 4b run with fix | `ctest -R "DawProjectInterchangeRoundTripTest|DawProjectDeflateImportTest" --output-on-failure` | **0** | `test-4-reapplied.log` - 2/2 passed |
| Header consumer rebuilt | `cmake --build build --target ProjectContainerTest -j4` | 0 | `build-5-projectcontainer.log` |
| Header consumer run | `ctest -R ProjectContainerTest --output-on-failure` | **0** | `test-5-projectcontainer.log` - 1/1 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `feature-check-1.log` (before the registration line), `feature-check-2.log` (all five changed files) |

Gate table (`feature-check-2.log`, unpiped exit 0):

```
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

## Not run

- The full ctest suite (1090 tests): the change is confined to the DAWproject reader and the report it fills.
  Its two test executables, plus the only other test executable that includes the changed header
  (`ProjectContainerTest`), were rebuilt and run.
- GUI or audio paths: none touched. No control command was added, so `ControlCommandsSnapshot` and the
  reversibility tables are unaffected.
- Local TSan: does not run on this box; the change adds no concurrency (plain struct copies on the caller's
  thread in file-reading code).

## Self-check

Answers to the pre-submit check's five ASK items (`submit-check-1.log`).

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted
   (`git apply -R logs/fix.patch`, EXIT 0; rebuild EXIT 0): `ctest -R DawProjectInterchangeRoundTripTest`
   **EXIT 8**, `FAIL! : …aRefusedContainerReplacesWhatTheReportDescribed() '!report.ok' returned FALSE.` and
   the same for `aRefusedDocumentReplacesWhatTheReportDescribed()`, `Totals: 66 passed, 2 failed`
   (`test-3-reverted.log`; same result in the first RED run, `test-1.log`). With the fix (`git apply
   logs/fix.patch`, EXIT 0; rebuild EXIT 0): **EXIT 0**, 2/2 tests passed (`test-2.log`, `test-4-reapplied.log`).
2. **The test is deterministic.** No clock, sleep, thread, environment variable or ordering dependency. The
   inputs are fixed byte fixtures written into the test's own `QTemporaryDir`: a valid container whose
   `project.xml` references `media/kick.wav` (which the container does not hold), a 26-byte non-ZIP file, a
   container whose `project.xml` declares `<Tempo value="5000"/>`, and a document with the same out-of-range
   tempo. The seam the test drives is the documented API itself: one `DawProjectReadReport` reused across two
   reads, which is exactly the caller the bug is about.
3. **The fix is at the cause and complete: every caller and sibling checked.** `readDawProject`'s callers are
   `src/core/ControlCommandsDawProject.cpp:451` and `:520` (fresh local report each; message unchanged) and
   `tools/dawproject-roundtrip-proof.cpp:177`, `:190` (`nullptr` report; the helper returns early).
   `dawProjectModelFromXml`'s only product caller is `readDawProject` (`src/core/DawProjectRead.cpp:533`),
   which keeps its own container report, so the parser's new refusal fill changes nothing there. The sibling
   writer `writeDawProject` assigns its report only on success, but `DawProjectWriteReport`
   (`include/DawProjectInterchange.h:380-393`) has no `ok`/`error` field - it can only describe a written file,
   so there is nothing to fill and it was left untouched. The layer below, `dawProjectZipReadTolerant`,
   documents its report on success only, so the container refusal carries its (empty) counts rather than
   inventing values.
4. **No collateral damage.** The success path is untouched (`*report = parsed`, `ok = true`); old projects load
   exactly as before (`ProjectContainerTest` 1/1, `test-5-projectcontainer.log`), the 66 pre-existing cases in
   the round-trip test still pass, and `DawProjectDeflateImportTest` 1/1 passes (`test-2.log`,
   `test-4-reapplied.log`). No limit, bound or check was added or changed - the ZIP limits are untouched - so no
   other caller can be newly rejected. Command reply text is unchanged because the new container refusal
   carries no deviations. The header change is comments only.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED. The REAL evidence is
   `src/core/DawProjectRead.cpp:502-506` and `:340-360` on `34b5e30a2` (report never written) against the
   intended contract at `include/DawProjectInterchange.h:457-458` and `:475-477` and the already-correct
   failure path at `src/core/DawProjectRead.cpp:535-538`.

Additional self-checks:

- **Verdict backed by evidence.** REAL, with the pre-fix lines quoted above from `git show 34b5e30a2:…`, and
  the RED run failing on `!report.ok` for both new tests.
- **Realtime, undo and commands.** No audio-thread code, no undo step, no control command added, so the
  `ControlCommandsSnapshot` canary and the reversibility tables are unaffected.
- **Registration.** `src/core/DawProjectRead.cpp` and `include/DawProjectInterchange.h` are fork-authored and
  already in `tests/fork-sources.txt`; the modified inherited test file got a new line in
  `tests/upstream-modifications.txt` (file ends with a newline). The `fork-sources` gate passes.

## Other findings

- None observed in the code this fix touches.
