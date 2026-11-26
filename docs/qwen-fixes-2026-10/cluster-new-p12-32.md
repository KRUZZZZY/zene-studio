ALREADY-FIXED

# Cluster new-p12-32

Finding: "MIDI export treats any temporary file as a successful export"
(`src/core/ControlCommandsProjectLifecycle.cpp:270`). The handler was said to check only whether
the temporary path exists, so an empty or incomplete file could be installed over a valid export
and reported as success.

## Verdict

The finding was real against the code it was written about, and the branch already fixes it. The
handler no longer guesses from the file's presence: `Song::exportProjectMidi` returns an
`ExportOutcome` (`NotCreated` / `Incomplete` / `Written`), the command refuses everything but
`Written`, refuses a zero-byte temporary output, and only then installs it atomically.

The fix arrived with cluster review-354232bbf (commits `0ed06c4ffc` "MIDI export exclusive
no-clobber temp creation", `4c384371cb` "the MIDI export owns its temporary file by creating it"),
and its record is `docs/qwen-fixes-2026-10/cluster-review-354232bbf.md`. The pre-fix handler is
reconstructible from the parent commit (dumped to the log folder as `logs/handler-before-fix.cpp`):

```cpp
Engine::getSong()->exportProjectMidi(temp);
const QFileInfo written(temp);
if (!written.exists()) { return refused(...); }
const qint64 bytes = static_cast<qint64>(written.size());
```

That is exactly the existence-only test the finding describes. Nothing in the current tree does
that any more.

What this lane adds is the one piece of the finding without regression coverage: a temporary file
that is created but stays EMPTY. `anEmptyTemporaryFileIsNeverInstalled`
(`tests/src/core/MidiExportTest.cpp`) drives the real command while the kernel refuses every byte
of the export, so the temporary file is zero bytes long; the command must refuse, remove it, and
leave the previous export byte for byte. It fails against the pre-fix handler and passes against
the code on this branch (exit codes below).

## Evidence (file:line, current tree)

- `src/core/ControlCommandsProjectLifecycle.cpp:455`: the export goes to a unique sibling path.
- `src/core/ControlCommandsProjectLifecycle.cpp:464-472`: the handler asks the export what it did
  and refuses any outcome other than `Written`; only a file this call created and left partial
  (`Incomplete`) is removed, so a path that was taken is never touched. No existence check decides
  ownership.
- `src/core/ControlCommandsProjectLifecycle.cpp:473-479`: a zero-byte output is refused and
  removed. An empty file can never be installed.
- `src/core/ControlCommandsProjectLifecycle.cpp:480-493`: the atomic replacement runs only after
  both guards, and `success` is returned only then.
- `plugins/MidiExport/MidiExport.cpp:83-86`: the output is created `WriteOnly | NewOnly`; a failed
  open returns `NotCreated`, so nothing at the path is claimed.
- `plugins/MidiExport/MidiExport.cpp:281-286`: `writeOk` covers `chunkOk`, the stream status and
  the pre-close file error; the verdict comes from `exportOutcomeAfterClose(f, writeOk)` after the
  close, so a flush or close error is `Incomplete`.
- `src/core/Song.cpp:3064-3077`: `exportProjectMidi` returns the filter's outcome; a filter that
  cannot be instantiated returns `NotCreated`.
- `src/core/Song.cpp:3086-3094`: `exportOutcomeAfterClose` returns `Incomplete` for a failed close
  and `Written` only when `writeOk` holds.
- `src/gui/MainWindow.cpp:1943-1944`: File > Export MIDI dispatches `project.export_midi` - the
  fixed handler is the user path, not a side door.

Existing regression cases that guard the same contract (all pass, see the runs below):
`aCollidingTemporaryPathKeepsTheUserFileAndThePreviousExport`,
`aFailedCloseLeavesThePreviousExportInPlace`, `aRefusedWriteIsAFailedExportNotASuccess`,
`anUncreatableDestinationIsNotReportedAsWritten` (`tests/src/core/MidiExportTest.cpp`), and
`exportMidiDoesNotReportAStaleFileAsAFreshExport`,
`exportMidiLeavesAUserFileWithTheOldTemporaryNameAlone`, `replacingAnExportIsAtomic`
(`tests/src/core/ControlSuccessPathsTest.cpp`).

## Proving the guard is load-bearing (no product change committed)

`logs/bug-reintroduced.patch` is a temporary reintroduction of the pre-fix handler (existence-only
check, outcome and empty-file guards removed; the exporter is untouched). It was generated with
`git diff`, the tree restored with `git apply -R`, and never committed.

- RED with the old handler, before the new test: `ctest -R '^MidiExportTest$'` EXIT **8**,
  3 failures (`logs/test-03-red.log`): `aCollidingTemporaryPathKeepsTheUserFileAndThePreviousExport`
  (`MidiExportTest.cpp:455`), `aFailedCloseLeavesThePreviousExportInPlace` (`:496`),
  `aRefusedWriteIsAFailedExportNotASuccess` (`:551`) - each "the export reported success although
  ...".
- RED with the old handler and the new test: `ctest -R '^MidiExportTest$'` EXIT **8**, 4 failures
  (`logs/test-08-red-with-new-test.log`), the new one at `MidiExportTest.cpp:598`:
  `'!result.ok' returned FALSE. (the export reported success for an empty temporary file)`.
- GREEN on the branch's code: `ctest -R '^MidiExportTest$'` EXIT **0** (`logs/test-09-green-final.log`);
  the binary reports `Totals: 15 passed, 0 failed` (`logs/test-10-green-binary.log`).

## Determinism

No sleeps, timers, threads or wall-clock reads. The empty file is produced by the kernel:
`FileSizeLimit(0)` sets `RLIMIT_FSIZE` to 0 and ignores `SIGXFSZ` for the duration; every write the
export makes is refused, so the temporary file the command created stays empty. The path is the
product's own test seam `control::setControlExportMidiTempPathHook`, and the limit is released
before the assertions and restored by the guard's destructor on every exit path. The case is
POSIX-only and `QSKIP`s elsewhere, as does the sibling refused-write case.

## Commands run (exit codes copied from the logs)

All from the worktree unless noted; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-32.r1/logs/`.

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target MidiExportTest -j4` | 0 | `build-01.log` |
| 2 | `ctest -R '^(MidiExportTest\|ControlSuccessPathsTest)$' --output-on-failure` (from `build/tests`) | 8 | `test-01.log` - `ControlSuccessPathsTest` was not built yet (`Not Run`); `MidiExportTest` passed |
| 3 | `cmake --build build --target ControlSuccessPathsTest -j4` | 0 | `build-02.log` |
| 4 | same ctest as #2 | 8 | `test-02.log` - `MidiExportTest` passed; `ControlSuccessPathsTest` failed 3 cases unrelated to this finding (`controller.template_save` and two `QDir().mkpath()` calls under `$HOME/Documents/Zene Studio` report FALSE in this sandbox); the three export cases and the rest passed |
| 5 | `git apply logs/bug-reintroduced.patch` (pre-fix handler) and rebuild | 0 / 0 | `build-03-red.log` |
| 6 | `ctest -R '^MidiExportTest$' --output-on-failure` (from `build/tests`, RED) | 8 | `test-03-red.log` |
| 7 | `git apply -R logs/bug-reintroduced.patch` and rebuild | 0 / 0 | `build-04-green.log` |
| 8 | `ctest -R '^MidiExportTest$' --output-on-failure` (GREEN) | 0 | `test-04-green.log` |
| 9 | `./ControlSuccessPathsTest exportMidiDoesNotReportAStaleFileAsAFreshExport exportMidiLeavesAUserFileWithTheOldTemporaryNameAlone replacingAnExportIsAtomic` (from `build/tests`) | 0 | `test-05-export-cases.log` |
| 10 | `cmake --build build --target MidiExportTest -j4` (with the new test) | 0 | `build-05-new-test.log` |
| 11 | `./MidiExportTest anEmptyTemporaryFileIsNeverInstalled` (from `build/tests`) | 0 | `test-06-new-test-green.log` |
| 12 | `git apply logs/bug-reintroduced.patch` and rebuild | 0 / 0 | `build-07-red-with-new-test.log` |
| 13 | `ctest -R '^MidiExportTest$' --output-on-failure` (RED, with the new test) | 8 | `test-08-red-with-new-test.log` |
| 14 | `git apply -R logs/bug-reintroduced.patch` and rebuild | 0 / 0 | `build-08-green-final.log` |
| 15 | `ctest -R '^MidiExportTest$' --output-on-failure` (GREEN, final) | 0 | `test-09-green-final.log` |
| 16 | `./MidiExportTest` (from `build/tests`) | 0 | `test-10-green-binary.log` - `Totals: 15 passed, 0 failed` |
| 17 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-feature-check-01.log` - all eight rows PASS, `RESULT: PASS` |

`git status --porcelain` after step 14 showed only `tests/src/core/MidiExportTest.cpp`; the product
file is byte-identical to HEAD (`git diff --stat -- src/core/ControlCommandsProjectLifecycle.cpp`
empty). The temporary patches live in the run's log folder, not in git.

## Files committed

- `tests/src/core/MidiExportTest.cpp` - the new `anEmptyTemporaryFileIsNeverInstalled` case.
- `docs/qwen-fixes-2026-10/cluster-new-p12-32.md` - this report.

No product file changed, no new control command, no header changed. The test file is already
registered (`tests/fork-sources.txt`, `tests/all-sources.txt`) and a member of the existing
`MidiExportTest` target, so no registration change is needed; the `fork-sources`,
`all-sources-reproduce` and `check-namespace` gates PASS.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** The product
   change here is the branch's existing guard. With `logs/bug-reintroduced.patch` applied (old
   existence-only handler), `ctest -R '^MidiExportTest$'` EXIT **8** and
   `anEmptyTemporaryFileIsNeverInstalled` fails at `MidiExportTest.cpp:598` (`test-08-red-with-new-test.log`).
   Restored, the same command EXIT **0** (`test-09-green-final.log`). The same experiment makes the
   three pre-existing cases fail too (3 of 12 before the new test, `test-03-red.log`).
2. **Deterministic.** `RLIMIT_FSIZE = 0` (a kernel rule) plus the product seam
   `setControlExportMidiTempPathHook`; no clock, no sleeps, no threads. The limit is released
   before the assertions and restored by `FileSizeLimit`'s destructor; the case `QSKIP`s on
   non-POSIX platforms.
3. **Fix at the cause and complete.** No product code was changed; the verdict rests on the
   existing implementation. Callers of `exportProjectMidi`: the command handler
   (`ControlCommandsProjectLifecycle.cpp:464`) and the tests; File > Export MIDI reaches that same
   handler (`MainWindow.cpp:1943`). `tryExport` has one implementation (`MidiExport.cpp:74`). The
   sibling `interchange.smf_export` (`ControlCommandsInterchange.cpp:197`) does not use this
   temporary-file pattern: it writes the target through `interchange::writeConductorTrack`, refuses
   an existing file unless `overwrite` is true, and refuses on the writer's own error, so it has no
   existence-guess to fix. Other control commands that write files (`project.save_as_template`)
   snapshot and restore their files instead of inferring success from existence.
4. **No collateral damage.** The change is a test only: no saved-data or project format touched, no
   new limit or check in product code, no behaviour outside the finding changed. The only
   process-wide effect (the file size limit and the `SIGXFSZ` disposition) is inside the test and
   is restored on every exit path; `aRefusedWriteIsAFailedExportNotASuccess` already relies on the
   same guard.
5. **ALREADY-FIXED evidence.** `ControlCommandsProjectLifecycle.cpp:464-479` (outcome and
   emptiness guards) and `:480-493` (atomic install only after them);
   `plugins/MidiExport/MidiExport.cpp:83-86` and `:281-286` (exclusive creation and a
   post-close verdict); `src/core/Song.cpp:3064-3077` and `:3086-3094` (the outcome the handler
   reads). The pre-fix code is in `logs/handler-before-fix.cpp` (from `0ed06c4ffc^`). Earlier
   cluster record: `docs/qwen-fixes-2026-10/cluster-review-354232bbf.md`; the writer-open and
   refused-write halves: `docs/qwen-fixes-2026-10/cluster-new-p14-171.md`.
6. **Sibling commands.** No command file changed, so no sibling command's behaviour is affected by
   this lane.

## Other findings

- `ControlSuccessPathsTest` fails three cases on this machine at HEAD, before any change of mine
  (`logs/test-02.log`): `controller.template_save` ("could not write the template file ... under
  /home/kruzzzzy/Documents/Zene Studio/presets/controller-templates/"),
  `failedBuiltInDocumentKeepsCurrentSession` and `failedBuiltInDocumentSaveKeepsCurrentSession`
  (`QDir().mkpath(...)` returns FALSE). These are environment failures in this sandbox, not caused
  by this finding; the export-related cases in that binary pass (`logs/test-05-export-cases.log`).
- The `bytes <= 0` guard at `ControlCommandsProjectLifecycle.cpp:473` cannot be reached through
  this exporter: `Written` requires the SMF header chunk and the conductor chunk to have been
  written, so a `Written` export is never empty. It is defence in depth, and the new case exercises
  the empty-file outcome through the real path (`Incomplete`).
