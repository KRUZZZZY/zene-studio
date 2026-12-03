FIXED — cluster new-p20-44, "Malformed envelopes can inherit duration from a previous file" (branch `bugs/qwen-new-p20-44`, base `23cd3568d9`).

## Evidence (pre-fix code, file:line)

The finding's line 156 had moved. On this branch `DrumSynth::GetEnv` was at `src/core/DrumSynth.cpp:182` and the
defect is that its parse writes only the slots an envelope actually carries:

- `src/core/DrumSynth.cpp:81` (base) — `thread_local float envpts[8][3][32];` holds **time** in row 0, **level**
  in row 1. The comment above it (`:76-80`) says the render state of one parse must not leak into another. Nothing
  clears it between files: the only writers are `GetEnv` and `storeEnvelopeValue` (`:171-181`, base `:170-180`), and
  `GetDSFileSamples` (`:409`, base `:402`) never resets it.
- `:190-193` (base) — `GetEnv` zeroes the value buffer `en` and the token `s` and goes straight into the parse
  loop. No row is initialized.
- `:197` (base) — row 0 is written only on a comma: `storeEnvelopeValue(env, 0, ep, s, tokenTooLong)`.
- `:204` (base) — row 1 is written on a space, and `:228` (base) — the final store writes row 1 only.
- So for `Envelope=100` (no comma) no time point is ever written, and `:233` (base)
  `envData[env][MAX] = envpts[env][0][lastPoint];` takes the duration from the *previous* file. `LongestEnv`
  (`:111-115`, base `:110-114`) subsequently walks row 0 to its sentinel and uses the same inherited value for the length.
- The regression test proves the consequence: file A `Envelope=1000,100`, then file B `Envelope=100` renders B
  differently from B's own `Envelope=0,100` twin (`test-1-red.log`), because row 0 still holds A's 1000-sample
  time instead of B's zero.

This is not the earlier `new-p15-56` bug: that fix makes an *empty field* store 0 (the `!= 1` check at
`:177-179` plus the token reset at `:206, :213`). Here the field is absent altogether, and the missing slot is
never written by anyone.

## Fix

`src/core/DrumSynth.cpp` (7 insertions: one include line, six body lines):

```cpp
	// The parse state is thread local and outlives one file, so a row must not keep the points
	// of an earlier one. Every point this envelope carries is written below; a point it does
	// not carry stays at zero instead of the value the previous file left there.
	std::fill(std::begin(envpts[env][0]), std::end(envpts[env][0]), 0.f);
	std::fill(std::begin(envpts[env][1]), std::end(envpts[env][1]), 0.f);
```

- `src/core/DrumSynth.cpp:197-198` — both rows of the envelope about to be parsed are cleared, before the loop.
  A point the envelope carries is rewritten by the parse; a point it does not carry is now zero, which is the
  same state a first file in a fresh thread gets (thread-local arrays start zeroed).
- `src/core/DrumSynth.cpp:33` — `#include <iterator>` for `std::begin`/`std::end`.
- No branch is added (`GetEnv`'s CCN is unchanged), no allocation, no lock, no logging, no Qt call; the two
  fills cover 64 floats in fixed-size arrays.

The result for `Envelope=100` is the literal-zero twin `Envelope=0,100`: level 100 at point 0, time 0, sentinel
at index 1. That is the established contract the sibling cases already use (`storeEnvelopeValue` stores 0 for
every malformed or empty token, and the `new-p15-56` fix reads a missing time as 0), so no new rejection rule is
needed and no other caller gains one.

## Regression test

`tests/src/core/DrumSynthTest.cpp` (slot + doc comment) and `tests/src/core/DrumSynthTestParts1.h` (body), in the
existing `DrumSynthTest` family — no new file, so `tests/fork-sources.txt` only gains this report:

- `DrumSynthTest::unpairedEnvelopeValueUsesZeroTime` — renders `Envelope=1000,100`, then the malformed
  `Envelope=100`, then the literal twin `Envelope=0,100`, and requires the malformed render to equal the twin's
  sample for sample (both render the renderer's 2400-sample base, because neither
  duration reaches a 1200-sample block). The earlier render is what leaves 1000 in row 0; the comparison is on
  the complete rendered samples, so an inherited duration changes it. Deterministic: fixed fixture text in a
  `QTemporaryDir`, no timers, sleeps, threads or clock reads, and QTest runs the cases in file order on the main
  thread, so the earlier parse is always the one that precedes the malformed one.

### Test matrix

| Path | Covered by | Status |
| --- | --- | --- |
| normal (well-formed envelopes unchanged) | 24 existing `DrumSynthTest` cases, `DrumSynthLevelTest` 5, `ImportDetectionTest` 17, `SampleBufferResampleTest` 9 | pass (`test-6-family-verbose.log`, EXIT 0) |
| failure: envelope value with no point pair | `unpairedEnvelopeValueUsesZeroTime` | RED → GREEN |
| exhaustion: 31/32 points, over-long token | `ignoresEnvelopePointsBeyondSupportedCapacity`, `rejectsOverlongEnvelopeLevel` | pass |
| reconfiguration: a second file parsed in the same thread | `unpairedEnvelopeValueUsesZeroTime`, `emptyEnvelopeFieldIgnoresAnEarlierParse` | pass |
| audio-thread constraints | the parse runs in `GetDSFileSamples` at load (`SampleBuffer` decoding), not per period; the added code is two `std::fill` calls over fixed arrays — no allocation, free, lock, wait, I/O or log, and no new branch | n/a (not on the audio path) |
| platform | `std::fill`/`std::begin` are C++11 standard library and already used in this tree; built and run on this Linux Qt6 tree only — not built on MSVC or Qt 5.15 here | Linux only |

## Behaviour change (for the reviewer to weigh)

Only an envelope that carries a value without its point pair changes: its missing time (and any level slot the
parse does not reach) is now 0 instead of whatever an earlier file left. Well-formed envelopes are unchanged,
because every slot they use is written by the parse before it is read. Checked, not assumed:

- every envelope key that reaches `GetEnv` (`FilterEnv`, `Envelope`, `Envelope1`, `Envelope2`) over the whole
  shipped library `data/samples/drumsynth/` was probed for a token without a comma — leading, middle-line and
  trailing shapes, twelve probes in all — and every probe returns `0 matches` (`fff grep`: `VALUE=[0-9]+$`,
  `VALUE=[0-9.eE+-]+[[:space:]]` and `VALUE=.*[[:space:]][0-9.eE+-]+[[:space:]]` for each of the four keys).
  Every `.ds` file in the tree is under that directory (`find_files '*.ds !data/samples/drumsynth/'` → 0
  results), so no bundled sample is affected.
- slots past a file's sentinel are only read after the renderer's 442000-sample hold (`UpdateEnv` holds
  `maxEnvelopeHold`); they are now 0 rather than stale. That is the deterministic direction, and the existing
  `refusesAnEnvelopeLongerThanTheRendererHold` / `rendersTheLongestShippedEnvelopeAtMaximumStretch` cases pass.
- `GetEnv(7, …)` (FilterEnv) writes an envelope nothing reads; clearing it changes nothing.

## Commands run and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-44.r1/logs`. Builds/tests run from the worktree
(or `build/tests` for ctest) as noted; no command in this table was piped when its exit code is reported.

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target DrumSynthTest -j4` (test added, product unfixed) | `build-1-red.log` | 0 |
| 2 | `cd build/tests && ctest -R '^DrumSynthTest$' --output-on-failure` (RED) | `test-1-red.log` | **8** — `Totals: 24 passed, 1 failed`; `FAIL! : DrumSynthTest::unpairedEnvelopeValueUsesZeroTime() 'unpaired == expected' returned FALSE` |
| 3 | `cmake --build build --target zene DrumSynthTest -j4` (fix applied) | `build-2-green.log` | 0 |
| 4 | `cd build/tests && ctest -R '^DrumSynthTest$' --output-on-failure` (GREEN) | `test-2-green.log` | 0 |
| 5 | `cmake --build build --target DrumSynthLevelTest SampleBufferResampleTest ImportDetectionTest -j4` | `build-3-family.log` | 0 |
| 6 | `cd build/tests && ctest -R '^(DrumSynthTest\|DrumSynthLevelTest\|SampleBufferResampleTest\|ImportDetectionTest)$' --output-on-failure` | `test-3-family.log` | 0 — 4/4 |
| 7 | `git diff -- src/core/DrumSynth.cpp > .../logs/fix.patch` | `fix.patch` (25 lines) | 0 |
| 8 | `git apply -R .../logs/fix.patch` (product fix removed) | — | 0 |
| 9 | `cmake --build build --target zene DrumSynthTest -j4` | `build-4-proof-unfixed.log` | 0 |
| 10 | `cd build/tests && ctest -R '^DrumSynthTest$' --output-on-failure` (fix removed) | `test-4-proof-unfixed.log` | **8** — the same case fails, `1 tests failed out of 1` |
| 11 | `git apply .../logs/fix.patch` (fix restored) | — | 0 |
| 12 | `cmake --build build --target zene DrumSynthTest -j4` | `build-5-proof-fixed.log` | 0 |
| 13 | `cd build/tests && ctest -R '^DrumSynthTest$' --output-on-failure` (fix restored) | `test-5-proof-fixed.log` | 0 |
| 14 | `cd build/tests && ctest -R '^(DrumSynthTest\|DrumSynthLevelTest\|SampleBufferResampleTest\|ImportDetectionTest)$' -V` (final tree) | `test-6-family-verbose.log` | 0 — QTest totals: `DrumSynthTest` 25 passed / 0 failed (the new case PASS), `DrumSynthLevelTest` 5 / 0, `ImportDetectionTest` 17 / 0, `SampleBufferResampleTest` 9 / 0 |

Proof of the regression: step 10 (product fix reverted, test kept) fails exactly
`unpairedEnvelopeValueUsesZeroTime`; step 13 (fix restored) passes all 25 cases.

### Gates

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1-feature-check.log` | **1, no gate row ran.** Its `base_listings()` runs `git -C …/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9…`, which the lane guard refuses (`bunny-guard: '…' is not allowed in a Bunny lane … exit 97`); the cache directory it would then write is on a read-only mount (`touch …/gate-baselines/.probe` → `Read-only file system`, EXIT 1). Environment, not a gate verdict. |
| 16 | the eight gate commands the script runs, directly from the worktree (`fork-sources-gate.sh`, `all-sources-reproduce.sh`, `no-upstream-regression-gate.sh`, `scripted/check-namespace`, `no-tautology-gate.sh`, `doc-figures-gate.py`, `complexity-gate.sh --check`, `file-length-gate.sh --check`), with a scratch `python3` that has `lizard` on `PATH` (the system Python 3.14 has none: `complexity-gate.sh:78` would stop on `lizard is not installed`) | `gate-direct-*.log`, `gate-direct-summary.log` | 0,0,0,0,0,0,0,0 — `PASS (check mode: no regressions)` with no `REGRESSION` line and no `new file over 500 lines`; `fork-sources`: `PASS: every tracked source in scope is registered` |
| 17 | `python3 <copy of feature_check.py with two path lines changed> <worktree>` — the copy differs only in `ROOT` (pinned to the qwen directory) and `CACHE` (from an env var; `gate-copy.diff` is the exact diff), the base listing memo was computed by the gate's own `RATCHET` commands on a `git archive` of base `23cd3568d9` (`scratch-2-base-listing.log`: both ratchets exit 0 with 0 items — the base baseline is anchored at the base, so an empty base listing is the strict reading: any item is new) | `gate-2-feature-check-table.log` | **0 — `RESULT: PASS`**, every row PASS |

## Files committed

- `src/core/DrumSynth.cpp` — the fix.
- `tests/src/core/DrumSynthTest.cpp`, `tests/src/core/DrumSynthTestParts1.h` — the regression test.
- `tests/upstream-modifications.txt` — the inherited-file registration line for cluster new-p20-44.
- `tests/fork-sources.txt` — this report.
- `docs/qwen-fixes-2026-10/cluster-new-p20-44.md` — this report.

## Self-check

Answers to `submit_check.py`'s ASK items, each with the evidence above.

1. **The regression test FAILS with the product change reverted and PASSES with it.** RED with the fix never yet
   applied: step 2, ctest EXIT 8. Revert proof: step 8 `git apply -R` EXIT 0, step 9 rebuild EXIT 0, step 10
   ctest EXIT **8** on the same case; step 11 restore EXIT 0, step 12 rebuild EXIT 0, step 13 ctest EXIT **0**.
2. **Deterministic.** Fixed `.ds` fixture text written into a `QTemporaryDir`; no timing, sleeps or threads. The
   seam is the parser's own thread-local row: the test drives it by rendering a first file (`Envelope=1000,100`)
   in the same thread before the malformed one, then compares the malformed render with the literal-zero twin.
   QTest runs the cases in declaration order on the main thread, so the earlier parse is deterministic.
3. **At the cause, every caller and sibling checked.** `GetEnv` has seven callers, all in `GetDSFileSamples`
   (`:501, :508, :531, :561, :562, :608, :621`), so one fix covers them. The only other readers of `envpts` are
   `LongestEnv` (`:111-115`), `UpdateEnv` (`:147-164`) and the parser's store (`:204, :211, :235`); all read the
   slots the parse writes, and the sentinel (`:238`) still terminates row 0. The sibling row-1 clear keeps the
   two rows consistent: a level slot the parse does not reach is 0, exactly like a malformed token
   (`storeEnvelopeValue`). No header declaration changed, so no other target needs a rebuild beyond the ones in
   steps 3, 5, 9, 12. The `tests/src/core/DrumSynthTest.cpp` externs (`:146-148`) are unchanged in type and name.
4. **No collateral damage.** No limit or check is added, so nothing else can hit one. Well-formed envelopes are
   byte-for-byte unchanged (the parse writes every slot it later reads), the 24 pre-existing `DrumSynthTest`
   cases, 5 `DrumSynthLevelTest`, 17 `ImportDetectionTest` and 9 `SampleBufferResampleTest` cases pass
   (step 14), and the twelve probes over every shipped `.ds` file find no envelope token without a comma, so the
   bundled sample library renders as before. Old projects reference `.ds` files by path and re-render them on
   load; that parse is the one proven unchanged. No undo, command, wire or save format is touched (no control
   command added; `ControlCommandsSnapshot` unchanged).
5. **Verdict FIXED**, so the ALREADY-FIXED / FALSE-POSITIVE clause does not apply; the pre-fix code above is the
   evidence the defect is real.

### Environment limits seen in this session (not gate verdicts)

- `feature_check.py` cannot run as shipped here: its base-listing memo lives on the read-only mount and its
  `git checkout` of the shared cache tree is refused by the lane guard (`gate-1-feature-check.log`, EXIT 1, no
  gate row). Rows 16 and 17 are the same gates run two ways that do not need a writable shared cache.
- The shared cache tree `…/qwen/gate-baselines/tree` is at base `23cd3568d9` but dirty (`git -C … status` lists
  modified `data/manual/index.html`, `docs/CRASH-REPORTER.md`, deleted `docs/050-features/Q050-224.2.md`, …), so
  a listing read from it would not describe the base. Row 17's memo was computed from a clean `git archive` of
  the base commit instead.
- `lizard` is not installed for the system Python 3.14 and `pip install --user` is refused by PEP 668; row 16/17
  used a scratch venv (`…/r1/tmp/venv`) only on `PATH`, no test, gate or script was modified.
- `submit_check.py`'s own `gates (feature_check.py)` row therefore FAILs in this session for the same reason as
  row 15 (`submit-check-1.log`). Every other row passes.

## Other findings (not fixed here)

- `docs/qwen-fixes-2026-10/` reports quote `feature_check.py` results; with the baseline cache on a read-only
  mount, no lane can reproduce them, which invites invented tables. The gate should take a cache directory from
  the environment (as its log directory already does) or restore the shared tree before use.
- `UpdateEnv` (`src/core/DrumSynth.cpp:147-164`) walks `envData[e][PNT]` past the sentinel for renders longer
  than `maxEnvelopeHold` (442000 samples); it then indexes `envpts[e][0]` beyond 31. Pre-existing and unrelated
  to this finding, but it is why row 0's tail slots are read at all.
