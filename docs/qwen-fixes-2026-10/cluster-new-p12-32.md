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
no-clobber temp creation", `4c384371cb` "the MIDI export owns its temporary file by creating it");
its record is `docs/qwen-fixes-2026-10/cluster-review-354232bbf.md`. The pre-fix handler is
visible in the parent commit (`git show 0ed06c4ffc^:src/core/ControlCommandsProjectLifecycle.cpp`):

```cpp
Engine::getSong()->exportProjectMidi(temp);
const QFileInfo written(temp);
if (!written.exists()) { return refused(...); }
const qint64 bytes = static_cast<qint64>(written.size());
```

That is exactly the existence-only test the finding describes; nothing in the current tree does it.

## Round 2: the round-1 test was sent back, and what replaced it

Round 1 added `anEmptyTemporaryFileIsNeverInstalled`, which forced an empty temporary file with
`RLIMIT_FSIZE = 0` (POSIX only) and therefore carried
`QSKIP("refusing a write needs a POSIX file size limit (RLIMIT_FSIZE)")` in its `#else` branch.
The external check (`kads_submit_extra.py`, weakening rule) flags any added `QSKIP(...)` line in a
test file, and that is what bounced the round:

```
WEAKENING tests/src/core/MidiExportTest.cpp: added a skip/expected-failure:
QSKIP("refusing a write needs a POSIX file size limit (RLIMIT_FSIZE)");.
```

That test is gone. Its replacement, `anEmptyFileAtTheTemporaryPathIsNotAnExport`
(`tests/src/core/MidiExportTest.cpp:564-608`), produces the same finding-visible situation with no
platform guard and no skip: an empty file is put at the temporary path through the product's own
seam `control::setControlExportMidiTempPathHook`, exactly where the exporter claims the path. The
exporter's exclusive create then fails (`NotCreated`), and the command must refuse, leave the file
exactly as it was, and keep the previous export byte for byte. With the old existence-only handler
the empty file was read as this call's output, installed over the previous export and reported as
success.

The only `QSKIP` left in the file is the pre-existing one in `aRefusedWriteIsAFailedExportNotASuccess`
(`tests/src/core/MidiExportTest.cpp:560`, present in the base commit); the net diff between the base
and this branch adds no skip and removes no assertion.

## Evidence (file:line, current tree)

- `src/core/ControlCommandsProjectLifecycle.cpp:455`: the export goes to a unique sibling path.
- `src/core/ControlCommandsProjectLifecycle.cpp:464-472`: the handler asks the export what it did
  and refuses any outcome other than `Written`; only a file this call created and left partial
  (`Incomplete`) is removed, so a path that was taken is never touched.
- `src/core/ControlCommandsProjectLifecycle.cpp:473-479`: a zero-byte output is refused and removed.
- `src/core/ControlCommandsProjectLifecycle.cpp:480-493`: the atomic replacement runs only after
  both guards, and `success` is returned only then.
- `plugins/MidiExport/MidiExport.cpp:83-86`: the output is created `WriteOnly | NewOnly`; a failed
  open returns `NotCreated`, so nothing at the path is claimed.
- `plugins/MidiExport/MidiExport.cpp:281-286`: `writeOk` covers `chunkOk`, the stream status and the
  pre-close file error; the verdict comes from `exportOutcomeAfterClose(f, writeOk)` after the close,
  so a flush or close error is `Incomplete`.
- `src/core/Song.cpp:3064-3077`: `exportProjectMidi` returns the filter's outcome; a filter that
  cannot be instantiated returns `NotCreated`.
- `src/core/Song.cpp:3086-3094`: `exportOutcomeAfterClose` returns `Incomplete` for a failed close
  and `Written` only when `writeOk` holds.
- `src/gui/MainWindow.cpp:1943-1944`: File > Export MIDI dispatches `project.export_midi` - the
  user path reaches the fixed handler.

Existing regression cases that guard the same contract, all passing below:
`aCollidingTemporaryPathKeepsTheUserFileAndThePreviousExport`,
`aFailedCloseLeavesThePreviousExportInPlace`, `aRefusedWriteIsAFailedExportNotASuccess`,
`anUncreatableDestinationIsNotReportedAsWritten` (`tests/src/core/MidiExportTest.cpp`), and
`exportMidiDoesNotReportAStaleFileAsAFreshExport`,
`exportMidiLeavesAUserFileWithTheOldTemporaryNameAlone`, `replacingAnExportIsAtomic`
(`tests/src/core/ControlSuccessPathsTest.cpp`).

## Proving the tests catch the pre-fix handler (no product change committed)

`logs/bug-reintroduced.patch` is a temporary reintroduction of the pre-fix handler (existence-only
check, outcome and empty-file guards removed; the exporter is untouched). It was applied with
`git apply` and restored with `git apply -R`; it is not committed.

- RED: `git apply logs/bug-reintroduced.patch`, rebuild, `ctest -R '^MidiExportTest$'` EXIT **8**,
  4 failures (`logs/test-02-red.log`):
  `aCollidingTemporaryPathKeepsTheUserFileAndThePreviousExport` (`MidiExportTest.cpp:455`),
  `aFailedCloseLeavesThePreviousExportInPlace` (`:496`),
  `aRefusedWriteIsAFailedExportNotASuccess` (`:551`) and
  `anEmptyFileAtTheTemporaryPathIsNotAnExport` (`:600`, "the export reported success for an empty
  file at its temporary path").
- GREEN: `git apply -R logs/bug-reintroduced.patch`, rebuild, `ctest -R '^MidiExportTest$'` EXIT
  **0** (`logs/test-03-green.log`); the binary reports `Totals: 15 passed, 0 failed`
  (`logs/test-04-green-binary.log`).

## Test matrix

- Normal path: the export writes a valid SMF, parsed back by the suite's own reader
  (`tempoMapChangesAreWrittenToTheConductorTrack`, `instrumentTracksCarry...`, `aDenseTrackIsWrittenWhole`).
- Failure: empty file at the temporary path (new, PORTABLE); a colliding non-empty file; a failed
  close (portable seam); a refused write (POSIX, pre-existing); an uncreatable destination.
- Exhaustion: the kernel refuses the writes (`RLIMIT_FSIZE`, pre-existing case) - a refused write,
  not a memory-exhaustion path.
- Reconfiguration: none involved; the temporary-path seam is the only injection point.
- Audio thread: the command runs on the caller's thread, no audio-path code touched.
- Supported platforms: the new case uses `QFile`/`QFileInfo`/the product seam only, so it builds and
  runs on every supported platform; the POSIX-only case is the pre-existing one.

## Commands run (exit codes copied from the logs)

All from the worktree unless noted; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-32.r2/logs/`.

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `git apply --check logs/bug-reintroduced.patch` | 0 | (same shell as #2) |
| 2 | `cmake --build build --target MidiExportTest -j4` | 0 | `build-01.log` |
| 3 | `./MidiExportTest anEmptyFileAtTheTemporaryPathIsNotAnExport` (from `build/tests`) | 0 | `test-01-new-test-green.log` |
| 4 | `git apply logs/bug-reintroduced.patch` (pre-fix handler) and rebuild | 0 / 0 | `build-02-red.log` |
| 5 | `ctest -R '^MidiExportTest$' --output-on-failure` (from `build/tests`, RED) | 8 | `test-02-red.log` |
| 6 | `git apply -R logs/bug-reintroduced.patch` and rebuild | 0 / 0 | `build-03-green.log` |
| 7 | `ctest -R '^MidiExportTest$' --output-on-failure` (GREEN) | 0 | `test-03-green.log` |
| 8 | `./MidiExportTest` (from `build/tests`) | 0 | `test-04-green-binary.log` - `Totals: 15 passed, 0 failed` |
| 9 | `./ControlSuccessPathsTest exportMidiDoesNotReportAStaleFileAsAFreshExport exportMidiLeavesAUserFileWithTheOldTemporaryNameAlone replacingAnExportIsAtomic` (from `build/tests`) | 0 | `test-05-export-cases.log` - 5 passed |
| 10 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-feature-check-01.log` - all eight rows PASS |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/kads_submit_extra.py --base 3436a808b6 --worktree <worktree>` | 0 | `kads-extra-01.log` - "weakening, registration and ratchet checks pass" |
| 12 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-32` | 0 | `submit-check-01.log` - no FAIL |

`git status --porcelain` before the commit showed only `tests/src/core/MidiExportTest.cpp`; the
product file is byte-identical to HEAD (`git diff --stat -- src/core/ControlCommandsProjectLifecycle.cpp`
empty). The temporary patch lives in the run's log folder, not in git.

## Files committed

- `tests/src/core/MidiExportTest.cpp` - the portable `anEmptyFileAtTheTemporaryPathIsNotAnExport`
  case (replacing the round-1 RLIMIT case, whose `#else` branch was a `QSKIP`).
- `docs/qwen-fixes-2026-10/cluster-new-p12-32.md` - this report.

No product file changed, no new control command, no header changed. The test file is already
registered (`tests/fork-sources.txt`, `tests/all-sources.txt`) and a member of the existing
`MidiExportTest` target; the `fork-sources`, `all-sources-reproduce` and `check-namespace` gates PASS.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** With
   `logs/bug-reintroduced.patch` applied (the pre-fix existence-only handler), `ctest -R
   '^MidiExportTest$'` EXIT **8** and `anEmptyFileAtTheTemporaryPathIsNotAnExport` fails at
   `MidiExportTest.cpp:600` (`test-02-red.log`). Restored, the same command EXIT **0**
   (`test-03-green.log`), binary 15/15 (`test-04-green-binary.log`).
2. **Deterministic.** The empty file is written by the product's own seam
   `setControlExportMidiTempPathHook` immediately before the export claims the path; the exporter's
   exclusive create then fails deterministically. No clock, sleeps, threads or filesystem tricks,
   and no platform branch.
3. **Fix at the cause and complete.** No product code was changed; the verdict rests on the existing
   implementation. Callers of `exportProjectMidi`: the command handler
   (`ControlCommandsProjectLifecycle.cpp:464`) and the tests; File > Export MIDI reaches that same
   handler (`MainWindow.cpp:1943`). `tryExport` has one implementation (`MidiExport.cpp:74`). The
   sibling `interchange.smf_export` (`ControlCommandsInterchange.cpp:197`) does not use this
   temporary-file pattern: it writes the target through `interchange::writeConductorTrack`, refuses
   an existing file unless `overwrite` is true, and refuses on the writer's own error, so it has no
   existence-guess to fix. `project.save_as_template` snapshots and restores its files instead of
   inferring success from existence.
4. **No collateral damage.** The change is a test only: no saved-data or project format touched, no
   new limit or check in product code, no behaviour outside the finding changed. The new case leaves
   no process-wide setting behind (it only sets and clears the product's test seam, as the existing
   collision case does).
5. **ALREADY-FIXED evidence.** `ControlCommandsProjectLifecycle.cpp:464-479` (outcome and
   emptiness guards) and `:480-493` (atomic install only after them);
   `plugins/MidiExport/MidiExport.cpp:83-86` and `:281-286` (exclusive creation and a post-close
   verdict); `src/core/Song.cpp:3064-3077` and `:3086-3094` (the outcome the handler reads). The
   pre-fix code is in the parent commit of `0ed06c4ffc`, quoted above. Earlier cluster record:
   `docs/qwen-fixes-2026-10/cluster-review-354232bbf.md`; the writer-open and refused-write halves:
   `docs/qwen-fixes-2026-10/cluster-new-p14-171.md`.
6. **Sibling commands.** No command file changed, so no sibling command's behaviour is affected.
7. **Round-1 send-back.** The flagged line was the `QSKIP` in the removed POSIX-only test; the net
   diff now adds no `QSKIP`/`QEXPECT_FAIL` and removes no assertion, and
   `kads_submit_extra.py --base 3436a808b6` returns 0 (`kads-extra-01.log`).

## Other findings

- `ControlSuccessPathsTest` fails three cases on this machine at HEAD, before any change of mine
  (observed in round 1, `new-p12-32.r1/logs/test-02.log`): `controller.template_save`, and
  `failedBuiltInDocumentKeepsCurrentSession` / `failedBuiltInDocumentSaveKeepsCurrentSession`
  (`QDir().mkpath()` under `$HOME/Documents/Zene Studio` returns FALSE). Environment, not this
  finding; the export-related cases in that binary pass (`test-05-export-cases.log`).
- The `bytes <= 0` guard at `ControlCommandsProjectLifecycle.cpp:473` cannot be reached through
  this exporter: `Written` requires the SMF header chunk and the conductor chunk to have been
  written, so a `Written` export is never empty. It is defence in depth; the reachable empty-file
  situation (a foreign empty file at the temporary path) is what the new case drives.
