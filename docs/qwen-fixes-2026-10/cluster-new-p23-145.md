FIXED

# Cluster new-p23-145 — `rendertracks` must provide an output directory, like `exportstems`

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-145`,
branch `bugs/qwen-new-p23-145`. Every log named below is
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-145.r1/logs/<name>` and was written in this
session. Builds ran from the worktree root, tests from `build/tests`, with `QT_QPA_PLATFORM=offscreen`.

## Verdict: the finding is real

`main()` gave `renderOut` the project's own path when no `-o` was parsed
(`src/core/main.cpp:922`, `renderOut = fileToLoad;`). Only two actions then demanded a destination:
`master` (`src/core/main.cpp:1346-1349`) and `exportstems` (`src/core/main.cpp:1387-1397`).
`rendertracks` had none, so the renderer received the **project file** as its output *directory*.
Its own `--help` admitted the hole: `For "rendertracks", this might be required`.

Reproduced on the unmodified build before any edit (log `001-repro-rendertracks-no-o.log`):

```
$ ./build/zene --allowroot --config <cfg> rendertracks <tmp>/proj/song.mmp
EXIT=139
stderr: Could not open file <tmp>/proj/song.mmp/3_Standard-Preset.wav for writing.
        Please make sure you have write permission to the file and the directory containing the file ...
```

`139` is `SIGSEGV` after the write error: not merely a confusing message, a crash.

## The fix

`src/core/main.cpp:1351-1359` — one refusal, next to `master`'s and for the same reason, before
`ConfigManager`/`crashreporter`/`safestart` are reached:

```cpp
if( renderTracks && !outputGiven )
{
    return usageError( "No output directory specified for rendertracks (use -o)" );
}
```

`src/core/main.cpp:274-276` — the `-o` help text now says `(required)` for `rendertracks`, like
`exportstems`, and the `might be required` line is gone. `render` is unchanged: without `-o` it
still renders beside the project (proved below, log `034`).

Refusal with the fix (log `023-usageerror-on-a-console.log`; the switch is only there because this
sandbox's stderr is not a console, see "Other findings"):

```
$ zene rendertracks tests/emptyproject.mmp      -> EXIT=1
stderr: No output directory specified for rendertracks (use -o).
        Try "./build/zene --help" for more information.
```

## Callers and siblings checked

- `rendertracks` callers in the tree: `tools/mmpz-git/mmpz_git.py:1389` (`-o out_dir` always) and
  `tools/mmpz-git/render-recipe.sh:57` (`--tracks DIR` always sets `-o`). No caller relied on the
  implicit destination. No control command spawns `rendertracks`
  (`ControlCommandsRenderStems.cpp:177` spawns `exportstems`), so no command, snapshot or canary moved.
- `exportstems` keeps its own message and `QDir().mkpath()` (unchanged); `master` keeps its refusal
  (unchanged); `render` keeps `-o` optional (unchanged, log `034`).
- GUI path: `ExportProjectDialog` drives `RenderManager::renderTracks()` in-process, never this CLI
  action, so nothing under `src/gui` changed and no screenshot applies.

## Test matrix

| Path | Covered by | Evidence |
|---|---|---|
| Failure: `rendertracks` without `-o` | `MainCliStartupTest::missingTrackOutputIsRejectedBeforeSessionStartup` | RED `028` exit 1, GREEN `031` exit 0 |
| Refusal is before project load and before session markers | same test (`"Loading project..."` absent, `zene-session-open.marker` / `zene-safe-start.marker` absent) | `031` |
| Nothing written beside the project | same test (directory listing unchanged across the run) | `031` |
| Normal path: `-o <dir>` still renders every track | `MainCliStartupTest::trackRenderWritesIntoTheGivenDirectory` | `020`, `032` |
| Siblings unchanged: `exportstems` missing/uncreatable `-o` | existing `missingStemOutputIsRejectedBeforeSessionStartup`, `uncreatableStemOutputIsRejectedBeforeSessionStartup` | `032` |
| `render` without `-o` still allowed | manual, log `034` (writes `song.wav` beside the project, EXIT=0) | `034` |
| Reconfiguration: `-o` given twice / repeated runs / `--rendertracks` alias | pure argument parsing, stateless; both spellings set the same flag (`main.cpp:564`, `main.cpp:910`); last `-o` wins, unchanged | code |
| Exhaustion: full disk, unwritable destination | not reachable from this refusal — it returns before a project loads and before any file opens; `-o`-given runs keep the old behaviour | code, `034` |
| Audio thread | change is in `main()`'s argument validation, before `Engine::init()`; no audio-path file touched | diff |
| Platforms | test uses `QProcess`, `QTemporaryDir`, `QDir` only; fixture via compiled-in `ZENE_SOURCE_DIR`; no absolute-path or POSIX-only assumption, and no entry name is hardcoded (case-insensitive filesystems safe) | test source |

## Commands and exit codes

| Log | Command | Exit |
|---|---|---:|
| `001-repro-rendertracks-no-o.log` | `HOME=… ./build/zene --allowroot --config <cfg> rendertracks <proj>` (unmodified build) | 139 |
| `002-build-test-red.log` | `cmake --build build --target MainCliStartupTest -j4` (test added, product unfixed) | 0 |
| `003-test-red.log` | `cd build/tests && ctest -R '^MainCliStartupTest$' --output-on-failure` | 8 (new test FAILED) |
| `024-build-final-test.log` | `cmake --build build --target MainCliStartupTest -j4` (final test, fix in tree) | 0 |
| `025-test-green-slot-message.log` | `./MainCliStartupTest missingTrackOutputIsRejectedBeforeSessionStartup` | 0 |
| `026-step4b-reverse-apply-final.log` | `git diff -- src/core/main.cpp > logs/fix.patch`; `git apply -R logs/fix.patch` | 0, 0 |
| `027-build-without-fix-final.log` | `cmake --build build --target MainCliStartupTest -j4` | 0 |
| `028-test-red-slot-final.log` | `./MainCliStartupTest missingTrackOutputIsRejectedBeforeSessionStartup` | **1** (RED) |
| `029-step4b-apply-final.log` | `git apply logs/fix.patch` | 0 |
| `030-build-with-fix-final.log` | `cmake --build build --target MainCliStartupTest -j4` | 0 |
| `031-test-green-slot-final.log` | `./MainCliStartupTest missingTrackOutputIsRejectedBeforeSessionStartup` | **0** (GREEN) |
| `032-test-family-final.log` | `cd build/tests && ctest -R '^MainCliStartupTest$' --output-on-failure` | 8 — 8 passed, 1 failed: the pre-existing `failedControlSocketStartupClearsBothSessionMarkers`, see "Other findings" |
| `013-test-headtest.log` | same ctest with **HEAD's** test file (`git show HEAD:… > …`, no additions of mine) | 8 — the same single pre-existing failure |
| `021-feature-check.log` | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 — every row PASS |

`feature_check.py` table (from `021-feature-check.log`, base `34b5e30a2`): fork-sources PASS,
all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS,
doc-figures PASS, complexity PASS (no new item in my files), file-length PASS (no new item in my
files), `RESULT: PASS`.

Registration: `tests/src/core/MainCliStartupTest.cpp` was already in `tests/fork-sources.txt:3691`;
the changed inherited file `src/core/main.cpp` got a new reason line in
`tests/upstream-modifications.txt` in the same commit.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: log `028`, `./MainCliStartupTest missingTrackOutputIsRejectedBeforeSessionStartup` exit
  **1**, failing at `!standardOutput.contains("Loading project...")`. Restored: log `031`, exit **0**.
  Patch write/reverse/apply exits: `026` (0, 0) and `029` (0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It spawns the shipped CLI
  twice and reads its exit status, stdout, stderr and the directory listing. No timers, no threads,
  no retries. Two seams are injected, both environment only: a private `HOME`/`XDG_CONFIG_HOME`
  (`cliEnvironment`) and `QT_ASSUME_STDERR_HAS_CONSOLE=1` so the refusal sentence is readable.
- **The fix is at the cause and complete: every caller and sibling checked and consistent.**
  Callers: `tools/mmpz-git/mmpz_git.py:1389` and `tools/mmpz-git/render-recipe.sh:57` both pass `-o`.
  Siblings: `exportstems` refusal (`main.cpp:1387-1397`), `master` refusal (`main.cpp:1346-1349`) and
  the optional `-o` of `render` are untouched; `render` without `-o` still renders (log `034`, EXIT=0),
  `exportstems -o` and `rendertracks -o` still render (log `034`, EXIT=0 each). `--help` matches.
- **No collateral damage.** Old projects are untouched: nothing was added to the project format, and
  no save/load path changed. The new check can only reject a `rendertracks` run without `-o` — the
  case that previously crashed; every caller that passes `-o` is unaffected (log `034`). The other
  in-tree callers already pass `-o`; no limit was added that a legitimate caller could exceed.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; this is a fix, with the pre-fix crash in log `001`.

## Other findings

- `MainCliStartupTest::failedControlSocketStartupClearsBothSessionMarkers` fails in this sandbox with
  `QLocalServer::listen: Unknown error 25`, whether it runs inside ctest (`003`, `011`, `032`) or
  alone (`./MainCliStartupTest failedControlSocketStartupClearsBothSessionMarkers`), and it fails the
  same way when the test file is HEAD's, without a line of mine (`012`, `013`). It is not caused by
  this change and was not touched. A standalone Qt 6.12 program listens on the same shape of name in
  the same directory (`033-qlocalserver-probe.log`), so the cause is inside that test process, not
  the socket API; I did not chase it because it is outside this cluster and repairing or weakening a
  foreign test is forbidden here. It needs its own cluster.
- Qt drops `qCritical()` output when it believes stderr is not a console, so *every* CLI refusal of
  this binary — including the long-standing `master` and `exportstems` ones — prints nothing under
  ctest or a redirect in this sandbox (`022-usageerror-silent-in-this-environment.log`: `master`,
  `exportstems` and `rendertracks` all exit 1 with 0 bytes on stdout and stderr; a bare Qt program
  behaves the same). With `QT_ASSUME_STDERR_HAS_CONSOLE=1` the sentence appears (`023`). The tests
  assert the exit status and side effects, and the sentence with that switch set; the CLI's output
  channel itself was left alone.
- `-o ""` (an explicitly empty path) still falls through to the GUI branch for every action, because
  `renderOut.isEmpty()` is the render switch. Pre-existing for `render` and `master` too; out of scope
  here, and changing it would alter three actions at once.
- `rendertracks -o <missing dir>` does not create the directory (`exportstems` does, `main.cpp:1393`).
  Not part of this finding; behaviour left exactly as it was.

## Files committed

- `src/core/main.cpp` — the refusal and the `--help` wording.
- `tests/src/core/MainCliStartupTest.cpp` — `missingTrackOutputIsRejectedBeforeSessionStartup` (the
  regression), `trackRenderWritesIntoTheGivenDirectory` (the normal path), and the `copyFile` /
  `entriesIn` / `projectFixturePath` helpers plus the optional console-message switch in `runCli`.
- `tests/upstream-modifications.txt` — the ledger line for `src/core/main.cpp`.
- `docs/qwen-fixes-2026-10/cluster-new-p23-145.md` — this report.
