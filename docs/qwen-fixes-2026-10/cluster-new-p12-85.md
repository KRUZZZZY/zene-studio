FIXED

# new-p12-85: Apple floating-point exception helpers race across threads

## Evidence — REAL, confirmed in code

`include/fenv.h` (Darwin shim, lines 55-135): all four inline helpers used a
function-local `static fenv_t fenv;` as scratch storage:

- `include/fenv.h:57` `feenableexcept` (x86_64 branch)
- `include/fenv.h:76` `fedisableexcept` (x86_64 branch)
- `include/fenv.h:103` `feenableexcept` (arm64 branch)
- `include/fenv.h:121` `fedisableexcept` (arm64 branch)

Each helper does `fegetenv(&fenv)`, edits the copy, then `fesetenv(&fenv)`. A
`static` is shared by every thread, while the floating-point environment is
per-thread, so two concurrent calls to the same helper raced on the shared
object: one thread could read the other's snapshot, modify it, and apply it
(including the wrong `__status`/`__reserved`/`__control`/`__fpcr` contents)
via `fesetenv`. The only caller in the tree is `src/core/main.cpp:642`
(`feenableexcept` under `LMMS_DEBUG_FPE`, main thread at startup), which is
why the race never bit in practice, but the header is a shared polyfill and
the finding is correct. A tree-wide search for `static fenv_t` returns exactly
these four sites; all four are fixed.

## Fix

`static fenv_t fenv;` -> `fenv_t fenv;` (per-call stack storage) in all four
helpers (`include/fenv.h:57`, `:76`, `:103`, `:121`). One line each; the
get/modify/set logic, return values, and both architecture branches are
otherwise unchanged. Nothing on the audio thread is affected: the helpers are
not called from audio code, and per-call storage adds no allocation, locking
or logging (a stack `fenv_t` is smaller than the shared static it replaces).
No control commands added; undo/camera untouched.

## Regression test: `FenvShimThreadSafe` (`tests/fenv-shim-threadsafe-check.py`)

The helpers are Darwin-only and this box is Linux (no macOS SDK, no Mac
cross-compile), so following the existing `FenvShimMsvcInclude` precedent the
check simulates Darwin: it compiles the real `include/fenv.h` (with
`__APPLE__`/`__MACH__` predefined, reached through a fake next `<fenv.h>`)
against a fake Darwin header providing per-thread environments, the `FE_*`
constants, and `fegetenv`/`fesetenv`. The fake `fegetenv` copies the calling
thread's environment and then rendezvouses both threads on an atomic barrier
before returning — so with the shared `static`, each thread reads the other's
copy and applies the wrong environment deterministically (no sleeps, no
timing). Both the x86_64 (`__control`/`__mxcsr`/`__status`/`__reserved`) and
arm64 (`__fpsr`/`__fpcr`) layouts are compiled and run, for both
`feenableexcept` and `fedisableexcept`, sequentially and concurrently;
sentinel values in the untouched fields verify each thread kept its own
environment, and the trap/control masks and return values are checked against
the documented contract.

Test matrix: normal path (sequential enable/disable per layout) — covered;
failure path (`fegetenv` non-zero unchanged → `-1`, not exercised by the fake,
unchanged code) — noted, not covered by the seam; exhaustion (N/A, no
allocation); reconfiguration (repeated calls idempotent per env) — covered by
sequential+concurrent sequences; audio-thread constraints (no allocation/
locks/logging added, helpers not on audio path) — satisfied by construction;
supported-platform build (this host compiles/runs both simulated layouts; the
real Darwin compile needs the macOS CI job, which builds `include/fenv.h`
unchanged elsewhere).

## Commands and EXIT codes (logs in the run's log folder `new-p12-85.r2/logs`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| 4b patch | `git diff 8e48d6bd35..HEAD -- include/fenv.h > fix.patch` | 0 | `fix.patch` |
| 4b revert | `git apply -R fix.patch` | 0 | — |
| 4b rebuild (reverted) | `cmake --build build --target zene -j4` | 0 | `build-1-reverted.log` |
| 4b RED (ctest) | `ctest -R FenvShimThreadSafe --output-on-failure` (from `build/tests`) | 8 (probe exit 1) | `test-1-red4b.log` |
| 4b restore | `git apply fix.patch` | 0 | — |
| 4b rebuild (restored) | `cmake --build build --target zene -j4` | 0 | `build-2-restored.log` |
| 4b GREEN (ctest) | `ctest -R FenvShim --output-on-failure` (from `build/tests`) | 0 | `test-2-green4b.log` (2/2 passed) |
| Gates | `python3 .../feature_check.py <worktree>` | 0 | `gates-1.log` — all 8 gates PASS |

Round 1 (same results, logs in `new-p12-85.r1/logs`): direct-script RED exit 1
(`test-1-red.log`), GREEN exit 0 (`test-2-green.log`); configure attempt exit
97 (lane guard, expected; `cmake --build` regenerates build files itself —
precedent `docs/qwen-fixes-2026-10/cluster-Q050-488.md:29-30`); `zene` rebuild
exit 0; ctest GREEN exit 0.

RED evidence (round 2, fix reverted): `FAIL enable sentinel=0x2222 bit=0x8
ret=60`, `FAIL disable sentinel=0x1111 bit=0x1 ret=8`, `FAIL disable
sentinel=0x2222 bit=0x8 ret=0` (x86_64); `FAIL enable sentinel=0x1111 bit=0x1
ret=53`, `FAIL disable sentinel=0x1111 bit=0x1 ret=0` (arm64) — each concurrent
case applied the other thread's environment. After the fix both layouts pass
sequentially and concurrently.

## Registration

- `tests/fenv-shim-threadsafe-check.py` (product-new) registered in
  `tests/fork-sources.txt` with a comment, and as ctest `FenvShimThreadSafe`
  in `tests/CMakeLists.txt` (same GNU/Clang, non-MSVC conditions as
  `FenvShimMsvcInclude`).
- `include/fenv.h` is already listed in `tests/upstream-modifications.txt`
  (line 728, the Darwin polyfill entry); the per-call change is a four-line
  refinement of that same shim, same reason.

## Self-check

- **RED/GREEN exit codes**: round 2 (`new-p12-85.r2/logs`): without the fix
  ctest `FenvShimThreadSafe` failed with exit 8 (`test-1-red4b.log`), after
  the patch-revert/rebuild roundtrip of step 4b; with the fix exit 0
  (`test-2-green4b.log`, 2/2 in the `FenvShim` family). Round 1 direct runs:
  exit 1 (`r1/logs/test-1-red.log`) without, exit 0 (`r1/logs/test-2-green.log`)
  with the fix.
- **Deterministic**: the seam is the fake Darwin `<fenv.h>`'s `fegetenv`,
  which copies the calling thread's environment and then rendezvouses both
  threads on an atomic barrier before returning; no sleeps, wall clock or
  scheduling luck — the shared static deterministically reads the other
  thread's copy.
- **Complete at the cause**: tree-wide search for `static fenv_t` found
  exactly the four helpers in `include/fenv.h` (lines 57, 76, 103, 121); all
  four are now per-call. The only caller, `feenableexcept` at
  `src/core/main.cpp:642`, is unchanged and keeps its contract (return value
  still the previous masked set on both architectures); the MSVC
  `#include_next` path is untouched (`FenvShimMsvcInclude` still passes).
- **No collateral damage**: no saved/project data involved; no limits or
  checks added; behaviour change is confined to making concurrent helper
  calls independent, which is the documented per-thread semantics of the
  floating-point environment. Audio thread: helpers are not called from
  audio code and the fix adds no allocation, lock or logging.
- **Not ALREADY-FIXED / FALSE-POSITIVE**: verdict is FIXED; the pre-fix code
  is quoted at `include/fenv.h:57,76,103,121` above and the RED runs show the
  race applying the other thread's environment.
- Unverified: the real Darwin compile (macOS CI) — this host is Linux; both
  simulated layouts compile and run the real header here.

## Other findings

- None.
