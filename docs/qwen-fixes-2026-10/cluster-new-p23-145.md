FIXED

# Cluster new-p23-145 — `rendertracks` without `-o`: a clear refusal, visible on redirected stderr

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-145`,
branch `bugs/qwen-new-p23-145`. Round-1 logs are under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-145.r1/logs`, round-2 logs under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-145.r2/logs`; every log named below was
written in that round of this session. Builds ran from the worktree root, tests from `build/tests`.

## What round 1 got wrong, and what is in the tree now

Round 1 refused the missing output directory, but routed the sentence through `usageError()`
(`src/core/main.cpp:340`), which prints with `qCritical()`. Qt 6.12 drops that output whenever it
does not believe stderr is a console, so the refusal exited 1 with **zero bytes on both streams**
when stderr was redirected — a refusal a script cannot read. The review was right.

The QA correction is commit `fa7e2d1918` ("qa-fix(new-p23-145): make missing output error visible"),
already on this branch. It does three things, all verified below:

1. `src/core/main.cpp:1356-1359` — the refusal writes directly to stderr:
   `fprintf( stderr, "No output directory specified for rendertracks (use -o).\n" ); return EXIT_FAILURE;`
2. `tests/src/core/MainCliStartupTest.cpp:296-301` — the regression runs the command a **second**
   time with the plain environment (`cliEnvironment(..., forceConsoleMessages=false)` also *removes*
   `QT_ASSUME_STDERR_HAS_CONSOLE`, `MainCliStartupTest.cpp:76`) and asserts that the sentence is on
   the redirected stderr.
3. `tests/CMakeLists.txt:2407-2408` — `MainCliRenderTracksTest`, a focused ctest target that runs
   only the two rendertracks cases, so the regression is not hidden behind the pre-existing
   `QLocalServer` failure in the wide `MainCliStartupTest` binary (see "Other findings").

This round changes no product behaviour: I verified the correction, re-proved red/green against the
committed product change, corrected the stale test doc comment (`MainCliStartupTest.cpp:266-270`,
which still described the pre-correction channel), and rewrote this report.

## The finding is real (round-1 evidence, unchanged)

`main()` gave `renderOut` the project's own path when no `-o` was parsed (`src/core/main.cpp:922`,
`renderOut = fileToLoad;`). Only `master` (`main.cpp:1346-1349`) and `exportstems`
(`main.cpp:1387-1397`) demanded a destination. So `rendertracks` handed the **project file** to the
renderer as its output *directory*. On the unmodified build (round-1 log
`001-repro-rendertracks-no-o.log`):

```
$ ./build/zene --allowroot --config <cfg> rendertracks <tmp>/proj/song.mmp
EXIT=139
stderr: Could not open file <tmp>/proj/song.mmp/3_Standard-Preset.wav for writing.
        Please make sure you have write permission to the file and the directory containing the file ...
```

`139` is `SIGSEGV` after the write error. With the fix in place, the same class of invocation ends in
a readable refusal (round-2 log `016-repro-after-refusal.err`, and review log
`004-repro-redirected.err`, byte-identical):

```
$ env -u QT_ASSUME_STDERR_HAS_CONSOLE ./build/zene --allowroot rendertracks tests/emptyproject.mmp
EXIT=1   stdout=0B   stderr=57B
No output directory specified for rendertracks (use -o).
```

The check sits before `ConfigManager`, `crashreporter::install` and `safestart::install`, so nothing
is loaded, no session marker is armed and nothing is written beside the project (asserted in the
regression, round-2 log `020`).

`src/core/main.cpp:274-276` — the `-o` help text now says `(required)` for `rendertracks`, like
`exportstems`, and the old `For "rendertracks", this might be required` line is gone.

## Red/green against the committed product change

`fix.patch` is `git diff 34b5e30a24..HEAD -- src/core/main.cpp` (34 lines) and holds the whole
product change for this cluster; the tree was clean when it was taken.

| Log | Command | Exit |
|---|---|---:|
| `010-reverse-apply.log` | `git diff 34b5e30a24..HEAD -- src/core/main.cpp > logs/fix.patch`; `git apply -R logs/fix.patch` | 0, 0 |
| `011-build-without-fix.log` | `cmake --build build --target MainCliStartupTest -j4` | 0 |
| `012-ctest-focused-red.log` | `cd build/tests && ctest -R '^MainCliRenderTracksTest$' --output-on-failure` | **8** (RED) |
| `013-reapply-fix.log` | `git apply logs/fix.patch` (then `git status --porcelain` empty) | 0 |
| `014-build-with-fix.log` | `cmake --build build --target MainCliStartupTest -j4` | 0 |
| `015-ctest-focused-green.log` | `cd build/tests && ctest -R '^MainCliRenderTracksTest$' --output-on-failure` | **0** (GREEN) |
| `019-build-final.log` | `cmake --build build --target MainCliStartupTest -j4` (after the comment fix, so the binary matches the source) | 0 |
| `020-ctest-focused-final.log` | `cd build/tests && ctest -R '^MainCliRenderTracksTest$' --output-on-failure` | **0** (`100% tests passed out of 1`) |
| `021-ctest-family-final.log` | `cd build/tests && ctest -R '^MainCliStartupTest$' --output-on-failure` | 8 — `Totals: 8 passed, 1 failed`; the single failure is the pre-existing control-socket slot (see "Other findings") |

RED, verbatim from `012-ctest-focused-red.log`:

```
FAIL!  : MainCliStartupTest::missingTrackOutputIsRejectedBeforeSessionStartup()
         '!missingOutput.standardOutput.contains("Loading project...")' returned FALSE.
         (the missing-output refusal ran after project loading)
Totals: 3 passed, 1 failed, 0 skipped, 0 blacklisted, 2536ms
```

Both invocations of the refusal — the console one and the redirected one — are green with the fix
(`020`), and the redirected one was the failing path before the correction.

## Test matrix

| Path | Covered by | Evidence |
|---|---|---|
| Failure: `rendertracks` without `-o` | `MainCliStartupTest::missingTrackOutputIsRejectedBeforeSessionStartup` | RED `012`, GREEN `020` |
| Refusal visible on **redirected** stderr, `QT_ASSUME_STDERR_HAS_CONSOLE` unset | same test, second `runCli` (`MainCliStartupTest.cpp:296-301`), plus the raw CLI in `004`/`016`/`022` | 57 bytes, exact sentence |
| Refusal before project load and before session markers | same test (`"Loading project..."` absent, both markers absent) | `020` |
| Nothing written beside the project | same test (directory listing identical across the run) | `020` |
| Normal path: `-o <dir>` still renders every track | `MainCliStartupTest::trackRenderWritesIntoTheGivenDirectory` | `020`, `002` |
| Siblings unchanged: `exportstems` missing/uncreatable `-o` | existing two `…StemOutput…` cases in the same binary | `021` (pass) |
| `render` without `-o` still allowed | round-1 manual run, log `r1/034-collateral-siblings.log` (writes `song.wav` beside the project, EXIT=0); product code unchanged since | `r1/034` |
| Reconfiguration: `-o` twice, repeated runs, `--rendertracks` alias | stateless argument parsing; both spellings set `renderTracks` (`main.cpp:564`, `main.cpp:910`); last `-o` wins, unchanged | code |
| Exhaustion: full disk / unwritable destination | not reachable from this refusal: it returns before a project loads and before any file opens; `-o` runs keep the old behaviour | code, `r1/034` |
| Audio thread | the change is three lines in `main()`'s argument validation, before `Engine::init()`; no audio-path file is touched | diff |
| Platforms | the test uses `QProcess`, `QTemporaryDir`, `QDir` only; fixture path from the compiled-in `ZENE_SOURCE_DIR`; no POSIX-only absolute-path assumption; no hardcoded entry names (case-insensitive filesystems safe) | test source |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted (`git apply -R` of the committed product diff): `012` exit **8**, failing in
  `missingTrackOutputIsRejectedBeforeSessionStartup` on
  `!standardOutput.contains("Loading project...")`. Restored: `015` exit **0**, re-confirmed after
  the comment fix in `020` exit **0**. Reversal/re-apply exits: `010` (0, 0), `013` (0, tree clean).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It spawns the shipped CLI
  twice and reads exit status, stdout, stderr and a directory listing. No timers, threads or retries.
  Injected seams, environment only: a private `HOME`/`XDG_CONFIG_HOME`, `QT_ASSUME_STDERR_HAS_CONSOLE`
  present in the first invocation and explicitly removed in the second (`MainCliStartupTest.cpp:76`).
- **The fix is at the cause and complete: every caller and sibling checked and consistent.** The
  missing `-o` is refused at the one place `outputGiven` is known and before anything has a side
  effect; the sentence goes to `stderr` with `fprintf`, so it no longer depends on Qt's log routing
  (`022`: 57 bytes redirected, versus 0 bytes for `usageError`-based refusals). Callers:
  `tools/mmpz-git/mmpz_git.py:1389` and `tools/mmpz-git/render-recipe.sh:57` always pass `-o`; no
  control command spawns `rendertracks` (`ControlCommandsRenderStems.cpp:177` spawns `exportstems`),
  so no command, snapshot or canary moved. `exportstems` and `master` keep their refusals, `render`
  keeps `-o` optional, and `--help` (`main.cpp:274-276`) matches.
- **No collateral damage.** No project format, save or load path changed; the new check can only
  reject `rendertracks` without `-o`, the invocation that previously crashed. `render` without `-o`
  still renders (`r1/034`, EXIT=0); `exportstems -o` and `rendertracks -o` still render (`r1/034`,
  EXIT=0 each; `trackRenderWritesIntoTheGivenDirectory` green in `020`). No limit was added that a
  legitimate caller could exceed.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; this is a fix, with the pre-fix crash in `r1/001`.
- **Review point “the diagnostic was silent with redirected stderr”:** proven fixed by the raw
  invocation with `env -u QT_ASSUME_STDERR_HAS_CONSOLE` (`004`, `016`, `022` — 0 bytes on stdout, the
  57-byte sentence on stderr) and by the second `runCli` in the regression (`020`).
- **Review point “the family exits 8 on the QLocalServer failure”:** unchanged and pre-existing; it
  fails identically with HEAD's unmodified test file (`r1/012`, `r1/013`, measured before the
  correction) and in isolation. The focused target `MainCliRenderTracksTest` exists so this cluster's
  evidence does not depend on it; the wide binary shows the same 1 failure before (`003`) and after
  (`021`) the correction.
- **Review point “the report describes the diagnostic before the correction”:** this report now
  describes the corrected channel and marks the round-1 channel as the defect.
- **Review point “the fixer log directory was read-only”:** round-2 logs went to
  `.../new-p23-145.r2/logs` as directed; nothing was written under `build/` this round.

## Other findings

- `MainCliStartupTest::failedControlSocketStartupClearsBothSessionMarkers` still fails in this
  sandbox (`QLocalServer::listen: Unknown error 25`) inside the wide binary (`003`, `021`) and alone;
  it is independent of this cluster and untouched. Cause not determined: a standalone Qt 6.12
  program listens on the same shape of name in the same directory (round-1 log `033`), so the
  failure is inside that test process, not the socket API.
- Every **other** CLI refusal is still invisible when stderr is redirected, because `usageError()`
  (`src/core/main.cpp:340`) prints through `qCritical()`: measured this round in
  `022-redirected-stderr-siblings.log` — `exportstems` without `-o`, `master` without `-o` and an
  invalid option each exit 1 with 0 bytes on stdout **and** stderr. That is a wider defect of its own
  (same class as the one this cluster had), deliberately not widened into here: this cluster's
  refusal is the one the review named, and changing `usageError` would alter every CLI refusal's
  channel at once. It needs its own cluster. Note the `rendertracks` sentence therefore carries no
  `Try "… --help"` trailer, unlike the `usageError` refusals.
- `-o ""` (an explicitly empty path) still falls through to the GUI branch for every action, because
  `renderOut.isEmpty()` is the render switch. Pre-existing for `render` and `master` too; out of scope.
- `rendertracks -o <missing dir>` does not create the directory (`exportstems` does,
  `main.cpp:1393`). Not part of this finding; behaviour left exactly as it was.

## Files committed (this cluster, both commits)

- `fa7e2d1918` (QA correction): `src/core/main.cpp`, `tests/src/core/MainCliStartupTest.cpp`,
  `tests/CMakeLists.txt`, `tests/upstream-modifications.txt`.
- Round-2 commit: `tests/src/core/MainCliStartupTest.cpp` (doc comment only) and this report.
- From round 1 (`03dd786a94`): `src/core/main.cpp`, `tests/src/core/MainCliStartupTest.cpp`,
  `tests/upstream-modifications.txt`, this report's first version.
