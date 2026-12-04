FIXED

# cluster new-p17-87 — File utilities required a GUI display (`src/core/main.cpp`)

## Verdict: REAL, fixed at the cause — and the round-1 fix's own defect is fixed too

The finding is real: `dump`, `compress`, `upgrade` and `makebundle` were handled in
the second command-line pass, which runs after `QCoreApplication * app = coreOnly ?
new QCoreApplication(...) : new gui::MainApplication(...)` (`src/core/main.cpp:872`).
The first pass did not mark them core-only, so a machine with no Qt platform plugin
aborted in `QApplication` before the verb ran.

Round 1 fixed that and was sent back for a real defect it introduced: with a
`QCoreApplication` nothing removes Qt's own GUI options from `argv`, so
`QT_QPA_PLATFORM=offscreen ./build/zene --allowroot -platform offscreen compress
/dev/null` returned **1** (round 1) where the GUI application returned **0**. This
round keeps the headless fix and restores the argument handling.

## Round 2: the send-back, reproduced and measured

Measured on this box, three binaries built from the same tree (`compress <file>`,
`QT_QPA_PLATFORM=offscreen`; logs `probe-base.log`, `probe-round1.log`,
`probe-round2.log`):

| invocation (option in front of `compress`) | base (no fix) | round 1 (sent back) | this round |
| --- | --- | --- | --- |
| `-platform offscreen` | 0 | **1** | 0 |
| `-platformpluginpath X` | 0 | **1** | 0 |
| `-platformtheme X` | 0 | **1** | 0 |
| `-plugin X` | 0 | **1** | 0 |
| `-qwindowgeometry 100x100` | 0 | **1** | 0 |
| `-qwindowicon file` | 0 | **1** | 0 |
| `-qwindowtitle X` | 0 | **1** | 0 |
| `-session X` | 0 | **1** | 0 |
| `-style fusion` / `-style=fusion` | 0 / 0 | **1** / **1** | 0 / 0 |
| `-stylesheet f` / `-stylesheet=f` | 0 / 0 | **1** / **1** | 0 / 0 |
| `-widgetcount` | 0 | **1** | 0 |
| `-reverse` | 0 | **1** | 0 |
| `-qmljsdebugger=port:65530` | 0 | 0 | 0 (Qt Core removes it itself) |
| `-platform=offscreen` (joined) | 1 | 1 | 1 (Qt has no such option) |
| `-display :99` (X11-only in Qt) | 1 under offscreen | 1 | 0 (see below) |
| `-geometry 100x100` / `--geometry 100x100` | 1 under offscreen | 1 | 0 (see below) |

The reviewer's exact command now answers 0 again:
`QT_QPA_PLATFORM=offscreen ./build/zene --allowroot -platform offscreen compress
/dev/null` → `REVIEWER_CASE_EXIT=0`.

Which of those tokens Qt actually consumes was measured, not assumed
(`probe2-base.log`, base binary, `OPT dump compress file`: exit 0 means OPT took
`dump` as its value, exit 1 means `dump` stayed visible): `-platform` aborted (134 —
Qt tried to load a platform plugin called "dump"), and
`-platformpluginpath`, `-platformtheme`, `-plugin`, `-qwindowgeometry`,
`-qwindowicon`, `-qwindowtitle`, `-session`, `-style`, `-stylesheet` took a value;
`-display`, `-geometry`, `-reverse`, `-widgetcount` did not. That ordering agrees
with Qt's documentation: the value-taking set and `-reverse` are QGuiApplication's
"Command Line Options" (https://doc.qt.io/qt-6/qguiapplication.html), the joined
`-style=`/`-stylesheet=`, `-widgetcount` and `-reverse` are QApplication's
(https://doc.qt.io/qt-6/qapplication.html), and `-display`/`-geometry` are listed
there as *X11* options — which is why this offscreen build did not consume them.

`-display`/`-geometry` decision: they are in the removed set, because on an X11
session the GUI application did consume them and a caller there must not lose them
when the same verb becomes core-only. The consequence is stated: on the offscreen
platform the base binary refused those two, and this round accepts them (both are
inert for a verb that opens no window). Everything else in the table matches the
base binary exactly, including the joined `-platform=` spelling staying invalid.

## The original defect (round 1) and its evidence

* `src/core/main.cpp:872` — the application object is chosen from `coreOnly`.
* First pass before this cluster (`:662` onward today) set `coreOnly` for `render`,
  `rendertracks`, `exportstems`, `master`, `--run-script` — and nothing else; the four
  file utilities were reached only in the second pass (`upgrade` `:884`, `makebundle`
  `:909`, `dump` `:942`, `compress` `:1000`), after the object existed.

Re-measured this session in the step-4b revert: with the product change reversed and
rebuilt (`build-3.log`, `BUILD_EXIT=0`), `ctest -R FileVerbsHeadless` fails
(`test-3.log`, `RED_EXIT=8`), the five `headless:` cases with **exit -6** (SIGABRT —
the `QGuiApplication` platform-integration fatal) and empty stdout. Round 1 also
captured the gdb backtrace (`QGuiApplicationPrivate::createPlatformIntegration()` ←
`lmms::gui::MainApplication::MainApplication()` ← `main()`), in the round-1 logs.

## The fix (final shape, `src/core/main.cpp`)

1. `:662-682` — the first pass recognises `dump`/`--dump`/`-d`, `compress`/
   `--compress`, `upgrade`/`--upgrade`/`-u`, `makebundle` and sets `coreOnly`, so
   those runs construct a `QCoreApplication` (round 1).
2. `:496-526`, `:528-547`, called at `:746` — `qtGuiOptionLength()` /
   `removeQtGuiOptions()` remove Qt's GUI options from `argv` in place and shrink
   `argc`, exactly as QGuiApplication does while it is constructed, but only when one
   of those four verbs set `stripQtGuiOptions` (`:681`). The set is the one measured
   above. `-platform=...` is deliberately absent (Qt never accepted it), and a
   value-taking option at the end of the line takes no value, as in Qt's parser.
3. `:690-698` — the first pass now also steps over the VALUE of the same Qt options,
   so `-platform dump` cannot be read as "the dump verb" before step 2 removes the
   pair. This keeps the application-type decision a function of the command, not of
   an operand (the round-1 rule, extended to Qt's options).
4. Nothing else changes: the second pass is untouched and still the parser of record;
   every other action (`render`, `master`, `--run-script`, the GUI) keeps its old
   argument behaviour. `stripQtGuiOptions` is set by the four verbs only, so
   `render` still refuses `-platform` exactly as it did before this cluster.

Nothing on the audio thread: the whole change is in `main()`, before the engine
exists; `src/core/main.cpp` holds no render or process code. No undo step, no control
command (the `ControlCommandsSnapshot` canary is untouched).

## Test matrix — `tests/file-verbs-headless.py`, CTest `FileVerbsHeadless` (25 cases)

| Path | Cases |
| --- | --- |
| normal path, each verb, platform available | `wide platform: dump prints the document`, `… compress frames the file`, `… upgrade writes the upgraded project`, `… makebundle writes the bundle` |
| **the reported defect**: each verb, no platform plugin | `headless: …` — the same four cases under `QT_QPA_PLATFORM=zene-no-such-platform`, same bytes required |
| **the round-1 defect**: Qt GUI options in front of a verb | 7 cases: `-platform` before `--dump`; `-style fusion`, `-style=fusion`, `-stylesheet <file>`, `-qwindowtitle` before `--compress` (frame round-trips); `-widgetcount` accepted; control `CONTROL: an unknown -platform= spelling stays refused` |
| failure path (unreadable input) | `*: dump refuses a missing input` (non-zero, input named on stderr) and `*: dump writes no document when it refuses`, on both platforms |
| control: the platform name is fatal | `CONTROL: the unavailable platform stops a GUI start` (`--samplerate 1` dies before the second pass under the unavailable platform: exit not in {0,1}) |
| control: an operand is not a command | `CONTROL: a value named like a verb stays a value` (`--control-socket dump --samplerate 1` stays a GUI run) |
| exhaustion / reconfiguration | not applicable: the verbs acquire no resource; each run is a fresh process with its own directory, `HOME` and XDG roots |
| audio thread | not applicable (see above) |
| supported platforms | string comparisons only; no Qt-6-only API; the CTest is guarded by `if(PYTHON3_EXECUTABLE AND TARGET zene)` like `MmpzV2CliRefusal`; the readings a case asserts are the ones the loader produces on every platform |

Both halves are proven to catch their defect:

* round-1 defect: the extended test run against the round-1 binary fails 6 of 25
  cases (`test-round1-collateral.log`, `TEST_EXIT=1`), every one of them a
  `qt option:` case with `exit 1`; the unmodified headless cases pass there.
* original defect: step 4b below (product change reversed → five `headless:` cases
  fail; restored → 25/25 pass).

Registration: `tests/file-verbs-headless.py` and this report are in
`tests/fork-sources.txt`; `tests/CMakeLists.txt` registers the CTest;
`src/core/main.cpp` and the two `tests/` files changed are in
`tests/upstream-modifications.txt` (a second `main.cpp` line records round 2).

## Commands and exit codes (logs in …/new-p17-87.r2/logs)

Builds — `cmake --build build --target zene -j 4`:

| log | state | exit |
| --- | --- | --- |
| `build-base.log` | product change reverted (probe ground truth) | `BUILD_EXIT=0` |
| `build-round1.log` | round-1 code (the sent-back state) | `BUILD_EXIT=0` |
| `build-1.log` | round-2 fix | `BUILD_EXIT=0` |
| `build-2.log` | round-2 fix + Qt value step-over | `BUILD_EXIT=0` |
| `build-3.log` | **step 4b**: product change reversed | `BUILD_EXIT=0` |
| `build-4.log` | **step 4b**: product change restored | `BUILD_EXIT=0` |

Tests — `ctest` run from `build/tests`, `--output-on-failure`:

| command | log | exit |
| --- | --- | --- |
| `ctest -R "FileVerbsHeadless\|MmpzV2CliRefusal"` with the fix | `test-1.log` | `CTEST_EXIT=0` (2/2) |
| `python3 tests/file-verbs-headless.py build/zene` with the fix | `test-2-cases.log` | `TEST_EXIT=0` (25 cases, 0 failed) |
| `ctest -R FileVerbsHeadless` — round-1 binary, extended test | `test-round1-collateral.log` | `TEST_EXIT=1` (6 of 25 failed, all `qt option:`) |
| step 4b: `git diff 23cd3568d9 -- src/core/main.cpp > logs/fix.patch` | — | `DIFF_EXIT=0` (158-line patch) |
| step 4b: `git apply -R logs/fix.patch` | — | `REVERSE_APPLY_EXIT=0` |
| step 4b: `ctest -R FileVerbsHeadless` with the product change reversed — **must FAIL** | `test-3.log` | `RED_EXIT=8` (`25 case(s), 5 failed` — the five `headless:` cases; the seven `qt option:` cases pass, as they did on the base binary) |
| step 4b: `git apply logs/fix.patch` | — | `APPLY_EXIT=0` |
| step 4b: `ctest -R "FileVerbsHeadless\|MmpzV2CliRefusal"` restored — **must PASS** | `test-4.log` | `GREEN_EXIT=0` (2/2) |
| GUI path (`--control-socket` start) unchanged | `test-gui-path.log` | `GUI_PATH_EXIT=0` (`ControlReadiness`, `ControlHeadlessWorkingDirectory`) |
| the reviewer's command | — | `REVIEWER_CASE_EXIT=0` |

Probes (`probe-base.log`, `probe-round1.log`, `probe-round2.log`, `probe2-base.log`)
are the tables in "Round 2" above; each ran the option in front of `compress` and
recorded the exit code.

## Gates

`python3 …/feature_check.py <worktree>` still exits 1 before printing its table: it
cannot build its base-comparison listing, because its cache directory is read-only in
this session and the lane guard refuses the checkout it needs (`gates-1.log`,
`GATES_EXIT=1`). Run individually from the worktree, unpiped, all eight gates it
orchestrates exit 0:

| gate | log | exit |
| --- | --- | --- |
| fork-sources | `gate-fork-sources.log` | `FORK_SOURCES_EXIT=0` |
| all-sources-reproduce | `gate-all-sources.log` | `ALL_SOURCES_EXIT=0` |
| no-upstream-regression | `gate-no-upstream.log` | `NO_UPSTREAM_EXIT=0` |
| check-namespace | `gate-namespace.log` | `NAMESPACE_EXIT=0` |
| no-tautology | `gate-no-tautology.log` | `NO_TAUTOLOGY_EXIT=0` |
| doc-figures | `gate-doc-figures.log` | `DOC_FIGURES_EXIT=0` |
| complexity (`PYTHONPATH=<logs>/tools-lizard bash tests/complexity-gate.sh --check`) | `gate-complexity.log` | `COMPLEXITY_EXIT=0` (`PASS (check mode: no regressions)`) |
| file-length (`bash tests/file-length-gate.sh --check`) | `gate-file-length.log` | `FILE_LENGTH_EXIT=0` (`PASS (check mode: no regressions)`) |

`lizard` is not installed system-wide and `~/.local/lib` is read-only, so it was
installed into the log folder with `pip install --target <logs>/tools-lizard`
(`pip-lizard.log`, `PIP_EXIT=0`). No gate, baseline or ratchet was edited.

## Self-check

Answers to the `submit_check.py` ASK items, with the evidence above.

* **The regression test FAILS with the product change reverted and PASSES with it.**
  Reverted (`git diff 23cd3568d9 -- src/core/main.cpp > logs/fix.patch`, exit 0;
  `git apply -R`, exit 0), rebuilt (`build-3.log`, `BUILD_EXIT=0`),
  `ctest -R FileVerbsHeadless` → `test-3.log`, `RED_EXIT=8`, five `headless:` cases
  fail with exit -6. Restored (`git apply`, exit 0), rebuilt (`build-4.log`,
  `BUILD_EXIT=0`), `ctest -R "FileVerbsHeadless|MmpzV2CliRefusal"` → `test-4.log`,
  `GREEN_EXIT=0`, 2/2. The manifest's red/green exits are those two runs.
* **The test is deterministic.** No sleep, no wall clock, no thread. The seam is one
  environment value the test sets itself — `QT_QPA_PLATFORM=zene-no-such-platform`,
  which Qt refuses deterministically in `createPlatformIntegration()` (the control
  case proves it is fatal) — and fixtures the test writes itself: a fixed document, a
  fixed `qCompress` frame, a fixed style sheet. Assertions are on exit codes and exact
  bytes; each run gets its own directory, `HOME` and XDG roots. The only bound is a
  60 s per-verb timeout against a hung binary, never a wait the result depends on.
* **The fix is at the cause and complete.** The cause is that the four verbs chose the
  wrong application class (fixed at `:662-682`) and that the class change silently
  dropped Qt's argument removal (fixed at `:496-547`, called at `:746`). All four
  siblings are covered by one branch; every Qt option Qt consumes is handled, in the
  same separate/joined/flag shapes Qt documents, and the value of each is stepped over
  in the first pass (`:690-698`) so a value cannot be mistaken for an action. The
  second pass is untouched, so every action's operands, messages and refusals are
  unchanged; `render`/`master`/`--run-script` still refuse the Qt options they refused
  before (`stripQtGuiOptions` is set by the four verbs only). The GUI start path is
  unchanged and still passes its two control tests (`test-gui-path.log`).
* **No collateral damage.** Every invocation the base binary accepted is accepted
  again — the whole measured matrix, including the reviewer's case — and the one
  spelling Qt never accepted (`-platform=offscreen`) is still refused, so the fix
  cannot be "swallow everything starting with -platform". The two X11-only options are
  the documented, stated delta (accepted here, refused under offscreen before; Qt
  consumes them on X11). Load/save, formats and `MmpzV2CliRefusal` are untouched and
  green (`test-1.log`, `test-4.log`); no limit or check was added; `git status` is
  clean after the commit.
* **ALREADY-FIXED / FALSE-POSITIVE row: not applicable.** The verdict is FIXED, decided
  on the code (`:872`, `:662-682`) and on the measured abort (exit -6 in
  `test-3.log`).

## Self-check: the `gates (feature_check.py)` FAIL

`feature_check.py` exits before its table because it cannot create its
base-comparison worktree: `bunny-guard: 'git -C …/qwen/gate-baselines/tree checkout
-q --detach 23cd3568d9…' is not allowed in a Bunny lane` (`gates-1.log`,
`GATES_EXIT=1`), and the cache directory is not writable this session. The eight gates
it orchestrates were run individually and all exit 0 (table above); the two ratchet
gates print no `REGRESSION:` line at all in this tree, so the row that needs the base
listing has nothing to subtract. No gate, baseline or ratchet file was edited.

## Other findings

* The same defect class remains one step wider: every usage refusal raised by the
  second pass (`--samplerate 1`, `--format bogus`, `--tail-bars` on `render`, …) still
  needs the GUI application, so on a machine with no platform plugin those invocations
  abort (SIGABRT) instead of printing their message. The finding names only the four
  file utilities, and changing that ordering would change error reporting for every
  option; recorded, not changed.
* `MmpzGitMergeTest` and `MmpzGitDepthTest` fail in this lane for reasons outside this
  cluster (the lane guard refuses the `git config filter.mmpz.clean …` the driver
  installs, exit 97; `test_recompress_byte_identical` sees different bytes for the
  demo projects). Round 1 measured them identical with and without the product change
  (`test-3.log` vs `test-4-family.log` in the round-1 log folder).
* `ControlHeadlessProjectOpen` fails on its own fixture assertion (the tutorial
  project loads with `error_count: 0`, "the fixture no longer carries an error"),
  while the instance answers — a data-state issue, not this change.
