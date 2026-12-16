ALREADY-FIXED

# Cluster new-p9-261: MIDI worker shutdown flags are data races

Branch `bugs/qwen-new-p9-261`. Finding: `include/MidiAlsaRaw.h:78` and
`include/MidiAlsaSeq.h:~160` (historical lines) — both ALSA MIDI workers read a
`volatile bool m_quit` while the destroying thread writes it.

## Verdict

ALREADY-FIXED on this branch. Q050-488 replaced the `volatile bool` shutdown
flags in both backends with `std::atomic_bool`, a wake self-pipe, and a joining
`stopWorker()`. No product code was changed in this cluster; the only change is
a deterministic regression pin in the two existing shutdown tests (below) so a
revert to `volatile bool` fails a test instead of silently reintroducing the race.

## Evidence (file:line, current tree)

- `include/MidiAlsaRaw.h:169` — `std::atomic_bool m_quit;`, with
  `#include <atomic>` at `include/MidiAlsaRaw.h:35`. Not `volatile bool`.
- `include/MidiAlsaSeq.h:250` — `std::atomic_bool m_quit;`, the parallel
  sequencer-backend declaration.
- `src/core/midi/MidiAlsaRaw.cpp:180` — stopper side:
  `m_quit.store( true, std::memory_order_release )` in `stopWorker()`
  (`src/core/midi/MidiAlsaRaw.cpp:178`), followed by a wake-pipe byte
  (`:181-186`) and a bounded-then-unbounded `wait()` join (`:187-191`).
- `src/core/midi/MidiAlsaRaw.cpp:396` — worker side:
  `while (!m_quit.load(std::memory_order_acquire))`, re-checked at
  `src/core/midi/MidiAlsaRaw.cpp:431`. The wake pipe ends the worker's poll
  promptly (`:402-404`, `:423-431`).
- `src/core/midi/MidiAlsaSeq.cpp:283` — stopper side: `m_quit = true;`
  (a seq_cst `std::atomic_bool` store) in `stopWorker()`
  (`src/core/midi/MidiAlsaSeq.cpp:281`), a wake byte (`:284-291`), and an
  unbounded `wait()` join (`:304`, rationale `:292-303`).
- `src/core/midi/MidiAlsaSeq.cpp:931` — worker side `while( m_quit == false )`
  (implicit atomic load), same pattern at `:977` (`if( m_quit )`) and `:986`
  (`while( !m_quit )`). Implicit conversions are valid seq_cst atomic ops;
  making them explicit would be cosmetic, not a race fix.
- Constructors initialise the flag before `start()`:
  `src/core/midi/MidiAlsaRaw.cpp:95` (`m_quit( false )`, thread started at
  `:154`); `src/core/midi/MidiAlsaSeq.cpp:129` (and the testing ctor at
  `:232`).
- Entry points funnel consistently: `stopInput()` overrides call
  `stopWorker()` at `include/MidiAlsaRaw.h:62-65` and
  `include/MidiAlsaSeq.h:62-65`; destructors call it at
  `src/core/midi/MidiAlsaRaw.cpp:162` and `src/core/midi/MidiAlsaSeq.cpp:248`.
- Siblings checked, already atomic: Raw's OutputWriter flag
  `std::atomic<bool> m_outputQuit{false}` (`include/MidiAlsaRaw.h:162`),
  loaded acquire at `src/core/midi/MidiAlsaRaw.cpp:288,291` and stored release
  at `:305`; Seq's `std::atomic_bool m_workerStopped{false}`
  (`include/MidiAlsaSeq.h:252`), set after the join at
  `src/core/midi/MidiAlsaSeq.cpp:305`.

## Regression test added

The existing shutdown tests prove the joining/wake behaviour but did not pin
the flag *type* — reverting the declaration to `volatile bool` (and the Raw
accesses to plain reads/writes) would have passed them while reintroducing the
data race. Following the established sibling pattern
(`MidiOssTest::quitFlagIsAtomic`, `MidiSndioTest::quitFlagIsAtomic`,
`MidiJackOutScheduleTest::quitFlagIsAtomic`), each suite now has:

- `tests/src/core/MidiAlsaRawShutdownTest.cpp:265` — `quitFlagIsAtomic()`:
  `QVERIFY((std::is_same_v<decltype(lmms::MidiAlsaRaw::m_quit), std::atomic_bool>))`
  (via the `#define private public` shim around the header include, as in the
  sibling tests).
- `tests/src/core/MidiAlsaSeqShutdownTest.cpp:228` — `quitFlagIsAtomic()`:
  the same check for `lmms::MidiAlsaSeq::m_quit`.

Deterministic: a compile-time type trait evaluated at runtime as a bool —
no sleeps, no wall-clock, no thread overlap, no TSan needed (local TSan does
not run on this box; the race is excluded by the atomic type itself).

### RED proof (simulated pre-fix)

There is no final product change to revert, so RED was produced by temporarily
restoring the historical pre-fix shape — `volatile bool m_quit;` in both
headers and plain `m_quit = true` / `while (!m_quit)` in
`src/core/midi/MidiAlsaRaw.cpp` (Seq's implicit accesses already compile
against either type). That diff was saved to
`logs/red-volatile.patch`, built (`build-2-red.log`, EXIT=0), and both new
tests failed:

```
FAIL!  : MidiAlsaRawShutdownTest::quitFlagIsAtomic() '(std::is_same_v<decltype(lmms::MidiAlsaRaw::m_quit), std::atomic_bool>)' returned FALSE. ()
   Loc: [../../tests/src/core/MidiAlsaRawShutdownTest.cpp(267)]
```
`run-3-raw-red.log`, EXIT=1. Identical result for Seq
(`run-4-seq-red.log`, EXIT=1, Loc `MidiAlsaSeqShutdownTest.cpp(230)`).

Restoring the fix: `git apply -R logs/red-volatile.patch` EXIT=0, leaving
`git status` showing only the two test files modified (no product diff).
Rebuilt and re-ran: both `quitFlagIsAtomic()` slots PASS (EXIT=0,
`run-5-raw-green2.log`, `run-6-seq-green2.log`).

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-261.r1/logs/`.
ctest was run from `build/tests` (guard rule); builds use `-j4`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Build (first GREEN) | `cmake --build build --target zene MidiAlsaRawShutdownTest MidiAlsaSeqShutdownTest -j4` | 0 | build-1.log |
| ctest family | `ctest -R '^(MidiAlsaRawShutdownTest\|MidiAlsaSeqShutdownTest)$' --output-on-failure` | 0 (2/2 passed) | test-1.log |
| Direct slots | `./MidiAlsaRawShutdownTest quitFlagIsAtomic`; `./MidiAlsaSeqShutdownTest quitFlagIsAtomic` | 0; 0 | run-1-raw-green.log, run-2-seq-green.log |
| RED build (volatile simulation) | same build command, tests only | 0 | build-2-red.log |
| RED runs | `./MidiAlsaRawShutdownTest quitFlagIsAtomic`; `./MidiAlsaSeqShutdownTest quitFlagIsAtomic` | 1; 1 | run-3-raw-red.log, run-4-seq-red.log |
| Restore product | `git apply -R .../logs/red-volatile.patch` | 0 | (git status: only 2 test files modified) |
| Build (GREEN again) | `cmake --build build --target zene MidiAlsaRawShutdownTest MidiAlsaSeqShutdownTest -j4` | 0 | build-3-green.log |
| ctest family again | same ctest command | 0 (2/2 passed) | test-2.log |
| Direct slots again | same two direct runs | 0; 0 | run-5-raw-green2.log, run-6-seq-green2.log |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-261` | 0 | gates-1.log |

Gates table (`gates-1.log`): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS,
doc-figures PASS, complexity PASS (no new item in changed files),
file-length PASS (no new item in changed files). RESULT: PASS.

Test matrix coverage: normal path — both suites' existing blocked-poll,
duplicate-stop, partial-startup, gated-dispatch and engine-shutdown tests
pass unchanged (`test-2.log`); failure path — the new pin fails on the
volatile shape (RED above); exhaustion/reconfiguration — not applicable to a
type pin, and the existing suites cover repeated stop and device-failure
paths; audio-thread constraints — no product code changed, `stopWorker()`
remains destructor/`stopInput()`-only (never the audio path); platform —
both tests are already ALSA-only (`tests/CMakeLists.txt:2183,2185` under
`LMMS_HAVE_ALSA`), unchanged.

## Self-check

- **Regression test FAILS with the product change reverted, PASSES with it:**
  no final product change exists (ALREADY-FIXED). Equivalent simulated
  pre-fix (`volatile bool` + plain accesses, `logs/red-volatile.patch`):
  Raw EXIT=1, Seq EXIT=1 (`run-3-raw-red.log`, `run-4-seq-red.log`).
  Restored atomic product: both EXIT=0 (`run-5-raw-green2.log`,
  `run-6-seq-green2.log`); full family ctest EXIT=0 (`test-2.log`).
- **Deterministic:** the new slots are `std::is_same_v<decltype(...)>`
  type checks only — no sleeps, timing, races or injected scheduling needed.
  The `#define private public` shim is the seam the sibling MIDI tests use.
- **Fix at the cause, complete:** verdict is ALREADY-FIXED (Q050-488).
  Checked every caller/sibling: both headers, both `stopWorker()` paths
  (explicit acquire/release in Raw at `MidiAlsaRaw.cpp:180,396,431`;
  implicit seq_cst ops in Seq at `MidiAlsaSeq.cpp:283,931,977,986`), both
  `stopInput()` funnels and destructors, Raw's `m_outputQuit`, and Seq's
  `m_workerStopped` — all atomic and consistent; wake pipe + join untouched.
- **No collateral damage:** zero product/saved-data changes (final diff is
  two test files, +22 lines); old projects, limits and callers untouched;
  both existing suites pass in full.
- **ALREADY-FIXED evidence:** `include/MidiAlsaRaw.h:169`,
  `include/MidiAlsaSeq.h:250`, `src/core/midi/MidiAlsaRaw.cpp:180,396,431`,
  `src/core/midi/MidiAlsaSeq.cpp:283,931` — cited above.
- **Realtime/undo/commands:** no product change; nothing added on the audio
  thread; no undo or control-command surface touched.
- **Registration:** no new files; both test files were already registered
  (`tests/fork-sources.txt`, `tests/CMakeLists.txt:2183,2185`); gates PASS
  (`gates-1.log`, EXIT=0).

### Re-verification (rerun this session, new numbered logs)

The ALREADY-FIXED verdict and RED/GREEN proof above were rerun from scratch:

- `git apply --check .../logs/red-volatile.patch` EXIT=0; `git apply` EXIT=0
  (simulated pre-fix `volatile bool m_quit` in both headers + plain Raw accesses).
- Build tests only: EXIT=0 (`build-4-red.log`). Direct slots from `build/tests`:
  `./MidiAlsaRawShutdownTest quitFlagIsAtomic` EXIT=1 (`run-7-raw-red.log`, FAIL at
  `MidiAlsaRawShutdownTest.cpp(267)`); `./MidiAlsaSeqShutdownTest quitFlagIsAtomic`
  EXIT=1 (`run-8-seq-red.log`, FAIL at `MidiAlsaSeqShutdownTest.cpp(230)`).
- `git apply -R .../logs/red-volatile.patch` EXIT=0; `git status --porcelain` empty
  (product tree restored byte-identical, no product change in this cluster).
- Rebuild `zene` + both tests: EXIT=0 (`build-5-green.log`).
  `ctest -R '^(MidiAlsaRawShutdownTest|MidiAlsaSeqShutdownTest)$' --output-on-failure`
  from `build/tests`: EXIT=0, 2/2 passed (`test-3.log`). Direct slots EXIT=0; EXIT=0
  (`run-9-raw-green.log`, `run-10-seq-green.log`).
- Gates: `feature_check.py` EXIT=0, RESULT: PASS (`gates-2.log`).

## Other findings

- `include/MidiAlsaSeq.h:32-34` includes `<atomic>` only under
  `LMMS_TESTING`, while the unconditional `std::atomic_bool` members at
  `:250,252` rely on the transitive include via
  `include/MidiOutQueue.h:14`. It builds today; making the include
  unconditional is a worthwhile follow-up hardening, but it is not the
  reported race and was left out to keep this closure claim-only.
