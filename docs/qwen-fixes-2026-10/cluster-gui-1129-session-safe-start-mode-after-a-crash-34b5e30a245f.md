FIXED

# cluster gui-1129-session-safe-start-mode-after-a-crash-34b5e30a245f

Safe-start mode after a crash: the next launch skipped third-party plug-in instances and said so on
stderr and over the control socket, but never showed a person anything. It now shows ONE non-modal
startup notice on the main window, with two buttons wired to the same session switch.

Round 3 replaces round 2's modal prompt and its `LMMS_TESTING` answer seam with the design the
review asked for, and answers its two points.

## Round 4 (this session)

The external check named `offerSafeStart` (CCN 12, `src/gui/SafeStartPrompt.cpp:120-156`). That
function no longer exists at HEAD: round 3's commit 9b06002db4 had already replaced it with
`showSafeStartNotice` (`src/gui/SafeStartPrompt.cpp:81`) and the helpers `noticeText()`,
`declineSafeStart()`, `addAnswers()`. This session re-verified rather than re-wrote it:

- Only change in round 4: comments that still named the deleted `gui::offerSafeStart` now name
  `gui::showSafeStartNotice` (`include/SafeStart.h:324`, `src/core/SafeStart.cpp:101`,
  `src/core/ControlCommandsSafeStart.cpp:15,160,165`); no code changed.
- Logs are in `.../gui-1129-...r4/logs/`.

```
cmake --build build --target zene SafeStartPromptTest SafeStartTest SafeStartLoadPathTest midiexport -j4
                                                    -> EXIT=0   build-2.log
ctest -R SafeStart --output-on-failure              -> EXIT=0, 4/4 passed   test-3.log
   (SafeStartTest, SafeStartLoadPathTest, SafeStartPromptTest, ControlSafeStartPrompt)
NEGATIVE CONTROL: line `announceSafeStart( true );` (src/core/main.cpp:1843) replaced by a comment
cmake --build build --target zene SafeStartTest SafeStartLoadPathTest SafeStartPromptTest midiexport -j4
                                                    -> EXIT=0   build-3.log
ctest -R ControlSafeStartPrompt --output-on-failure -> EXIT=8   test-4-negative.log
   "the notice is on screen (offer.shown)  FAILED - {... 'shown': False, 'made': True ...}"
   "FAIL: 1 check(s) did not hold: the notice is on screen (offer.shown)"
call restored (git diff --stat -- src/core/main.cpp empty)
cmake --build build --target zene SafeStartTest SafeStartLoadPathTest SafeStartPromptTest midiexport -j4
                                                    -> EXIT=0   build-4.log
ctest -R SafeStart --output-on-failure              -> EXIT=0, 4/4 passed   test-5-green.log
python3 tests/control-safe-start-prompt.py build/zene <logs>/evidence --active-window-proof
                                                    -> EXIT=0   proof-run.log
python3 .../feature_check.py <worktree>             -> EXIT=0, RESULT: PASS   gates-1.log
```

The negative control fails on the behaviour assertion (`offer.shown` false) with the test building
and running; with the call restored it passes. The proof run (vnc QPA, real startup with
`--control-socket` and a planted `zene-safe-start.marker`) shows the notice is on screen
(`offer.shown` true), is the active window (500 px wide against the 1600 px arranger), and the
instance answers while it is up. Screenshot `logs/evidence/crash/safe-start-notice-crash.png`,
sha256 `8b7e0fc10c1a2700fc5f783254788bef4711558387c514f6d0e74ad2008ccab1`; I read it: the warning
text naming the crash and project, with buttons "Start in Safe Mode" and "Load Plug-ins Anyway".
The round-3 digests and log names further down are from that round and are kept as history.

Not run: the full ctest suite, only the `SafeStart` family; the buttons are clicked by the in-process
`SafeStartPromptTest` (the socket has no widget-click verb and a fix may not add one).

## The bug, and the evidence it is real

- `src/core/main.cpp:367` (`announceSafeStart`) had no GUI offer at all before round 1; the only
  offer was the inherited `fprintf(stderr, "Safe-start mode: ...")` — the line Luna's patrol saw in
  the log while the arranger opened with no prompt.
- The state machine already knew everything the offer needs: `safestart::safeStartActive()`,
  `lastSession().projectPath`, and the session switch `skipEnabled()/setSkipEnabled()`
  (`include/SafeStart.h:257-330`).
- Verdict: **REAL** — the behaviour was missing, not merely misreported.

## The fix (round 3)

- `include/SafeStartPrompt.h:62`, `src/gui/SafeStartPrompt.cpp:81` — `gui::showSafeStartNotice(parent)`:
  a `QMessageBox` on the `MissingDevicesNotice` pattern (`src/gui/MissingDevicesNotice.cpp:33`):
  `Qt::NonModal` (`:95`), `show()`, never `exec()`, `WA_DeleteOnClose`. **Start in Safe Mode** is the
  default and the escape answer (the state the session is already in); **Load Plug-ins Anyway**
  (`:44`, wired at `:75`) calls `safestart::setSkipEnabled(false)` — the session-scoped half of the
  load-time predicate, marker untouched. It takes the keyboard when it is shown (`:101`), which is
  what makes it the interface's active window.
- `src/gui/SafeStartPrompt.cpp:111` — `safestart::setOfferShown(true)` only after `box->isVisible()`,
  so "the offer was displayed" is a fact, not a claim. Accessors at `include/SafeStart.h:328` and
  `src/core/SafeStart.cpp:661-664`, reset with the rest of the session context in `install()` and
  `beginSession()` (`clear()` deliberately does not: the notice really was shown).
- `src/core/ControlCommandsSafeStart.cpp:167` — `safestart.get_state`'s `offer` now carries
  `shown`. No command id, argument or description changed (the control-commands snapshot is
  unmoved); the `offer` result object was already declared, so no schema entry moved either.
- `src/core/main.cpp:382` — `announceSafeStart(true)` shows the notice on the main window; the call
  moved from before the window existed to `src/core/main.cpp:1843`, right after
  `mainWindow()->show()` and before the project load, so the notice is a window of a shown window
  and its answer is in effect for that load. The pre-GUI call (`:1420`, `mayPrompt = false`) keeps
  the inherited stderr offer for a launch with no window at all. **`--control-socket` agent
  instances get the notice too** — the `isUnattendedRun()` suppression is gone, because a non-modal
  notice cannot block an instance.
- Complexity: the CCN-12 `offerSafeStart()` is gone. The remaining functions are `noticeText()`
  (CCN 2), `declineSafeStart()` (1), `addAnswers()` (1) and `showSafeStartNotice()` (3); the gate
  reports `complexity PASS — no new item in your files`.

Round 2's modal and its `ZENE_SAFE_START_ANSWER` / `ZENE_SAFE_START_CAPTURE` seam are deleted:
nothing in the tree reads those variables any more.

## Test matrix (before editing)

| path | what it means | where |
|---|---|---|
| normal | crash marker + the project it named → notice on screen, skip holds for that load | `control-safe-start-prompt.py:188`, `SafeStartPromptTest.cpp:121` |
| failure | no marker → no notice, nothing skipped; acknowledged crash → no notice | `control-safe-start-prompt.py:211`, `SafeStartPromptTest.cpp:190, 207` |
| reconfiguration | both buttons against the real session switch; `safestart.set_skip` off/on in the same instance; marker kept | `SafeStartPromptTest.cpp:151`, `control-safe-start-prompt.py:225` |
| unattended | an agent instance is shown the notice and is not blocked | `SafeStartPromptTest.cpp:227`, e2e `wait_ready` while it is up |
| audio thread | none: the notice is GUI-thread code before `app->exec()`; `offerShown` is one bool, the same kind of state `skipEnabled` already is — nothing added on any render or process path | — |
| platforms | plain Qt widgets (`QMessageBox::addButton`, `setWindowModality`, `QAbstractButton::clicked`), no Qt-6-only API; the active-window capture is opt-in (`--active-window-proof`), so the ctest run stays offscreen and platform-neutral | — |

## Commands and exit codes (all logs in `…/gui-1129-…r3/logs/`)

```
cmake --build build --target rebuild_cache                  -> REBUILD_CACHE_EXIT=0   01-rebuild-cache.log
cmake --build build -j4 --target zene SafeStartPromptTest    -> BUILD_EXIT=0           02-build.log
ctest -R '^SafeStartPromptTest$' --output-on-failure          -> EXIT=0 (1/1 passed)   03-ctest-unit.log
QT_QPA_PLATFORM=offscreen python3 tests/control-safe-start-prompt.py build/zene <logs>/gui-3
                                                             -> EXIT=0                09-e2e-offscreen.log
ctest -R 'SafeStart' --output-on-failure                      -> EXIT=0 (4/4 passed)   10-ctest-family.log
```

## 4b — the test catches the bug (product patch reversed, then restored)

Product files (not tests): `include/SafeStart.h`, `include/SafeStartPrompt.h`,
`src/core/ControlCommandsSafeStart.cpp`, `src/core/SafeStart.cpp`, `src/core/main.cpp`,
`src/gui/SafeStartPrompt.cpp`.

```
git diff -- <those six files> > <logs>/fix.patch              -> DIFF_EXIT=0
git apply -R <logs>/fix.patch                                 -> REVERSE_EXIT=0
cmake --build build -j4 --target zene                         -> BUILD_EXIT=0           11-build-reverted.log
python3 tests/control-safe-start-prompt.py build/zene <logs>/gui-red-1
                                                             -> EXIT=1, 2 checks FAILED  12-e2e-reverted.log
git apply <logs>/fix.patch                                    -> APPLY_EXIT=0
```

With the patch restored, the reviewer's own negative control — **remove only the startup call**,
nothing else:

```
(delete `announceSafeStart( true );` from src/core/main.cpp)   -> call removed
cmake --build build -j4 --target zene                         -> BUILD_EXIT=0           13-build-call-removed.log
python3 tests/control-safe-start-prompt.py build/zene <logs>/gui-red-2
                                                             -> EXIT=1  ("the notice is on screen (offer.shown)
                                                                FAILED", and the reply's `'shown': False`)
                                                                                        14-e2e-call-removed.log
(restore the call; the product diff is byte-identical to fix.patch)
diff fix.patch fix-restored.patch                             -> PATCH_IDENTICAL_EXIT=0
cmake --build build -j4 --target zene SafeStartPromptTest     -> BUILD_EXIT=0           15-build-restored.log
python3 tests/control-safe-start-prompt.py build/zene <logs>/gui-green
                                                             -> EXIT=0                16-e2e-restored.log
ctest -R 'SafeStart' --output-on-failure                      -> EXIT=0 (4/4 passed)    18-ctest-family-final.log
```

So the failure is behavioural, not a compile error: with the wiring gone the test RUNS, reads
`offer.shown: false` from the product and fails.

## GUI proof (the notice itself, driven through the real startup)

```
QT_QPA_PLATFORM=offscreen python3 tests/control-safe-start-prompt.py build/zene <logs>/gui-final --active-window-proof
                                                             -> EXIT=0                17-gui-proof.log
  arranger png sha256 67a2d01d…61085e (118 884 bytes, 1600x1000)
  notice   png sha256 c65260b5…f39f   ( 34 332 bytes,  500x214)  "the notice is the active window"
```

Artifact: `logs/gui-final/crash/safe-start-notice-crash.png`, 34 332 bytes, sha256
`c65260b57e51b79589e1198f8a19459fcb920623b1882335eef5a48f87bef39f` — the startup notice as the
running product drew it during that run, captured by the control socket's
`window.screenshot {"window": "active"}`: the warning icon, the text naming the crash and the project
the crash left open, and the two buttons **Start in Safe Mode** (default, focused) and
**Load Plug-ins Anyway**. I read the PNG in this session and it is that window.

Why the capture is opt-in: under the offscreen platform **no window is ever activated** — the
product's own tests say so (`tests/src/gui/LibraryMenusTest.cpp:555`), so `window.screenshot`'s
`active` falls back to the main window there and the second image is the arranger again (verified:
identical sha256 in `09-e2e-offscreen.log`). The proof run therefore starts the same driver on the
`vnc` QPA plugin, which has a real screen, where the notice takes the keyboard and IS the active
window. The default (ctest) run asserts the product fact instead: `offer.shown`, the non-blocking
startup, the skip and the project load.

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity / file-length
RESULT: PASS   -> GATES_EXIT=0                                   19-gates.log
```

## Self-check

Answering the six ASK items of `submit_check.py`:

1. **The regression fails with the product change reverted and passes with it (exit codes).** Reverted
   (`git apply -R fix.patch`, `REVERSE_EXIT=0`, build `BUILD_EXIT=0`): the driver RUNS and exits
   `EXIT=1` with two failed checks (`12-e2e-reverted.log`). The reviewer's sharper control — only the
   `announceSafeStart( true )` startup call deleted — exits `EXIT=1` with
   `"the notice is on screen (offer.shown) FAILED"` and `'shown': False` in the reply
   (`14-e2e-call-removed.log`). Restored (patch byte-identical, `PATCH_IDENTICAL_EXIT=0`, build
   `BUILD_EXIT=0`): `EXIT=0` (`16-e2e-restored.log`) and `ctest -R 'SafeStart'` `EXIT=0`, 4/4
   (`18-ctest-family-final.log`). It never calls a prompt helper: it starts the real binary and reads
   `safestart.get_state`.
2. **Deterministic — no wall-clock timing, sleeps or races.** The driver uses the harness's bounded
   socket poll (`H.wait_for_socket`, `H.wait_ready` on `control.ping`) and the product's own exit;
   there is no `sleep` and no timing assertion anywhere in `tests/control-safe-start-prompt.py`. The
   inputs it injects are fixed: the crash marker's `pid=4242` / `time_unix=1` / `safe_start_runs=0`
   and a project path, a copy of `libmidiexport.so` as the third-party module, and the project on the
   command line. The notice is read from a state the product computes (`offer.shown` after
   `isVisible()`), not from a clock. The in-process test has no event-loop spin either: it clicks the
   real buttons synchronously and reads the module's switch.
3. **The fix is at the cause and complete; every caller and sibling checked.** The cause is a missing
   GUI offer; `announceSafeStart` (`src/core/main.cpp:367`) is where a launch decides what to offer,
   and it now shows the notice at its only GUI call site (`:1843`, after `mainWindow()->show()`,
   before the project load) while its other caller (`:1420`, `mayPrompt = false`) keeps the stderr
   offer for a launch with no window — so exactly one notice, and no double stderr line. Siblings the
   value flows into: `safestart::setSkipEnabled` (unchanged, the same call `safestart.set_skip`
   makes), `safestart::safeStartActive` (unchanged), and the new `offerShown` pair
   (`include/SafeStart.h:328`, `src/core/SafeStart.cpp:661-664`), reset in `install()` and
   `beginSession()` like `skipEnabled` and deliberately not in `clear()`, because `clear()` lifts the
   mode and does not un-show a notice that was displayed.
4. **No collateral damage.** Nothing persisted changes: the marker and the acknowledgement are read
   and written exactly as before (the e2e reads `marker.exists` true after the run), and no project
   data, model, save or load path is touched — the notice only reads `lastSession().projectPath` and
   writes one bool in process memory. No limit or check was added, so no other caller can be
   rejected. Behaviour outside the bug is unchanged: the modal-free notice replaces round 2's modal
   and its `LMMS_TESTING` seam (both deleted), and the other startup offers
   (`offerPendingCrashReport`, `offerCrashQuarantineIfNamed`) are untouched.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. For the record,
   the REAL evidence is `src/core/main.cpp:367-390` (only stderr before this change) against the
   intended contract in `docs/KNOWN-LIMITATIONS.md:1548`.
6. **The four sibling commands of the `safestart` group are consistent.**
   - `safestart.get_state` — the only one whose reply changed, by one key: `offer.shown`
     (`src/core/ControlCommandsSafeStart.cpp:167`). Its id, description, argument and result schemas
     are untouched (the `offer` object was already declared), so the command snapshot and the
     result-schema canary are unmoved — gates PASS, and `ControlSafeStartPrompt` holds the reply to
     its schema like every other control test.
   - `safestart.set_skip` — unchanged; it calls `safestart::setSkipEnabled`, exactly what the notice's
     **Load Plug-ins Anyway** button calls (`src/gui/SafeStartPrompt.cpp:75`), so the button and the
     command are the same session switch. The e2e drives it off and on in the instance that shows
     the notice.
   - `safestart.acknowledge` and `safestart.clear` — unchanged and unaffected: the notice is
     session-scoped, keeps the marker, and neither accept nor decline writes the acknowledgement, so
     accepting the notice does not consume the next launch's normal start (the unit test asserts the
     marker still exists after both answers). Those two remain the socket-only path for the NEXT
     launch, as `docs/KNOWN-LIMITATIONS.md` says.

## Other findings

- The inherited stderr offer still prints from the pre-GUI call (`main.cpp:1420`) for GUI runs, so a
  GUI launch logs the agent-facing sentence ("Accept the normal start with safestart.acknowledge")
  next to the visible notice. Left alone: it is outside this bug and its text is inherited.
- `safestart.get_state`'s `offer.text` still describes the socket answers only and does not mention
  the notice; changing that string would change an agent-visible reply, so it was left as it is —
  `offer.shown` is the new fact.
- The active-window capture cannot be asserted under the offscreen platform (no window is ever
  activated there), which is why the GUI proof is a separate, opt-in run on the `vnc` plugin. If the
  train ever moves GUI proof to a platform with a screen, the check can become the default.

Delegation: Haiku ran the builds and ctest runs (build-1..4, test-1..5) and reported exit codes and
failing check names; I verified the logs' tails and the negative-control diff myself and made every
edit.
