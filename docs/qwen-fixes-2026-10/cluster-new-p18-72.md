FIXED

Cluster new-p18-72: "Crash quarantine can ask about the same suspect more than once"
(`src/gui/PluginQuarantineMenu.cpp`, `offerCrashQuarantine()`).

## Verdict: REAL (fixed)

Evidence:

- The documented contract is ask **ONCE**: `include/PluginQuarantineMenu.h:58-64`
  ("ask ONCE whether to quarantine exactly that file").
- `offerCrashQuarantine()` (`src/gui/PluginQuarantineMenu.cpp:247`, pre-fix) never
  recorded that the suspect had been offered: it re-read
  `safestart::crashSuspect()`, asked, and returned — on every call.
- `crashSuspect()` (`src/core/SafeStart.cpp:530-535`) returns the latched previous
  session's `activePlugin` for as long as `previousRunMarkerFound` holds, i.e. the
  whole session. A second caller (startup or otherwise) therefore re-prompts for the
  same suspect, including after the user declined.
- `src/core/main.cpp:402-419` (`offerCrashQuarantineIfNamed`) calls the function once
  per startup branch today, which is why this did not fire in the common path; the
  exported function itself did not enforce its own ONCE contract. The pre-existing
  test even relied on the re-ask: it called `offerCrashQuarantine()` three times for
  one suspect and expected three asks (old `PluginQuarantineMenuTest.cpp:289-304`).

## Fix

- `src/gui/PluginQuarantineMenu.cpp:55-58`: a `QSet<QString>` of already-offered
  crash suspects, next to the existing asker/picker seams.
- `src/gui/PluginQuarantineMenu.cpp:251-262`: at the top of `offerCrashQuarantine()`,
  build the suspect identity (previous session pid/time/safe-start-runs from
  `safestart::lastSession()` plus suspect file/phase/name/format). If already
  offered, return false without asking. Insert the identity **before** asking, so
  every outcome — declined, accepted, refused add, even a re-entrant call from the
  asker — is offered exactly once per crashed session. A different crashed session
  (new pid/time) is a different identity and is offered normally, so legitimate
  later crashes are not suppressed.
- `include/PluginQuarantineMenu.h:58-66`: the header comment now states the
  once-per-crashed-session rule and that a repeat call returns false without asking.
- `safestart::crashSuspect()` itself is unchanged: `safestart.get_state` still
  reports the suspect (src/core/ControlCommandsSafeStart.cpp:183-201) and
  `offerCrashQuarantineIfNamed`'s stderr line still works. No control command was
  added; nothing runs on the audio thread (GUI-thread startup prompt only).

## Regression test

`tests/src/gui/PluginQuarantineMenuTest.cpp`, slot
`aCrashQuarantinedPluginIsOfferedOnceAndReleasable` (line 310), restructured to stage
three distinct crashed sessions (helper `stageCrashSuspectSession`, line 118) and
cover every outcome, each called twice:

- decline (pid 4242): asked once, second call returns false, `asked` stays 1
  (lines 330-331), nothing quarantined;
- accept (pid 4343): quarantined via `plugin.scan_cache_quarantine_add`, second call
  returns false without asking or reporting failure (lines 341-343);
- refused add (pid 4444, file pre-quarantined): failure reporter fires once with
  "already quarantined", second call neither asks nor reports (lines 354-356);
- the accepted entry is then listed in the Edit > Plugin Quarantine dialog
  (tooltip contains "scanned", lines 364-371) and released from it (lines 378-382).

No sleeps or wall-clock timing: crashed sessions are staged by marker pid/time.

## Commands and EXIT codes (all output in the run's logs folder)

- RED (test written, product untouched):
  `cmake --build build --target PluginQuarantineMenuTest -j4` → EXIT=0 (build-1.log);
  `ctest -R PluginQuarantineMenuTest --output-on-failure` (from build/tests) →
  EXIT=8 (test-1-red.log): `FAIL! ... Actual (asked): 2 Expected (1)` at
  PluginQuarantineMenuTest.cpp:312 — the suspect was re-asked after declining.
- GREEN:
  `cmake --build build --target PluginQuarantineMenuTest zene -j4` → EXIT=0 (build-2.log);
  `ctest -R PluginQuarantineMenuTest --output-on-failure` → EXIT=0 (test-2-green.log).
- 4b proof (test catches the bug): product diff saved to fix.patch, then
  `git apply -R fix.patch` EXIT=0; rebuild EXIT=0 (build-3-red.log);
  `ctest -R PluginQuarantineMenuTest` → EXIT=8 (test-3-red-nofix.log, same FAIL);
  `git apply fix.patch` EXIT=0; rebuild of PluginQuarantineMenuTest, zene,
  SafeStartTest, SafeStartLoadPathTest, BackgroundTasksGuiTest → EXIT=0 (build-4-green.log);
  `ctest -R 'PluginQuarantineMenuTest|SafeStartTest|SafeStartLoadPathTest|BackgroundTasksGuiTest'`
  → EXIT=0, 4/4 passed (test-4-green-family.log).
- GUI screenshot run (see below):
  `ZENE_PQ_SCREENSHOT=<logs>/quarantine-dialog.png ctest -R PluginQuarantineMenuTest --output-on-failure`
  → EXIT=0 (test-5-screenshot.log); plain family rerun → EXIT=0 (test-6-final.log).
- Gates: `python3 .../feature_check.py <worktree>` → EXIT=0 (feature-check-1.log):
  all 8 checks PASS (fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length).

## GUI harness / screenshot (src/gui change)

The changed entry point is the modal startup prompt in `offerCrashQuarantine()`.
By design it cannot appear in an unattended/agent instance: `src/core/main.cpp:409`
routes `--control-socket`/no-display runs to a stderr line
(`isUnattendedRun()`, `src/core/UnattendedRun.cpp:81-84`), and the control socket
has no widget-click verb (tests/control-safe-start-prompt.py:29-31). The interaction
was therefore driven in-process through the product's own prompt seam
(`setCrashQuarantineAsker`, the replacement point for the QMessageBox question),
exactly as the previous test drove it, and the resulting state — the Plugin
Quarantine dialog listing the crash-quarantined plugin — was captured with the
product's `window.screenshot` (window=active, grab() fallback on offscreen, per
tests/src/gui/ChannelPickDialogTest.cpp:93-110). Capture is env-gated
(`ZENE_PQ_SCREENSHOT`) in the test (lines 373-377) so normal runs are unaffected.

- Harness command: `ZENE_PQ_SCREENSHOT=/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-72.r1/logs/quarantine-dialog.png ctest -R PluginQuarantineMenuTest --output-on-failure` from build/tests → EXIT=0 (test-5-screenshot.log).
- Screenshot: `quarantine-dialog.png` in the logs folder, sha256
  `a59d66abd126b9f6f8be10c0ce9ff96b54021eee8893220579361edb5887288b` — shows
  "0 files in the scan cache, 2 quarantined" with the accepted crash suspect's row
  selected, taken after the accept + no-re-ask assertions and before Release is
  clicked. I opened the PNG and verified this content this session.

## Self-check

Answers to the submit_check.py ASK items (submit-check-1.log, EXIT=0, RESULT: PASS):

- **Test fails without the fix, passes with it (exit codes):** RED before the fix:
  ctest EXIT=8, `Actual (asked): 2 Expected (1)` after declining (test-1-red.log).
  4b with the product patch reverse-applied: ctest EXIT=8 (test-3-red-nofix.log);
  patch re-applied: family ctest EXIT=0, 4/4 passed (test-4-green-family.log).
- **Deterministic, no timing/sleeps/races:** crashed sessions are staged by writing
  marker files with injected pid/time_unix values (4242/1, 4343/2, 4444/3) via
  `stageCrashSuspectSession` (tests/src/gui/PluginQuarantineMenuTest.cpp:118); the
  prompt is replaced synchronously through the product seam
  `setCrashQuarantineAsker`/`setCrashQuarantineFailureReporter`, which count asks.
  Assertions compare those counts immediately after each call. No sleep or
  wall-clock read is involved in the new assertions.
- **Fix at the cause, every caller/sibling checked:** the latch lives in
  `offerCrashQuarantine()` itself (src/gui/PluginQuarantineMenu.cpp:251-262), the
  only place the prompt is made. Callers: `offerCrashQuarantineIfNamed`
  (src/core/main.cpp:402-419) — its coreOnly/unattended stderr branch (call site
  src/core/main.cpp:1429) never reaches the prompt and is unchanged; its GUI branch
  (call site src/core/main.cpp:1708) now inherits the once-only guarantee.
  `safestart.get_state` still reports the latched suspect
  (src/core/ControlCommandsSafeStart.cpp:183-201) because `crashSuspect()` is
  untouched. The Edit > Plugin Quarantine dialog paths are unchanged and still
  release the crash-quarantined entry (test lines 358-382). The sibling startup
  offer `offerPendingCrashReport` (src/core/main.cpp:436+) already acknowledges its
  offer once; it is a different mechanism and was not touched.
- **No collateral damage:** no saved/project data format changes; the scan cache is
  written only by the existing `plugin.scan_cache_quarantine_add` on a Yes answer,
  exactly as before. The added check is in-memory only and keyed by crashed-session
  identity (pid/time/runs + file/phase/name/format): a new crashed session — e.g.
  the accept scenario staged after the decline scenario in the same process — is
  offered normally, proven by the test (asked increments to 2 and 3 for the later
  sessions). Nothing runs on the audio thread; no control command was added (the
  GUI-thread prompt and dialog only), so undo/realtime behaviour is untouched.
- **ALREADY-FIXED/FALSE-POSITIVE evidence:** not applicable — verdict is FIXED
  (REAL), evidenced above.

## Other findings

- None.
