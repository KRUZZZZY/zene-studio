ALREADY-FIXED

# cluster new-p9-244: `--compress` compresses empty input when the file cannot be opened

Verdict: **ALREADY-FIXED** on branch `bugs/qwen-new-p9-244`. The finding describes
`src/core/main.cpp` honouring no `open()` result for the `--compress` verb. That check is
present in the tree this session started from, it is covered by a registered regression
test, and both halves were re-measured here.

## Evidence in the code

* `src/core/main.cpp:903` — `if( !f.open( QIODevice::ReadOnly ) )` in the
  `arg == "compress" || arg == "--compress"` branch (`src/core/main.cpp:890`). On failure the
  branch prints `compress: <path>: <errorString>` to stderr and returns `EXIT_FAILURE`
  (`src/core/main.cpp:905-907`) **before** `readAll()` (`src/core/main.cpp:909`) and
  `qCompress()` (`src/core/main.cpp:921`). So a failed open can no longer reach the writer.
* The sibling byte-transport verb `--dump` carries the same guard at `src/core/main.cpp:848`;
  those two are the only `QFile` reads and the only `qCompress()` call in the product (a
  `src/` grep for `qCompress` returns `src/core/main.cpp:921` only), so no third path shares
  the defect.
* The fix is commit `c80db1ee18adcc032e3841ebf2b51dade0de5ffc` — "fix(cli): `dump` and
  `compress` reported success for input they never read" (2026-10-06, "Luna cluster 4203").
  `git merge-base --is-ancestor c80db1ee18 HEAD` printed `YES-ANCESTOR`; `git blame -L 899,909`
  attributes the guard to that commit and nothing later changed it.

## Evidence in the tests

* `tests/mmpz-v2-container-refusal.py:175-180` (`unreadable_cases`) asserts
  `--compress refuses a missing file` (non-zero exit) and `--compress writes nothing for a
  missing file` (`stdout == b""`), with the control `--compress still frames an .mmp` at
  `tests/mmpz-v2-container-refusal.py:141` so a guard that refused everything could not pass.
* Registered as ctest `MmpzV2CliRefusal` in `tests/CMakeLists.txt:9730`, guarded by
  `PYTHON3_EXECUTABLE AND TARGET zene` (every platform; the verb returns before the engine
  starts, so no AF_UNIX or audio assumption).
* The test is deterministic: it invokes the binary with fixed inputs through `subprocess` and
  asserts exit codes and bytes. Its only clock use, `VERB_TIMEOUT = 60`, is a hang backstop,
  not an assertion.

## Reproduced in this session (HEAD = `005dcb2171`, clean tree)

```
$ ./build/zene --compress /nonexistent/definitely-missing.mmp > /tmp/c1.out 2>/tmp/c1.err
EXIT=1        stdout bytes: 0        stderr: compress: /nonexistent/definitely-missing.mmp: No such file or directory
```

Unreadable (exists, `chmod 000`, running as `kruzzzzy`):

```
EXIT=1        stdout bytes: 0        stderr: compress: <scratch>/locked.mmp: Permission denied
```

A directory input is refused the same way (`compress: /home/kruzzzzy: file to open is a
directory`, EXIT=1, 0 bytes of stdout).

## Proof the regression test catches this bug (revert, rebuild, rerun)

The product hunk was removed with a reverse patch generated from the guard itself
(`logs/revert-compress.patch`: drops `if( !f.open( ... ) ) { ... return EXIT_FAILURE; }` and
restores upstream's bare `f.open( QIODevice::ReadOnly );`).

| # | Command | EXIT | Log |
|---|---------|------|-----|
| 1 | `git diff -- src/core/main.cpp > logs/revert-compress.patch` | 0 | `logs/revert-compress.patch` |
| 2 | binary without the guard: `./build/zene --compress /nonexistent/x.mmp` | 0 | stdout **4 bytes** (`00 00 00 00`, the empty qCompress header) |
| 3 | `cmake --build build --target zene -j4` (RED build) | 0 | `logs/build-1-red.log` |
| 4 | `cd build/tests && ctest -R MmpzV2CliRefusal --output-on-failure` (RED) | **8** | `logs/test-2-red.log` |
| 5 | `git apply -R logs/revert-compress.patch` (restore the fix) | 0 | `git status --short` empty afterwards |
| 6 | `cmake --build build --target zene -j4` (GREEN build) | 0 | `logs/build-2-green.log` |
| 7 | `cd build/tests && ctest -R MmpzV2CliRefusal --output-on-failure` (GREEN) | 0 | `logs/test-3-green.log` |

RED detail — exactly the two `--compress` cases fail, with the bug's own signature:

```
--compress refuses a missing file                    FAIL  (exit 0)
--compress writes nothing for a missing file         FAIL  (stdout is 4 bytes: b'\x00\x00\x00\x00')
mmpz v2 CLI refusal: 25 case(s), 2 failed
0% tests passed, 1 tests failed out of 1
```

GREEN detail: `1/1 Test #1036: MmpzV2CliRefusal ... Passed`, `100% tests passed out of 1`.

## Family run

`cd build/tests && ctest -R Mmpz --output-on-failure` → EXIT **8** (`logs/test-4-family.log`):

```
1033 MmpzGitToolsComplexity   Passed
1034 MmpzGitMergeTest         ***Failed
1035 MmpzGitDepthTest         ***Failed
1036 MmpzV2CliRefusal         Passed
```

The two failing tests are the branch's own state at HEAD with a clean worktree — this job
changed no product or test byte, so they are the baseline, not a consequence of it. Their
failures are in `tools/mmpz-git` Python tooling, not in the CLI verbs:

* `GitDriverFlow.test_git_merge_puts_the_sidecar_beside_the_project`:
  `AssertionError: 97 != 0 : bunny-guard: 'git -C ... config filter.mmpz.clean ...' is not
  allowed in a Bunny lane` — the session guard refuses `git config` inside the test's own
  temporary repository.
* `Container.test_recompress_byte_identical` (38 demo fixtures) and
  `AudibleDiffBinary.test_a_real_edit_is_localised_to_track_and_bar` (`0 != 1`) fail inside
  `tools/mmpz-git/tests/test_mmpz_git.py`; `MmpzGitMergeTest`/`MmpzGitDepthTest` never run
  `zene --compress`.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` →
EXIT **0** (`logs/gates-1.log`):

```
feature-check kads-new-p9-244 (base 005dcb217, 0 changed files; ...)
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

## Test matrix for this verdict

| Path | Covered by | State |
|------|-----------|-------|
| Normal path: a readable `.mmp` is framed, round-trips to its document | `mmpz-v2-container-refusal.py:141` control | PASS (green log) |
| Failure path: missing or unreadable input | `mmpz-v2-container-refusal.py:175-180`; measured above for `chmod 000` and a directory | PASS; fails without the guard (red log) |
| Refusal writes nothing | same cases, `stdout == b""` | PASS; red log shows 4 bytes without the guard |
| Exhaustion / size limits | none introduced: the verb has no length cap, and the v2-container refusal keeps its own path (`src/core/main.cpp:910`) | unchanged |
| Reconfiguration | not applicable — a one-shot CLI verb that returns before the engine starts | — |
| Audio thread | not touched: the verb exits before `Engine::init`, and no render/process code is involved | — |
| Supported platforms | test registered wherever `PYTHON3_EXECUTABLE AND TARGET zene` (`tests/CMakeLists.txt:9729`); no AF_UNIX, no window, `QT_QPA_PLATFORM=offscreen` set by the test property | — |

## Why no product change was made here

The defect's stated fix ("check `open()` and report the read error before compressing") is
already at the cause, in the branch, with a registered failing test. Editing the tree would
only duplicate `c80db1ee18`. The work done in this session was verification: reproduce at
HEAD, revert the hunk to show the test fails without it (ctest EXIT 8), restore (ctest
EXIT 0), and run the gates.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Reverted: `git diff -- src/core/main.cpp > logs/revert-compress.patch` (EXIT 0),
  `cmake --build build --target zene -j4` (EXIT 0, `logs/build-1-red.log`), then
  `cd build/tests && ctest -R MmpzV2CliRefusal --output-on-failure` → **EXIT 8**
  (`logs/test-2-red.log`: `--compress refuses a missing file FAIL (exit 0)`,
  `--compress writes nothing for a missing file FAIL (stdout is 4 bytes: b'\x00\x00\x00\x00')`).
  Restored: `git apply -R logs/revert-compress.patch` (EXIT 0), rebuild (EXIT 0,
  `logs/build-2-green.log`), same ctest → **EXIT 0** (`logs/test-3-green.log`, 1/1 passed).
  The binary without the guard also printed that 4-byte frame with EXIT 0 when run by hand,
  which is the finding's exact symptom.
* **The test is deterministic: no wall-clock timing, sleeps or races.** The cases drive the
  built binary through `subprocess.run(..., timeout=VERB_TIMEOUT)` with fixed paths and
  synthetic fixtures the test writes itself: a STORE ZIP built by `zipfile`
  (`write_v2`), a qCompress frame built by `qcompress()`, an absent path, a garbage file and
  an empty file. Every assertion is on an exit code or on exact bytes of stdout/stderr; no
  timestamp, sleep or ordering between threads is asserted. `VERB_TIMEOUT = 60` is a
  hang backstop for a binary that never exits, not a timing assertion.
* **The fix is at the cause and complete.** The guard sits immediately after the `QFile` is
  constructed (`src/core/main.cpp:903`) and before `readAll()` (`:909`) and `qCompress()`
  (`:921`), so no empty `stored` can reach the writer. The sibling verb `--dump` carries the
  same guard at `src/core/main.cpp:848`. `QFile`/`readAll` exist only in those two branches of
  `main.cpp`, and `qCompress()` appears once in the whole `src/` tree (`src/core/main.cpp:921`),
  so there is no third caller to keep consistent. Both spellings of the verb (`compress`,
  `--compress`) share the one branch at `src/core/main.cpp:890`.
* **No collateral damage.** No product, test, CMake or registration byte was changed by this
  job (`git status --short` empty; `feature_check.py` reports `0 changed files`), so old
  projects, saved data and every other caller behave exactly as at `005dcb2171`. No limit or
  check was added, so nothing can reject an input that legitimately exceeds one; the normal
  path is still covered by the `CONTROL: --compress still frames an .mmp` case, which passes in
  both the red and the green run. The one measured behaviour difference is the intended one:
  an input that cannot be opened is refused instead of framed.
* **If your verdict is ALREADY-FIXED: the code (file:line) that shows it.** `src/core/main.cpp:903`
  (`if( !f.open( QIODevice::ReadOnly ) )` → stderr + `EXIT_FAILURE`), from commit
  `c80db1ee18adcc032e3841ebf2b51dade0de5ffc`, an ancestor of `HEAD` (`git merge-base
  --is-ancestor c80db1ee18 HEAD` → `YES-ANCESTOR`), pinned by
  `tests/mmpz-v2-container-refusal.py:177-180` and registered at `tests/CMakeLists.txt:9730`.

## Other findings

* `MmpzGitMergeTest` and `MmpzGitDepthTest` are red on this branch for reasons outside this
  cluster (harness guard on `git config`; `mmpz-git` container recompression and audible-diff
  expectations in `tools/mmpz-git/tests/test_mmpz_git.py`). Not touched here; they are red
  before and after this job because this job changes nothing.
* The proof-manifest schema named in the brief (`schemas/proof.json` in the config directory)
  does not exist in this environment (`ls` reports no such directory); the manifest uses the
  field names from the brief.
