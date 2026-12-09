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
  with the exact total restored as an assertion — `QCOMPARE(list->count(), 2)`
  (accepted crash entry + pre-quarantined refused one, nothing else) — tooltip
  contains "scanned" (lines 364-372), and is released from it (lines 378-382).
  Every assertion of the original slot is retained (asked/failure counts, prompt
  text, releases); the two-entry fixture's total is asserted exactly.

A second slot, `theRealCrashPromptIsShownOnceAndNotAgain`, drives the product's
own QMessageBox (no asker seam): a queued answerer runs inside the modal's nested
event loop, records/captures the prompt and clicks No; the repeat call must show
no prompt (`prompts == 1`, `activeModalWidget() == nullptr`). See the round-2
section below.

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
has no widget-click verb (tests/control-safe-start-prompt.py:29-31).

Round 1's quarantine-list screenshot was rightly rejected: the list looks the
same with or without the fix. It is withdrawn. Round 2 drives the **real**
prompt in-process: the new slot installs no asker seam, so `offerCrashQuarantine()`
shows its own `QMessageBox::question`; a queued answerer (synchronisation hook in
the modal's nested event loop, no wall-clock) captures frame 1, clicks No, and is
queued again for the repeat call, where it finds no modal widget. Frame 2 is the
Plugin Quarantine dialog afterwards with no question over it. Captures are
env-gated (`ZENE_PQ_SCREENSHOT_PREFIX`) so normal runs are unaffected; the two
frames were composed (PIL) into a labeled filmstrip PNG and a 2-frame animated
GIF recording. I opened both frames and the filmstrip this session and verified:
frame 1 is the real prompt naming `librealprompt.so` with Yes/No buttons;
frame 2 is the dialog with no prompt. With the product fix reversed, the same
slot counts `prompts == 2` (see 4b below) — the prompt really does reappear
without the fix, which is exactly what the recording shows absent with it.

- Harness command: `ZENE_PQ_SCREENSHOT_PREFIX=<r2 logs>/quarantine-prompt ctest -R PluginQuarantineMenuTest --output-on-failure` from build/tests → EXIT=0 (test-2-frames.log); plain run EXIT=0 (test-1-green.log).
- Filmstrip screenshot: `quarantine-prompt-sequence.png`, sha256
  `c1759595143edb62fc5fa5e71b30a2ec0f956059accb602e8708c9aa242b7955` (frame 1 prompt,
  frame 2 no prompt, labeled).
- Recording: `quarantine-prompt-recording.gif`, sha256
  `ea24882914ae8c51ca18b8ed1ffe196f99d33d78ddab68a73fe765eb356860c8` (same two
  frames as an animated sequence). Raw frames: `quarantine-prompt-prompt.png`
  sha256 `012817f17bb9129c71b819fe5ac4dcc85f98927bf23019430f69d0762dce334b`,
  `quarantine-prompt-after.png` sha256
  `70bbd97a67cf62cceb6ca820ceb2da2c9e46eb68eb4b3be9276d12642370caf4`.

## Round 2 (reviewer send-back addressed)

- [test-proves-nothing] fixed as above: real-prompt sequence recording/filmstrip
  in place of the quarantine-list-only screenshot.
- [weakened-check] fixed: `QCOMPARE(list->count(), 2)` restored for the revised
  two-entry fixture (the former single-entry count was 1); all original
  assertions retained.
- Re-ran 4b with the new test (product patch = base 8e48d6bd35→HEAD):
  `git diff 8e48d6bd35 HEAD -- src/gui/PluginQuarantineMenu.cpp include/PluginQuarantineMenu.h > fix.patch && git apply -R fix.patch` EXIT=0;
  rebuild EXIT=0 (build-2-red.log); ctest → EXIT=8 (test-3-red-nofix.log):
  `aCrashQuarantinedPluginIsOfferedOnceAndReleasable` FAIL `asked=2 expected 1`
  and `theRealCrashPromptIsShownOnceAndNotAgain` FAIL `prompts=2 expected 1`
  (clean failures, no hang). `git apply fix.patch` EXIT=0; rebuild EXIT=0
  (build-3-green.log); family ctest → EXIT=0, 4/4 (test-4-green-family.log).
  Round-2 logs are in the new-p18-72.r2 logs folder (build-1..3, test-1..4,
  feature-check-1: EXIT=0, all PASS).

## Self-check

Answers to the submit_check.py ASK items (submit-check-1.log, EXIT=0, RESULT: PASS):

- **Test fails without the fix, passes with it (exit codes):** RED before the fix:
  ctest EXIT=8, `Actual (asked): 2 Expected (1)` after declining (test-1-red.log).
  4b with the product patch reverse-applied: ctest EXIT=8 (test-3-red-nofix.log);
  patch re-applied: family ctest EXIT=0, 4/4 passed (test-4-green-family.log).
  Round 2 re-ran the same reversal with the additional real-prompt slot:
  EXIT=8 with both `asked=2` and real-prompt `prompts=2`, restored EXIT=0
  (r2 test-3-red-nofix.log / test-4-green-family.log).
- **Deterministic, no timing/sleeps/races:** crashed sessions are staged by writing
  marker files with injected pid/time_unix values (4242/1, 4343/2, 4444/3) via
  `stageCrashSuspectSession` (tests/src/gui/PluginQuarantineMenuTest.cpp:118); the
  prompt is replaced synchronously through the product seam
  `setCrashQuarantineAsker`/`setCrashQuarantineFailureReporter`, which count asks.
  Assertions compare those counts immediately after each call. The round-2
  real-prompt slot instead uses a `Qt::QueuedConnection` answerer run by the
  modal's nested event loop (a synchronisation hook, not a timer/sleep) that
  counts real `QMessageBox` appearances. No sleep or wall-clock read is involved
  in the new assertions.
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
