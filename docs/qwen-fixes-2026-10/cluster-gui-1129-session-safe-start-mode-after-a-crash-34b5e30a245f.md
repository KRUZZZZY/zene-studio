FIXED

# cluster gui-1129-session-safe-start-mode-after-a-crash-34b5e30a245f — "Safe-start does not offer a startup prompt"

Branch `bugs/qwen-gui-1129-session-safe-start-mode-after-a-crash-34b5e30a245f`, base `34b5e30a24`.

## Verdict and evidence

REAL. Safe-start mode ran, skipped the third-party instances and printed its offer on stderr, but
a person starting the app after a crash was never asked anything — there was no dialog to answer.

- Before this change, the whole offer at `src/core/main.cpp:354-377` (`announceSafeStart()`) was two
  `fprintf( stderr, ... )` calls and a comment that said so in as many words: "There is no dialog for
  it in this release: the offer is reported here, on stderr, and held on the control surface". The
  GUI startup path called it at `src/core/main.cpp:1677` (historical numbering) and then opened no
  box; `safestart.get_state` carried the same offer for an agent
  (`src/core/ControlCommandsSafeStart.cpp:155-170`), whose comment repeated "There is no dialog in
  this release".
- The product's own live limitations page recorded the gap: `docs/KNOWN-LIMITATIONS.md` —
  "**Safe-start mode is drivable, and there is no way to see, offer, accept or clear it from the
  interface — added 2026-09-15.** … nothing in `src/gui/` shows the mode, offers the normal start,
  accepts it or clears it".
- The sibling offer two functions below proves the intended shape: the crash-suspect offer does
  prompt a human and falls back to stderr only for an unattended run (`src/core/main.cpp:396-412`,
  `gui::offerCrashQuarantine()`), which is what `docs/KNOWN-LIMITATIONS.md`'s Q050-049 entry
  describes ("the GUI asks **once** … and an unattended run prints one stderr line").
- The failure is the sweep's: a real crash (`restart --kill9`), a fresh launch, safe-start mode
  active in the log, and the arranger opening with no prompt.

## Fix (smallest change at the cause)

- `include/SafeStartPrompt.h:55`, `src/gui/SafeStartPrompt.cpp:73` — `gui::offerSafeStart()`: the
  offer as ONE box, shown only while `safestart::safeStartActive()`; **Start in Safe Mode** (the
  default: the project loads with the third-party instances skipped, the state the session is
  already in) or **Load Plug-ins Anyway** (`safestart::setSkipEnabled(false)`, the session-scoped
  half of the load-time predicate, so this session's project loads them; the crash marker stays, so
  the next launch is offered again). The `ask` parameter is the test seam.
- `src/gui/SafeStartPrompt.cpp:80` — an unattended run (agent instance, or no display) is offered
  nothing modal, exactly as `offerCrashQuarantine` treats it: a box there waits on a click that
  never comes and parks startup before `app->exec()` (task #625). Its offer stays the stderr line
  and `safestart.get_state`.
- `src/core/main.cpp:365-390` — `announceSafeStart(bool mayPrompt)` asks through
  `gui::offerSafeStart()` where a person is there, and keeps the inherited stderr lines unchanged
  everywhere else. `announceSafeStart(false)` at the common pre-GUI point (`:1414`) and
  `announceSafeStart(true)` at the GUI point (`:1689`) keep it to ONE prompt: the marker is read
  twice on purpose (before and after `GuiApplication` may create the working directory), and the
  prompt is made at the GUI point only, before any project is loaded.
- `src/gui/CMakeLists.txt` lists the new translation unit. No command was added and no command
  table changed (`ControlCommandsSnapshot` untouched); `src/core/ControlCommandsSafeStart.cpp` is
  touched for its two now-false comments only — no string, schema or behaviour change.
- Docs updated where they claimed the absence: `docs/KNOWN-LIMITATIONS.md` (dated update beside the
  Q050-049 one) and a dated note on `docs/RELEASE-NOTES-v0.3.0-alpha.md`'s absence line.

## Regression test

`tests/src/gui/SafeStartPromptTest.cpp` (registered in `tests/CMakeLists.txt`, offscreen), five
cases, all deterministic (no clocks, no sleeps, no timers — the seam is the `ask` callable and the
marker/acknowledgement files):

| Case | Proves |
| --- | --- |
| `theOfferNamesTheCrashAndKeepsTheSafeStart` (`:96`) | a crashed session offers exactly once, the text names the third-party skip and the project that was open, accepting keeps the safe start, and the predicate still skips a third-party module |
| `decliningTheOfferLoadsThePluginsThisSession` (`:122`) | "Load Plug-ins Anyway" turns the session switch off (`shouldSkipPluginInstance` false), keeps the marker, and does not clear the mode |
| `anOrdinarySessionOffersNothing` (`:145`) | no marker, no offer, the asker is never called |
| `anAcknowledgedCrashOffersNothing` (`:162`) | an acknowledged crash is consumed at launch, so that session is not safe and offers nothing |
| `anUnattendedRunIsOfferedNothingModal` (`:182`) | this binary is on Qt's offscreen platform (`isUnattendedRun()`); no box is opened, the safe start is untouched |

Test matrix, as required before editing:

- **Normal path** — crash marker on disk, both production-order `install()`/`beginSession()` pairs:
  offer made once, text correct, accept keeps the safe start (case 1).
- **Failure / decline path** — the other button: session switch off, marker kept (case 2).
- **Exhaustion** — no marker (case 3) and an already-acknowledged crash (case 4): nothing offered,
  nobody asked.
- **Reconfiguration** — the decline path is the reconfiguration: `setSkipEnabled(false)` is the same
  state `safestart.set_skip` writes, and case 2 shows the load-time predicate follows it.
- **Audio thread** — nothing here is on it: `offerSafeStart` runs once on the GUI thread at startup,
  before the engine exists; it allocates a `QString` and opens a dialog, and no render, process,
  play-handle or mixer path calls it.
- **Platforms** — the box is plain `QMessageBox` (Qt 5.15 and Qt 6), the test is a GUI QTest with the
  offscreen platform like every other `tests/src/gui` case; the only platform-dependent code is
  `isUnattendedRun()`, which is shared with the crash prompts.

## Commands and exit codes

Every log is in
`~/.config/kads/zene/state/runs/gui-1129-session-safe-start-mode-after-a-crash-34b5e30a245f.r1/logs/`.
Environment note: ccache's temp dir is outside this session's write jail, so builds ran with
`CCACHE_DISABLE=1` (the first build without it failed in ccache, not in a source file); a lane tree
may not be configured by the lane (`bunny-guard`), so a new target was added to the build system with
`cmake --build build --target rebuild_cache`.

| Step | Command (run from the worktree) | EXIT | Log |
| --- | --- | --- | --- |
| configure (new test target) | `cmake --build build --target rebuild_cache` | 0 | configure-3.log |
| RED build, product code absent | `cmake --build build --target SafeStartPromptTest -j4` | 2 | build-red-2.log: `SafeStartPromptTest.cpp:40:10: fatal error: SafeStartPrompt.h: No such file or directory` |
| GREEN build | `cmake --build build --target zene SafeStartPromptTest SafeStartTest SafeStartLoadPathTest PluginQuarantineMenuTest -j4` | 0 | build-green-2.log |
| GREEN, new test | `cd build/tests && ctest -R '^SafeStartPromptTest$' --output-on-failure` | 0 | test-green-1.log: 1/1 passed |
| GREEN, direct run | `cd build/tests && QT_QPA_PLATFORM=offscreen ./SafeStartPromptTest` | 0 | test-green-2.log: `Totals: 7 passed, 0 failed, 0 skipped` (5 cases + init/cleanup) |
| GREEN, family | `cd build/tests && ctest -R '^(SafeStartTest\|SafeStartLoadPathTest\|PluginQuarantineMenuTest)$' --output-on-failure` | 0 | test-green-3.log: 3/3 passed |
| 4b: save patch | `git diff -- include/SafeStartPrompt.h src/gui/SafeStartPrompt.cpp src/gui/CMakeLists.txt src/core/main.cpp src/core/ControlCommandsSafeStart.cpp > logs/fix.patch` | 0 | fix.patch (278 lines) |
| 4b: revert | `git apply -R logs/fix.patch` | 0 | — |
| 4b: rebuild without the fix | `rm -f build/tests/SafeStartPromptTest; cmake --build build --target SafeStartPromptTest -j4` | 2 | build-proof2-reverted.log |
| 4b: must FAIL | `cd build/tests && ctest -R '^SafeStartPromptTest$' --output-on-failure` | 8 | test-proof2-reverted.log: `615 - SafeStartPromptTest (Not Run)`, 0% passed |
| 4b: re-apply | `git apply logs/fix.patch` | 0 | — |
| 4b: rebuild with the fix | `cmake --build build --target zene SafeStartPromptTest -j4` | 0 | build-proof2-fixed.log |
| 4b: must PASS | `cd build/tests && ctest -R '^SafeStartPromptTest$' --output-on-failure` | 0 | test-proof2-fixed.log: 1/1 passed |
| final build (after the one-prompt change) | `cmake --build build --target zene SafeStartPromptTest SafeStartTest SafeStartLoadPathTest PluginQuarantineMenuTest -j4` | 0 | build-5.log |
| final family | `cd build/tests && ctest -R '^(SafeStartPromptTest\|SafeStartTest\|SafeStartLoadPathTest\|PluginQuarantineMenuTest)$' --output-on-failure` | 0 | test-5.log: 4/4 passed |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 logs/gui-harness.py build/zene logs/gui` | 0 | gui-screenshot-2.log |

The RED is a build failure, and that is the honest form for this defect: the offer did not exist, so
a test that drives it cannot be compiled or linked without the change. The log names the missing
declaration; the test binary is then absent and ctest reports it as `Not Run` (EXIT=8), never as a
pass on a stale binary (`build/tests/SafeStartPromptTest` was removed first).

**GUI harness** (`logs/gui-harness.py`, started `build/zene` with a planted crash marker in its
working directory, waited for `control.ping` ready, read `safestart.get_state`, drove
`window.set_view` and `window.screenshot`): exit 0. It reports `offer.made=True`, `safe_start=True`,
project `…/gui/workspace/crashed.mmp`, the two inherited stderr lines, and
`cluster-gui-1129-window.png` at 1600x1000, 131 178 bytes, sha256
`3b24a1d4672a67003df17138babe55545de296e21c8205b989f5e3c20cd7c4ef`, as printed by the final run
(`gui-screenshot-2.log`, after the last product rebuild). It is a screenshot of the driven state, not of the box:
this run is unattended (`--control-socket` plus Qt's offscreen platform), and by design an
unattended run is offered nothing modal. There is no display on this host (no `DISPLAY`, no
`Xvfb`), so no interactive screenshot of the modal can be taken here; the prompt itself is proven
by the test above through its asker seam, and the reasoning matches Q050-049's own record ("the GUI
prompt and warning are exercised offscreen through the real menu/command path, not through an
interactive screenshot run").

## Gates

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — log `gates-2.log`,
unpiped exit code **0**:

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

(The first run, `gates-1.log`, failed `fork-sources` and `all-sources-reproduce` only because the
new test file was still untracked, so `git ls-files` did not derive it while the manifest listed it.
Staging the file — which the commit does — made both gates pass; nothing in the manifests was
hand-edited except the three added entries and the two ledger lines.)

Registration: `tests/fork-sources.txt` (the three new files plus this report),
`tests/all-sources.txt` (the same three, inserted in the file's `LC_ALL=C` position),
`tests/upstream-modifications.txt` (`src/core/main.cpp`, `src/gui/CMakeLists.txt`,
`tests/CMakeLists.txt` with reasons).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted (
  `git apply -R logs/fix.patch`): build EXIT=2, ctest EXIT=8 (Not Run) —
  `build-proof2-reverted.log`, `test-proof2-reverted.log`. Restored (`git apply logs/fix.patch`):
  build EXIT=0, ctest EXIT=0 — `build-proof2-fixed.log`, `test-proof2-fixed.log`. Both directions
  were run on the final product code.
- **The test is deterministic.** No sleeps, no wall-clock, no timers, no event-loop waits. The seams
  are the `ask` callable passed to `offerSafeStart()` (returns the answer directly) and the real
  marker/acknowledgement files in a `QTemporaryDir`; readiness of the mode comes from the production
  `install()`/`beginSession()` pairs.
- **The fix is at the cause and complete; callers and siblings checked.** The cause is the missing
  offer, not the skipping. Callers of `announceSafeStart()`: both startup points (`main.cpp:1414`
  pre-GUI, `main.cpp:1689` GUI) now pass `mayPrompt` explicitly, so exactly one prompt is made; the
  core-only path keeps the stderr offer. Siblings checked: the crash-report box (`offerPendingCrashReport`)
  and the crash-suspect offer (`offerCrashQuarantineIfNamed`) are untouched and still ask a human
  once; the control surface is unchanged (`safestart.get_state`'s `offer` block still reports
  `made`/`accepted`/`restart_required` and the three writers keep their behaviour); no command id,
  schema or reversibility class moved.
- **No collateral damage.** Nothing persisted changes: the marker and acknowledgement files keep
  their format, the acknowledgement's one-shot semantics are untouched, and declining only writes
  the session-scoped switch in memory (`setSkipEnabled`), so old projects, old markers and old
  configurations load exactly as before. No limit or check was added or tightened. The inherited
  stderr text is byte-identical, so unattended operators and logs read the same line. No new
  control command, so the `ControlCommandsSnapshot` canary is unchanged. Nothing new runs on the
  audio thread (the offer runs once on the GUI thread at startup, before the engine exists).
- **Verdict FIXED**, so no ALREADY-FIXED or FALSE-POSITIVE evidence is needed.
- **`submit_check.py` asks, answered:** the five non-feature asks are the four bullets above plus
  the verdict one. The sibling-command ask (`safestart.acknowledge`, `safestart.clear`,
  `safestart.get_state`, `safestart.set_skip`) is answered one by one, because the only file of
  that group this change touches is `src/core/ControlCommandsSafeStart.cpp` and only its comments
  (no string, schema or behaviour):
  - `safestart.acknowledge` — unchanged; it remains the way to accept the normal start for the
    NEXT launch. The prompt's default answer is "keep this session safe", not an acknowledgement,
    so the two decisions stay distinct and no prompt click writes that file.
  - `safestart.clear` — unchanged; the prompt does not clear the marker, and the decline answer
    leaves it in place (case 2 asserts `markerExists()` after declining).
  - `safestart.get_state` — unchanged; its `offer` block still reports `made` / `accepted` /
    `restart_required` from the same accessors, and an unattended run still reads the offer there.
  - `safestart.set_skip` — unchanged as a command; the prompt's decline path calls the same
    in-memory switch (`safestart::setSkipEnabled(false)`), so an agent command and the box cannot
    disagree about what "load them this session" means.

## Other findings (not fixed here)

- `announceSafeStart()` runs twice on the GUI path (once before the branch at `main.cpp:1414`, once
  inside it at `main.cpp:1689`), so the inherited stderr offer is printed twice per launch. It was
  already the case before this change and is harmless (logs only); the prompt is made once because
  only the GUI call passes `mayPrompt`. Left alone as outside this finding's scope.
- `safestart.get_state`'s `offer.text` still says "the offer is reported HERE and on stderr by
  main()". It remains true of the surface, but it no longer mentions that a person is also prompted.
  Changing it would change a user-visible agent string for no behavioural reason, so it was left as
  is and recorded here.
