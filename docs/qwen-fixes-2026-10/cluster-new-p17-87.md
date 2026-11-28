FIXED

# cluster new-p17-87 — File utilities required a GUI display (`src/core/main.cpp`)

## Decision: REAL

The finding says the first command-line pass does not mark `dump`, `compress`,
`upgrade` or `makebundle` core-only, so they construct `MainApplication` before
running. That is what the code does on this branch:

* `src/core/main.cpp:484` — `bool coreOnly = false;`, the flag the application-object
  decision reads.
* `src/core/main.cpp:778-780` — `QCoreApplication * app = coreOnly ? new
  QCoreApplication(...) : new gui::MainApplication(...);`. With `coreOnly` false for
  these verbs, the GUI application (and therefore a Qt platform plugin) is required.
* The first pass (`src/core/main.cpp:532-660` before this change) set `coreOnly` for
  `render`/`-r`, `rendertracks`, `exportstems`, `master`, `--run-script` — and nothing
  else. The four file utilities were handled only in the second pass, which runs after
  the application object exists: `upgrade` (`:790`), `makebundle` (`:815`), `dump`
  (`:848`), `compress` (`:906`). Each returns from there, so no GUI state is ever
  needed — but the object had already been constructed.

Reproduced on this branch (2026-11-28), with a deterministic stand-in for "no Qt
platform plugin": `QT_QPA_PLATFORM` naming a platform this build has no plugin for,
and no `DISPLAY`:

    $ env -u DISPLAY -u WAYLAND_DISPLAY QT_QPA_PLATFORM=zene-no-such-platform \
        ./build/zene --dump <v1.mmpz> ; echo $?
    134                      # stdout: 0 bytes, stderr: 0 bytes

The abort is not in the verb. The same run under gdb:

    $ env -u DISPLAY QT_QPA_PLATFORM=bogus gdb -batch -ex run -ex "bt 15" \
        --args ./build/zene --dump <v1.mmpz>
    Program received signal SIGABRT, Aborted.
    #3  abort () from /usr/lib/libc.so.6
    #4  QMessageLogger::fatal(char const*, ...) const () from /usr/lib/libQt6Core.so.6
    #5  QGuiApplicationPrivate::createPlatformIntegration () from /usr/lib/libQt6Gui.so.6
    #6  QGuiApplicationPrivate::createEventDispatcher ()
    #9  QApplicationPrivate::init () from /usr/lib/libQt6Widgets.so.6
    #10 lmms::gui::MainApplication::MainApplication(int&, char**) ()
    #11 main ()

`lmms::gui::MainApplication` — the GUI object — is the frame that dies, before the
verb. The control that the platform name is really fatal (and not ignored) is in the
regression test below.

## The fix (at the cause)

* `src/core/main.cpp:587-602` — the first pass now recognises `dump`/`--dump`/`-d`,
  `compress`/`--compress`, `upgrade`/`--upgrade`/`-u` and `makebundle` and sets
  `coreOnly`, exactly as it already did for `render`, `master` and `--run-script`.
  Their actions stay in the second pass (the parser of record, unchanged), so nothing
  about what the verbs do changes — only which application object exists when they
  run.
* `src/core/main.cpp:603-620` — the same pass now steps over the VALUE of every
  value-taking option it does not act on (`-o/--output`, `--import`, `-p/--profile`,
  `--control-socket`, `-f/--format`, `-s/--samplerate`, `-b/--bitrate`, `-m/--mode`,
  `--bit-depth`, `--tail-bars`, `--range-start/--range-end`, `--capture-channel`,
  `--channels`, `--dither-mode`, `--src-quality`). Without that, adding the verbs to a
  token scan would make an OPERAND named like an action choose the application type:
  `zene --control-socket dump project.mmp` (a socket named `dump`) would become a
  core-only run and then construct `GuiApplication` on a `QCoreApplication` — a new
  crash, i.e. collateral damage of this fix. The second pass is untouched and still
  reads every value itself.

Nothing on the audio thread: the whole change is in `main()`, before the engine exists,
and `src/core/main.cpp` contains no render or process code. No undo step, no control
command (the `ControlCommandsSnapshot` canary is not touched).

## Test matrix

| Path | Case (all in `tests/file-verbs-headless.py`) |
| --- | --- |
| normal path, each verb, platform available | `wide platform: dump prints the document`, `… compress frames the file`, `… upgrade writes the upgraded project`, `… makebundle writes the bundle` |
| **the reported defect**: each verb, no platform plugin | `headless: …` — the same four cases under `QT_QPA_PLATFORM=zene-no-such-platform`; must produce the same bytes |
| failure path (unreadable input) | `*: dump refuses a missing input` (non-zero, input named on stderr) and `*: dump writes no document when it refuses` (empty stdout) on both platforms |
| control: the platform name is fatal | `CONTROL: the unavailable platform stops a GUI start` — `--samplerate 1` is refused by the second pass with exit 1 once the application exists; under the unavailable platform it dies first (exit -6), so `not in (0, 1)` |
| control: an operand is not a command | `CONTROL: a value named like a verb stays a value` — `--control-socket dump --samplerate 1` must stay a GUI run |
| exhaustion / reconfiguration | not applicable: the verbs acquire no resource, and each run is a fresh process with its own directory, `HOME` and XDG config/data roots |
| audio thread | not applicable: everything here is `main()` before the engine; no allocation, lock, wait or log was added to any realtime path |
| supported platforms | branches compare command-line strings only; no Qt-6-only API; the CTest is guarded by `if(PYTHON3_EXECUTABLE AND TARGET zene)` like the neighbouring `MmpzV2CliRefusal` suite |

Registration: `tests/file-verbs-headless.py` and this report in `tests/fork-sources.txt`;
`tests/CMakeLists.txt` registers the CTest; `src/core/main.cpp` (already in the ledger)
gets a per-cluster line in `tests/upstream-modifications.txt`, together with the two
`tests/` files changed.

## Commands and exit codes (copied from the logs in the run folder)

Builds (`cmake --build build --target zene -j 4`, output in `build-N.log`):

| command | log | exit |
| --- | --- | --- |
| build after registering the CTest (RED binary) | `build-1.log` | `BUILD_EXIT=0` |
| build with the fix | `build-2.log` | `BUILD_EXIT=0` |
| build with the fix reverted (step 4b, round 1) | `build-3.log` | `BUILD_EXIT=0` |
| build with the fix re-applied (step 4b, round 1) | `build-4.log` | `BUILD_EXIT=0` |
| build with the fix reverted (step 4b, final test) | `build-5.log` | `BUILD_EXIT=0` |
| build with the fix re-applied (step 4b, final test) | `build-6.log` | `BUILD_EXIT=0` |

Tests (run from `build/tests`; `ctest -R … --output-on-failure`):

| command | log | exit |
| --- | --- | --- |
| `ctest -R FileVerbsHeadless` — **RED**, before the product change | `test-1.log` | `EXIT=8` (5 of 17 cases FAIL, every `headless:` case with `exit -6`) |
| `ctest -R FileVerbsHeadless` — GREEN, after the fix | `test-2.log` | `EXIT=0` |
| `python3 tests/file-verbs-headless.py build/zene` — GREEN case list | `test-2-cases.log` | `EXIT=0` (17 cases, 0 failed) |
| `ctest -R "MmpzV2CliRefusal\|MmpzGitMergeTest\|MmpzGitDepthTest\|FileVerbsHeadless"` | `test-3.log` | `CTEST_EXIT=8` (see Other findings) |
| step 4b: `git diff -- src/core/main.cpp > logs/fix.patch` | — | `DIFF_EXIT=0` |
| step 4b: `git apply -R logs/fix.patch` | — | `REVERSE_APPLY_EXIT=0` |
| step 4b: `ctest -R FileVerbsHeadless` with the fix reverted — **must FAIL** | `test-4.log` | `RED_EXIT=8` (`FileVerbsHeadless (Failed)`) |
| step 4b: the two tools tests with the fix reverted | `test-4-family.log` | `CTEST_EXIT=8` (`Ran 20 tests … FAILED (failures=1)`, `Ran 51 tests … FAILED (failures=41, skipped=1)`) — identical to `test-3.log`, so pre-existing |
| step 4b: `git apply logs/fix.patch` | — | `APPLY_EXIT=0` |
| step 4b: `ctest -R "FileVerbsHeadless\|MmpzV2CliRefusal"` with the fix — **must PASS** | `test-5.log` | `GREEN_EXIT=0` |
| final test version, run by hand before re-proving 4b | `test-6.log` | `EXIT=0` (18 cases, 0 failed) |
| step 4b, final: `git apply -R` then `ctest -R FileVerbsHeadless` — **must FAIL** | `test-7.log` | `RED_EXIT=8`, `18 case(s), 5 failed` (the five `headless:` cases; the two controls pass in both states) |
| step 4b, final: `git apply`, rebuild, `ctest -R "FileVerbsHeadless\|MmpzV2CliRefusal"` — **must PASS** | `test-8.log` | `GREEN_EXIT=0` (2/2 passed) |
| GUI start via control socket, unchanged path | `test-9.log` | `CTEST_EXIT=8` — `ControlReadiness` and `ControlHeadlessWorkingDirectory` Passed; `ControlHeadlessProjectOpen` failed on its own fixture assertion (Other findings) |
| the original reproduction, after the fix | — | `EXIT=0`, the document on stdout, stderr empty |

## Gates

`python3 …/feature_check.py <worktree>` cannot compute its base listing in this lane —
it aborts before printing any table:

    bunny-guard: 'git -C …/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9…'
    is not allowed in a Bunny lane …
    subprocess.CalledProcessError: … feature_check.py, line 60, in base_listings
    GATES_EXIT=1                                      (logs/gates-1.log)

So the eight gates it runs were run individually from the worktree, unpiped:

| gate | command | log | exit |
| --- | --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | `gate-fork-sources.log` | `FORK_SOURCES_EXIT=0` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | `gate-all-sources.log` | `ALL_SOURCES_EXIT=0` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | `gate-no-upstream.log` | `NO_UPSTREAM_EXIT=0` |
| check-namespace | `tests/scripted/check-namespace` | `gate-namespace.log` | `NAMESPACE_EXIT=0` |
| no-tautology | `bash tests/no-tautology-gate.sh` | `gate-no-tautology.log` | `NO_TAUTOLOGY_EXIT=0` |
| doc-figures | `python3 tests/doc-figures-gate.py` | `gate-doc-figures.log` | `DOC_FIGURES_EXIT=0` |
| complexity | `PYTHONPATH=<logs>/tools-lizard bash tests/complexity-gate.sh --check` | `gate-complexity.log` | `COMPLEXITY_EXIT=0` (`PASS (check mode: no regressions)`) |
| file-length | `bash tests/file-length-gate.sh --check` | `gate-file-length.log` | `FILE_LENGTH_EXIT=0` |

`lizard` is not installed system-wide here and `~/.local/lib` is read-only, so the
complexity gate was given the tool from a `pip install --target <log folder>/tools-lizard`
(`pip-lizard.log`, `PIP_EXIT=0`); no gate, baseline or ratchet was edited.

## Other findings

* `MmpzGitMergeTest` and `MmpzGitDepthTest` fail in this lane, identically with and
  without this change (`test-3.log` vs `test-4-family.log`: 20 tests/1 failure and
  51 tests/41 failures/1 skipped in both). Two causes, both outside this cluster: the
  lane guard refuses the `git config filter.mmpz.clean …` the driver installs
  (`bunny-guard: … is not allowed in a Bunny lane`, exit 97), and
  `test_recompress_byte_identical` sees different bytes for every demo project.
* `ControlHeadlessProjectOpen` fails on its own fixture assertion — the tutorial
  project now loads with `error_count: 0` ("the fixture no longer carries an error and
  this test would prove nothing", `test-9.log:18`), while the instance answered the
  request, so the GUI/control path works. A data-state issue in this tree, not this
  change.
* The same defect class remains one step wider: every usage refusal raised by the
  SECOND pass (`--samplerate 1`, `--format bogus`, `--tail-bars` on `render`, …) still
  needs the GUI application, so on a machine with no platform plugin those
  invocations abort (exit 134) instead of printing their message. The reported finding
  names only the four file utilities, and changing that ordering would change error
  reporting for every option, so it is left as it is and recorded here.

## Self-check

Answers to the `submit_check.py` ASK items, each with the evidence above.

* **The regression test FAILS with the product change reverted and PASSES with it.**
  Reverted: `git diff -- src/core/main.cpp > logs/fix.patch` (exit 0) →
  `git apply -R logs/fix.patch` (exit 0) → rebuild (`build-5.log`, `BUILD_EXIT=0`) →
  `cd build/tests && ctest -R FileVerbsHeadless --output-on-failure` (`test-7.log`,
  `RED_EXIT=8`; the five `headless:` cases fail with `exit -6`, the two controls pass).
  Restored: `git apply logs/fix.patch` (exit 0) → rebuild (`build-6.log`,
  `BUILD_EXIT=0`) → `ctest -R "FileVerbsHeadless|MmpzV2CliRefusal"` (`test-8.log`,
  `GREEN_EXIT=0`, 2/2 passed). An earlier round with the same patch produced the same
  pair (`test-4.log` `RED_EXIT=8` without it, `test-5.log` `GREEN_EXIT=0` with it).
  The manifest's red/green exits are those runs.
* **The test is deterministic.** No sleep, no wall-clock budget, no thread, no clock
  read. The seam is one environment value the test sets itself —
  `QT_QPA_PLATFORM=zene-no-such-platform`, a platform name no Qt build has, which Qt
  refuses deterministically in `createPlatformIntegration()` (the control case proves
  it is fatal: `CONTROL: the unavailable platform stops a GUI start`). Fixtures are
  written by the test (a fixed document, a fixed `qCompress` frame), every assertion is
  on the process's exit code or its exact bytes, and each run gets its own directory,
  `HOME` and XDG config/data roots. The only bound is a 60 s per-verb timeout against a
  hung binary, never a wait the result depends on.
* **The fix is at the cause and complete.** The cause is the first argument pass not
  knowing the four verbs, so `coreOnly` stayed false and `gui::MainApplication`
  (`src/core/main.cpp:778-780`) was constructed for a run that never needs it. The four
  siblings — `dump`, `compress`, `upgrade`, `makebundle` — are all recognised in the
  same one branch (`:587-602`), with the same spellings the second pass accepts
  (`dump`/`--dump`/`-d`, `compress`/`--compress`, `upgrade`/`--upgrade`/`-u`,
  `makebundle`). The second pass is untouched: it is still the parser of record, so
  every action's operands, messages and refusals are unchanged, and no value is
  consumed twice. The other path into the same decision — an operand that reads like a
  verb — is covered by `src/core/main.cpp:603-620` (values of every value-taking option
  stepped over) and by the `CONTROL: a value named like a verb stays a value` case.
  Every other command's application decision is byte-for-byte the old one: options with
  values are stepped over, and options without values fall through exactly as before.
* **No collateral damage.** The load/save path is untouched: the four verbs run the
  same code in the same order, with the same exit codes and the same bytes as the
  `wide platform` control cases show (the pre-change behaviour, which still passes).
  `MmpzV2CliRefusal` — the suite that pins v1/v2 detection, the missing-input refusals
  and the `--tail-bars` scope — passes unchanged (`test-8.log`), and so do the
  `dump refuses a missing input` / `writes no document` cases on both platforms. No new
  limit or check was introduced, so no other caller can be rejected by one. `git
  status` is clean after the commit.
* **ALREADY-FIXED / FALSE-POSITIVE row: not applicable.** The verdict is FIXED, decided
  on the code (`src/core/main.cpp:484,587-602,778-780`) and on the measured abort.

## Self-check: the `gates (feature_check.py)` FAIL

`python3 …/feature_check.py <worktree>` exits 1 before printing its table, because it
cannot build its base-comparison listing: its cache directory is read-only in this
session and the lane guard refuses the checkout it needs —

    $ touch …/qwen/gate-baselines/.probe-write
    touch: cannot touch '…/gate-baselines/.probe-write': Read-only file system
    TOUCH_EXIT=1
    $ python3 …/feature_check.py <worktree>        # logs/gates-1.log
    bunny-guard: 'git -C …/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9…'
    is not allowed in a Bunny lane (AGENTS.md rules …)
    GATES_EXIT=1

That is a session limitation, not a gate finding: run individually from the worktree,
all eight gates the orchestrator runs exit 0 (table above: fork-sources, all-sources,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity,
file-length). The two ratchet gates print no `REGRESSION:` line at all in this tree
(`gate-complexity.log`: `PASS (check mode: no regressions; baseline not written)`;
`gate-file-length.log`: `PASS (check mode: no regressions…)`), so the row that needs the
base listing has nothing to subtract and is green by the gates' own output. No gate,
baseline or ratchet file was edited.
