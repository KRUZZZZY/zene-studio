FIXED

# cluster gui-1129-session-safe-start-mode-after-a-crash-34b5e30a245f — "Safe-start does not offer a startup prompt"

Branch `bugs/qwen-gui-1129-session-safe-start-mode-after-a-crash-34b5e30a245f`, base `34b5e30a24`.
Round 1 landed the prompt; round 2 (this commit) answers the review: the regression now drives the
REAL startup path out of process, and the GUI proof is the prompt itself, captured and answered.

## Verdict and evidence

REAL. Safe-start mode ran, skipped the third-party instances and printed its offer on stderr, but a
person starting the app after a crash was never asked anything.

- Before the fix the whole offer at `src/core/main.cpp:354-377` (`announceSafeStart()`) was two
  `fprintf( stderr, ... )` calls, and its comment said it: "There is no dialog for it in this release".
- `docs/KNOWN-LIMITATIONS.md` recorded the gap ("no way to see, offer, accept or clear it from the
  interface — added 2026-09-15").
- The sibling offer two functions below proves the intended shape: the crash-suspect offer does prompt
  a human and falls back to stderr only for an unattended run (`src/core/main.cpp:396-412`,
  `gui::offerCrashQuarantine()`).

## Fix (round 1, unchanged this round)

- `include/SafeStartPrompt.h:57`, `src/gui/SafeStartPrompt.cpp:120` — `gui::offerSafeStart()`: ONE box
  while safe-start is active; **Start in Safe Mode** (default: the project loads with the third-party
  instances skipped) or **Load Plug-ins Anyway** (`safestart::setSkipEnabled(false)` for this session,
  the crash marker kept).
- `src/gui/SafeStartPrompt.cpp:102` — `buildSafeStartPrompt()`: the real box, with the two answers as
  named buttons (`safeStartAccept`, `safeStartDecline`); what the startup path execs.
- `src/core/main.cpp:375` — `announceSafeStart(bool mayPrompt)` asks through it at the GUI startup
  point (`:1689`), before the project is loaded; the pre-GUI point passes `false` (`:1414`), so a
  person gets exactly one prompt, and an unattended run keeps the inherited stderr lines.

## What round 2 changed, and why

The review's two points: (1) the regression called `offerSafeStart()` directly, so removing the
startup wiring did not fail it, and its "red" run never executed the test; (2) the screenshot showed
an unattended arranger, not the prompt. Both are addressed by an out-of-process regression and a
test seam that lets it answer the real prompt - the pattern this codebase already uses
(`src/core/LibraryCellAudio.cpp:58` `ZENE_TEST_LIBRARY_SAVE_MAX_DECODED_BYTES` under
`#ifdef LMMS_TESTING`, inert in product builds):

- `src/gui/SafeStartPrompt.cpp:73` — TEST SEAM, compiled only under `LMMS_TESTING` (which the build
  tree's `lmmsobjs` carries; a release build has none of it): `ZENE_SAFE_START_ANSWER=accept|decline`
  shows the real box, clicks the chosen real button, and answers with the widget's own result;
  `ZENE_SAFE_START_CAPTURE=<png>` saves the box as the product draws it. A stderr line
  `Safe-start prompt: shown (captured to <png>) and answered accept` is what the test reads.
- `src/gui/SafeStartPrompt.cpp:141` — only that seam bypasses the unattended suppression; without the
  variable an unattended run is still offered nothing modal.
- `tests/control-safe-start-prompt.py` (new, registered as the ctest `ControlSafeStartPrompt`) — the
  regression: it starts this build's `zene` with a crash marker, a third-party plugin module in the
  working directory and the project that references it, on the command line (`zene <project>`, the
  product's own startup load); the prompt is answered through the seam; then `safestart.get_state` is
  read back. 16 checks, all green.
- `tests/src/gui/SafeStartPromptTest.cpp:126` — `theRealBoxCarriesBothAnswers()`: the C++ half, which
  clicks the real box's own buttons and checks the box reports the answer and defaults to safe mode.

Why the driver copies the binary: `PluginFactory` resolves a plugin name over every search path at
once, and this build tree's own `plugins/` holds a second copy of the same module, so which file a
name resolves to would not be deterministic. The copy's own plugin directory is empty, which leaves
the fixture module in the working directory as the only copy - third-party by the product's own
definition (`include/SafeStart.h`).

## Regression test, and the proof it catches the bug

`tests/control-safe-start-prompt.py` — cases `case_accepted` (`:145`), `case_declined` (`:168`),
`case_unattended` (`:182`), driven by `drive()` (`:108`). It NEVER calls the prompt helper: it runs
the binary, and every observable comes from the product (`stderr`, `safestart.get_state`,
`window.screenshot`, the captured box).

| What the run proves | Check |
| --- | --- |
| main()'s startup path offers the safe start | `Safe-start prompt: shown (...) and answered accept` in the app's own log |
| the prompt is really drawn | the box PNG the product saved is > 1 kB (37 414 bytes in the recorded run) |
| accepting keeps the third-party instance disabled for the project load | `skip_enabled` true AND the module file in `safestart.get_state.skipped` |
| the load happened after the prompt, from the crashed session | `project_path` is the project passed on the command line |
| declining is a real choice | `skip_enabled` false, `skipped` empty, project still loaded |
| an unattended run is still offered nothing modal | no prompt line, no PNG, and it still skips |

Test matrix: normal path (accept, above); failure/decline path (decline, above); exhaustion (an
ordinary session and an acknowledged crash, covered by the C++ cases); reconfiguration (decline is the
session switch the predicate reads); audio thread (nothing here runs on it - the offer runs once on the
GUI thread before the engine exists and no render path calls it); supported platforms (QMessageBox and
QLocalSocket-level harness are Qt 5.15/Qt 6 and cross-platform; the unix-socket harness is the
repository's existing control-socket harness).

RED with the product change reverted - the test RUNS and fails:

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| save the patch | `git diff -- include/SafeStartPrompt.h src/gui/SafeStartPrompt.cpp > logs/fix.patch` (154 lines) | 0 | fix.patch |
| revert | `git apply -R logs/fix.patch` | 0 | — |
| rebuild | `cmake --build build --target zene -j4` | 0 | 17-build-reverted.log |
| RED, same runnable test | `python3 tests/control-safe-start-prompt.py build/zene <dir>` | **1** | 18-e2e-reverted.log: 5 checks failed ("the startup prompt is shown and accepted", "the prompt is captured", "declining is answered through the real button", "declining stops the skip", "declining skips no third-party instance") while the round-1 skipping still passed |
| re-apply | `git apply logs/fix.patch` | 0 | — |
| rebuild | `cmake --build build --target zene SafeStartPromptTest SafeStartTest SafeStartLoadPathTest PluginQuarantineMenuTest -j4` | 0 | 19-build-fixed.log |
| GREEN, same test | `python3 tests/control-safe-start-prompt.py build/zene <dir>` | **0** | 20-e2e-fixed.log |
| GREEN, family | `cd build/tests && ctest -R '^(SafeStartPromptTest\|SafeStartTest\|SafeStartLoadPathTest\|PluginQuarantineMenuTest)$' --output-on-failure` | 0 | 21-ctest-fixed.log: 4/4 |

The review's specific counterfactual - remove ONLY the startup wiring and rebuild - was run as well:

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| remove `main.cpp`'s `gui::offerSafeStart()` call | (temporary edit, restored with `git checkout -- src/core/main.cpp`) | — | — |
| rebuild | `cmake --build build --target zene -j4` | 0 | 15-build-wiring-removed.log |
| the same runnable test | `python3 tests/control-safe-start-prompt.py build/zene <dir>` | **1** | 16-e2e-wiring-removed.log: the prompt was never shown ("0 bytes" capture, "declining is answered..." failed) |

The C++ `SafeStartPromptTest` is the widget-level unit test: it needs the round-2 header API to
compile, so in the fully reverted state it does not build, and the out-of-process test above is the
behavioural red/green. Both directions were run on the final product code (`24-build-ns.log`,
`26-ctest.log`, `27-e2e.log`).

## GUI proof artifact

`logs/gui-final/safe-start-prompt-accepted.png` - 37 414 bytes, sha256
`e0268d50c925ced489834f46ad40894207d0aac3a660d9322a7e5a599db2f2f8`. It is the real startup box as
the product draws it, captured by the product itself during the accepted run (driver:
`QT_QPA_PLATFORM=offscreen python3 tests/control-safe-start-prompt.py build/zene <dir>`, exit 0,
`27-e2e.log`), and the same run's `window.screenshot` of the arranger after the answer is beside it
(`logs/gui-final/accept/arranger-accept.png`). No display exists on this host (no `DISPLAY`, no
`Xvfb`), so an interactive AT-SPI capture of a modal is impossible here; this is the prompt widget
itself, rendered by the product's own code, with the acceptance driven through its real button and
the resulting state read back over the control socket.

## Commands and exit codes (this round)

Every log is in
`~/.config/kads/zene/state/runs/gui-1129-session-safe-start-mode-after-a-crash-34b5e30a245f.r2/logs/`.
Builds ran with `CCACHE_DISABLE=1` (ccache's temp dir is outside this session's write jail) and the
lane tree is configured by the parent, so a new target is added with
`cmake --build build --target rebuild_cache` (the guard refuses `cmake -S -B`).

| Step | EXIT | Log |
| --- | --- | --- |
| `cmake --build build --target rebuild_cache` | 0 | 1-configure.log |
| build (zene + four tests) | 0 | 2-build.log |
| end-to-end driver, first cut (the project was not on the child's command line) | 1 | 3-e2e.log |
| ctest family | 0 | 4-ctest.log |
| driver after the command-line fix | 0 | 6-e2e.log |
| build + ctest + e2e (first green) | 0 / 0 / 0 | 7-build.log, 8-ctest.log, 10-e2e.log |
| build (compile error: `defaultButton()` comparison without `<QPushButton>`) | 2 | 11-build.log |
| build after the include fix | 0 | 13-build.log |
| direct C++ test run | 0 | 14-prompttest.log: `Totals: 8 passed, 0 failed, 0 skipped` |
| wiring-removed experiment: build / e2e | 0 / **1** | 15-build-wiring-removed.log, 16-e2e-wiring-removed.log |
| patch reverted: build / e2e | 0 / **1** | 17-build-reverted.log, 18-e2e-reverted.log |
| patch restored: build / e2e / ctest | 0 / 0 / 0 | 19-build-fixed.log, 20-e2e-fixed.log, 21-ctest-fixed.log |
| final e2e (the recorded artifact) | 0 | 22-e2e-final.log |
| gates, first run: `check-namespace` FAIL | 1 | 23-gates.log: `SafeStartPrompt.cpp:98: Missing comment // LMMS_TESTING` |
| gates after adding the `#endif // LMMS_TESTING` comments | 0 | 25-gates.log: all eight rows PASS |
| final build / ctest / e2e | 0 / 0 / 0 | 24-build-ns.log, 26-ctest.log (`4/4 passed`), 27-e2e.log |

Gates (`feature_check.py`, unpiped exit 0 in `25-gates.log`):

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

Registration: `tests/upstream-modifications.txt` gains an entry for `tests/CMakeLists.txt` (this
round's registration of `ControlSafeStartPrompt`); the round-1 entries stand. The new test is a
Python driver under `tests/`, which the fork-sources gate does not scan (C/C++ only) and which
`tests/all-sources.txt`'s recipe does not derive, so it needs no manifest row.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  build EXIT=0 and the test **ran** and failed with EXIT=1 (`18-e2e-reverted.log`, 5 checks failed);
  restored: build EXIT=0, test EXIT=0 (`20-e2e-fixed.log`). Removing only `main.cpp`'s startup call
  also fails the same test (`16-e2e-wiring-removed.log`, EXIT=1) - the wiring is detected now.
- **The test is deterministic.** No sleeps and no wall-clock assertions: readiness is the harness's
  bounded `control.ping` poll (the same one every control-socket test uses), the prompt answer is the
  product's own seam clicking a real button, and every assertion reads a state the run produced
  (`safestart.get_state`, the product's stderr line, the box PNG's existence and size).
- **The fix is at the cause and complete; callers and siblings checked.** The cause is the missing
  offer; the offer is made by `announceSafeStart()` at the GUI startup point, and the seam changes
  nothing else. Callers: the pre-GUI point (`:1414`) passes `false`, the GUI point (`:1689`) `true`, so
  one prompt. Siblings: the crash-report box and the crash-suspect offer are untouched and still ask a
  human once; `safestart.get_state`'s `offer` block and the three writers are unchanged (see the
  sibling list below).
- **No collateral damage.** Nothing persisted changes: the marker and acknowledgement keep their
  format and one-shot semantics; declining writes only the session switch; the inherited stderr text
  is byte-identical; no limit or check was added. No control command was added, so the
  `ControlCommandsSnapshot` canary is unchanged. Nothing new runs on the audio thread. In a product
  build (`BUILD_TESTING=OFF`) the seam is compiled out entirely - the two `#ifdef LMMS_TESTING` blocks.
- **Verdict FIXED**, so no ALREADY-FIXED or FALSE-POSITIVE evidence is needed.
- **`submit_check.py` asks, answered:** the four bullets above cover its non-feature asks. The sibling
  commands (`safestart.acknowledge`, `safestart.clear`, `safestart.get_state`, `safestart.set_skip`):
  the only file of that group this change touches is `src/core/ControlCommandsSafeStart.cpp`, and only
  its comments.
  - `safestart.acknowledge` - unchanged; the prompt's default answer is "keep this session safe", not
    an acknowledgement, so no click writes that file.
  - `safestart.clear` - unchanged; neither answer clears the marker (the decline case asserts the
    session skips nothing but the marker stays; the C++ decline case asserts `markerExists()`).
  - `safestart.get_state` - unchanged; `offer` still reports `made` / `accepted` / `restart_required`
    and the e2e test reads it back.
  - `safestart.set_skip` - unchanged as a command; the prompt's decline calls the same in-memory
    switch, so the box and the agent command cannot disagree.

## Other findings (not fixed here)

- `announceSafeStart()` is still called twice on the GUI path (once before the branch, once inside
  it), so the inherited stderr offer is printed twice per launch - pre-existing, logs only; the prompt
  is made once because only the GUI call passes `mayPrompt`.
- `safestart.get_state`'s `offer.text` still says "the offer is reported HERE and on stderr by main()".
  True of the surface, but it does not mention the prompt; changing a user-visible agent string for no
  behavioural reason was left out.
- The prompt is answered by the renderer's own theme font; the captured PNG's hash is recorded, not
  compared, so a theme change cannot make the test flaky.
